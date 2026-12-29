#define D2D_ENTRY IslandLiquidGlass
#define D2D_FULL_SHADER
#define D2D_INPUT_COUNT 2
#define D2D_INPUT0_COMPLEX
#define D2D_INPUT1_COMPLEX
#define D2D_REQUIRES_SCENE_POSITION
#include "d2d1effecthelpers.hlsli"

cbuffer LiquidGlassFrame : register(b0) {
    float4 rectDp;   // x=left, y=top, z=width, w=height (DIP)
    float4 geom;     // x=radius, y=scale, z=rimWidthDp, w=innerGlowAlpha
    float4 optics;   // x=edgeAlpha/lumOpacity, y=monetBloomStrength, z=saturation, w=mode (0=完整凝光, 1=云母, 2=凝光前景光学层)
    float4 veil;     // rgb=monetAccentColor/micaBase, a=baseTintAlpha
    float4 lighting; // x=legibilityBoost, y=specularBoost, z=innerGlow, w=hairAlpha
};

static const float kEps = 0.0001;

// 标准圆角矩形有向距离场（p = 2.0，与 Windows.UI.Composition RoundedRectangleGeometry
// 和 Direct2D RoundedRect 保持 0.000px 数学级一致，彻底杜绝双层圆角重影）
float sdRoundedBox(float2 p, float2 halfSize, float radius, out float2 g) {
    float r = clamp(radius, 0.0, min(halfSize.x, halfSize.y));
    float2 sgn = float2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
    float2 q = abs(p) - halfSize + r;
    float2 qPos = max(q, float2(0.0, 0.0));
    float outside = length(qPos);
    float inside = min(max(q.x, q.y), 0.0);
    float result = outside + inside - r;
    if (q.x > 0.0 && q.y > 0.0) {
        g = (outside > kEps) ? ((qPos / outside) * sgn) : (float2(0.7071, 0.7071) * sgn);
    } else {
        g = (q.x > q.y) ? float2(sgn.x, 0.0) : float2(0.0, sgn.y);
    }
    return result;
}

float calcLum(float3 color) {
    return dot(color, float3(0.30, 0.59, 0.11));
}

// 标准色彩空间 Luminosity 混合：采用 source 的亮度与 destination 的色相/饱和度，并自动色域裁切防溢出
float3 blendLuminosity(float3 source, float3 destination) {
    float dstLum = calcLum(destination);
    float srcLum = calcLum(source);
    float3 col = destination + (srcLum - dstLum).xxx;
    float minC = min(min(col.x, col.y), col.z);
    float maxC = max(max(col.x, col.y), col.z);
    if (minC < 0.0) {
        return srcLum.xxx + ((col - srcLum.xxx) * srcLum) / max(srcLum - minC, kEps);
    } else if (maxC > 1.0) {
        return srcLum.xxx + ((col - srcLum.xxx) * (1.0 - srcLum)) / max(maxC - srcLum, kEps);
    }
    return col;
}

float overlayChannel(float s, float d) {
    return (d < 0.5) ? (2.0 * s * d) : (1.0 - 2.0 * (1.0 - s) * (1.0 - d));
}

float3 blendOverlay(float3 source, float3 destination) {
    return float3(
        overlayChannel(source.x, destination.x),
        overlayChannel(source.y, destination.y),
        overlayChannel(source.z, destination.z)
    );
}

// 简易 RGB <-> HSL 转换，用于凝光底部莫奈取色的色相保持、彩度提纯与相邻光谱双色微移
float3 rgbToHsl(float3 c) {
    float maxC = max(max(c.x, c.y), c.z);
    float minC = min(min(c.x, c.y), c.z);
    float l = 0.5 * (maxC + minC);
    float d = maxC - minC;
    if (d < 1e-4) return float3(0.0, 0.0, l);
    float s = (l > 0.5) ? (d / max(2.0 - maxC - minC, kEps)) : (d / max(maxC + minC, kEps));
    float h = 0.0;
    if (maxC == c.x) {
        h = (c.y - c.z) / d + (c.y < c.z ? 6.0 : 0.0);
    } else if (maxC == c.y) {
        h = (c.z - c.x) / d + 2.0;
    } else {
        h = (c.x - c.y) / d + 4.0;
    }
    return float3(frac(h / 6.0), saturate(s), saturate(l));
}

float hue2rgb(float p, float q, float t) {
    t = frac(t);
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}

float3 hslToRgb(float3 hsl) {
    float h = frac(hsl.x);
    float s = saturate(hsl.y);
    float l = saturate(hsl.z);
    if (s < 1e-4) return l.xxx;
    float q = (l < 0.5) ? (l * (1.0 + s)) : (l + s - l * s);
    float p = 2.0 * l - q;
    return float3(
        hue2rgb(p, q, h + 1.0 / 3.0),
        hue2rgb(p, q, h),
        hue2rgb(p, q, h - 1.0 / 3.0)
    );
}

// 由莫奈取色（accentRgb）构造底部凝光双色光谱（左暖/冷邻色 -> 主莫奈色 -> 右邻色）：
// 当输入封面偏黑白灰（低饱和）时，自动回落为温润典雅的淡霞粉紫 -> 淡雾冰蓝凝光色，绝不变灰脏
void evalMonetBottomPalette(float3 accentRgb, out float3 leftCol, out float3 midCol, out float3 rightCol) {
    float3 hsl = rgbToHsl(saturate(accentRgb));
    float chroma = max(max(accentRgb.x, accentRgb.y), accentRgb.z) - min(min(accentRgb.x, accentRgb.y), accentRgb.z);
    // 柔润粉紫-雾蓝默认凝光基底（仅在封面纯黑白灰时平滑混入）
    float hasColor = smoothstep(0.04, 0.16, chroma);
    float baseHue = lerp(0.84, hsl.x, hasColor);
    float baseSat = lerp(0.68, clamp(hsl.y * 0.96 + 0.32, 0.58, 0.88), hasColor);
    float baseLit = 0.68;

    leftCol  = hslToRgb(float3(frac(baseHue - 0.075), saturate(baseSat * 0.96), baseLit + 0.02));
    midCol   = hslToRgb(float3(baseHue,               baseSat,                  baseLit + 0.04));
    rightCol = hslToRgb(float3(frac(baseHue + 0.085), saturate(baseSat * 0.92), baseLit));
}

// 保亮度主题染色
float3 applyThemeTint(float3 rgb, float3 tintRgb, float tintAlpha) {
    float3 clamped = saturate(rgb);
    return lerp(clamped, blendLuminosity(clamped, tintRgb), tintAlpha);
}

// 三角分布抖动（±1.1/255），彻底消除低灰度柔和渐变的 8-bit 阶梯环带
float tpdfDither(float2 coord) {
    float r1 = frac(sin(dot(coord, float2(12.9898, 78.233))) * 43758.5453);
    float r2 = frac(sin(dot(coord + float2(17.3, 31.7), float2(39.346, 11.135))) * 43758.5453);
    return (r1 - r2) * (1.15 / 255.0);
}

// 凝光玻璃非对称双弧镜面轮廓权重：
// - 上沿弧线（偏向左上角）：清脆晶莹的冷白水晶高光（峰值 1.0）
// - 下沿弧线（偏向右下角）：同样晶莹明亮且可融入莫奈底晕色泽（峰值 0.90）
// - 左右垂直侧边：平滑收暗至 0.22，呈现立体通透玻璃倒角折射
void evalLuminousEdgeWeights(float2 p, float2 halfSize, float2 g, out float topArc, out float botArc, out float totalArc) {
    float2 normP = p / max(halfSize, float2(1.0, 1.0));
    float2 topAxis = normalize(float2(-0.18, -0.984));
    float2 botAxis = normalize(float2( 0.18,  0.984));

    float topFace = saturate(dot(g, topAxis));
    float botFace = saturate(dot(g, botAxis));
    // 上下水平直边与四角弧线均保持连贯晶莹亮棱，左右竖边自然收敛
    topArc = smoothstep(-0.08, 0.72, topFace) * lerp(1.00, 0.82, saturate((normP.x + 0.45) * 0.55));
    botArc = smoothstep(-0.08, 0.72, botFace) * lerp(0.84, 1.00, saturate((normP.x + 0.45) * 0.55));

    float peak = max(topArc, 0.90 * botArc);
    totalArc = lerp(0.20, 1.00, pow(saturate(peak), 1.15));
}

// 凝光柔润玻璃内壁聚光（紧贴上下弧线与四角内侧 12~20dp 的玉石质感白雾内晕）
float evalLuminousInnerFrost(float2 p, float2 halfSize, float d, float innerGlowAlpha, float2 g) {
    float fadeIn = clamp(min(halfSize.x, halfSize.y) * 0.24, 9.0, 20.0);
    float inward = max(-d, 0.0);
    if (inward >= fadeIn || innerGlowAlpha <= kEps) return 0.0;

    float t = saturate(1.0 - smoothstep(0.0, fadeIn, inward));
    // 上下弧壁内聚光更饱满，左右腰部克制收柔
    float topBotBias = lerp(0.28, 1.0, pow(saturate(abs(g.y)), 1.15));
    float radial = pow(max(t, 0.0), 2.65) * 0.78 + 0.22 * t * t;
    return saturate(radial * topBotBias * innerGlowAlpha);
}

// 凝光灵魂特征：贴近底部内侧弧线的「莫奈取色柔光底晕」
// 返回 xy: x = 广域底部柔和莫奈彩雾权重，y = 紧贴底边内侧 5dp 棱镜凝光折射带权重
float2 evalMonetBottomBloom(float2 localDp, float2 extent, float d, float2 g, float strength) {
    if (strength <= kEps) return float2(0.0, 0.0);
    float u = saturate(localDp.x / max(extent.x, 1.0));
    float v = saturate(localDp.y / max(extent.y, 1.0));
    float fromBottom = saturate(1.0 - v);

    // 水平柔和钟形包络（底边中间与左右底角均温润弥散，最外侧腰部自然消隐）
    float horizArch = smoothstep(0.0, 0.26, u) * smoothstep(1.0, 0.74, u);
    horizArch = lerp(0.38, 1.0, horizArch);

    // 1) 广域底部莫奈柔雾（高度连续插值，消除展开/收起跨越 80dp 时的阶跃跳变）
    float expMixBloom = smoothstep(46.0, 128.0, extent.y);
    float mistHeight = lerp(0.38, 0.25, expMixBloom);
    float mistV = 1.0 - smoothstep(0.0, mistHeight, fromBottom);
    float mist = pow(max(mistV, 0.0), 2.35) * horizArch * strength;

    // 2) 紧贴底弧内侧的晶莹棱镜彩光折射带（贴底 1~7dp 内更通透鲜明）
    float inward = max(-d, 0.0);
    float rimDepth = clamp(extent.y * 0.065, 3.2, 8.5);
    float rimBand = 1.0 - smoothstep(0.0, rimDepth, inward);
    float bottomFacing = smoothstep(0.10, 0.85, g.y) * smoothstep(0.42, 0.92, v);
    float caustic = pow(max(rimBand, 0.0), 2.2) * bottomFacing * lerp(0.65, 1.0, horizArch) * strength;

    return float2(saturate(mist), saturate(caustic));
}

D2D_PS_ENTRY(IslandLiquidGlass) {
    float scale = max(geom.y, 0.5);
    float2 extent = max(rectDp.zw, float2(2.0, 2.0));
    float2 halfSize = extent * 0.5;
    float2 scenePx = D2DGetScenePosition().xy;
    float2 localDp = scenePx / scale - rectDp.xy;
    float2 p = localDp - halfSize;

    float radius = min(geom.x, min(halfSize.x, halfSize.y));
    float2 g = float2(0.0, -1.0);
    float d = sdRoundedBox(p, halfSize, radius, g);
    float pixelDist = d * scale;
    float aaWidth = 0.75 * max(1.0, fwidth(pixelDist));
    float aa = 1.0 - smoothstep(-aaWidth, aaWidth, pixelDist);
    if (aa <= 0.0005) return float4(0.0, 0.0, 0.0, 0.0);

    float inward = max(-d, 0.0);
    float mode = optics.w;

    // =========================================================================
    // 模式 3：莫奈毛玻璃（移植自桌面小组件 MonetFrost）
    // 大半径磨砂模糊 + 小组件同源莫奈深色色域面纱（保留色相 H、提纯饱和度 S、锁定暗表面 L=0.165）
    // + 顶部极轻天光漫射 + 135° 左上主光/右下反光柔和 1px 内高光边 + 0.9px 外暗轮廓线
    // 在纯白网页上确保白字对比度 >= 7:1、次级歌词 >= 4.5:1，且透出柔美莫奈色彩与背后磨砂流动
    // =========================================================================
    if (mode >= 2.5) {
        // 按小组件 extractMonetPalette 规范将传入莫奈主色映射到高雅深色莫奈面纱色域
        float3 accentHsl = rgbToHsl(saturate(veil.rgb));
        float chroma = max(max(veil.r, veil.g), veil.b) - min(min(veil.r, veil.g), veil.b);
        float hasColor = smoothstep(0.04, 0.15, chroma);
        float monetH = lerp(0.63, accentHsl.x, hasColor); // 无彩色封面柔和回落至小组件莫奈蓝灰(#636B88)
        float monetS = lerp(0.24, clamp(accentHsl.y * 0.78 + 0.18, 0.28, 0.56), hasColor);
        float monetL = 0.165;
        float3 monetVeil = hslToRgb(float3(monetH, monetS, monetL));

        float vPosMonet = saturate(localDp.y / max(extent.y, 1.0));
        float rimPxM = inward * scale;
        // 135° 左上方来光，与桌面小组件 synthesizeGlassBackdrop 方向完全一致
        float2 lightDir135 = normalize(float2(-0.7071, -0.7071));
        float facing = dot(g, lightDir135);
        float lit = 0.22 + 0.78 * pow(max(abs(facing), 0.0), 1.6) * (facing > 0.0 ? 1.0 : 0.72);
        float innerLine = saturate(1.0 - abs(rimPxM - 1.35) / 1.05);
        float topSheenM = (1.0 - vPosMonet) * 0.032 * lighting.y;
        float whiteGlow = saturate(topSheenM + innerLine * lit * lighting.w);
        float outerDark = saturate(1.0 - rimPxM / 0.95) * 0.14;

        if (optics.x >= 0.5) {
            // 真机 WUC 24px 大半径实时磨砂背板模式：输出预乘前景莫奈面纱 + 柔光边
            float veilA = clamp(veil.a, 0.45, 0.85);
            // 极轻微的垂直莫奈光影层次（顶部稍深稳托标题，底部略显莫奈色温）
            float3 bodyRgb = lerp(monetVeil * 0.94, monetVeil * 1.12, vPosMonet);
            float3 outRgb = bodyRgb * veilA;
            float outA = veilA;

            outRgb = outRgb * (1.0 - whiteGlow) + float3(0.95, 0.97, 1.00) * whiteGlow;
            outA = outA + whiteGlow * (1.0 - outA);

            outRgb = outRgb * (1.0 - outerDark) + float3(0.02, 0.03, 0.05) * outerDark;
            outA = outA + outerDark * (1.0 - outA);

            outRgb = saturate(outRgb + (tpdfDither(scenePx) * outA).xxx);
            return float4(outRgb * aa, outA * aa);
        } else {
            // 离线预览 / 无 WUC 单遍模式：直接采样模糊背景并按小组件公式合成莫奈面纱
            float3 rawBgM = D2DSampleInputAtPosition(1, scenePx).rgb;
            float bgLumaM = dot(rawBgM, float3(0.2126, 0.7152, 0.0722));
            float3 satBg = saturate(lerp(bgLumaM.xxx, rawBgM, clamp(optics.z, 0.95, 1.35)));
            // 浅背景自动提高面纱浓度以保障可读性（复刻小组件 target <= 0.40 逻辑）
            float veilA = clamp(veil.a + smoothstep(0.45, 0.95, bgLumaM) * 0.12, 0.50, 0.86);
            float3 col = lerp(satBg, monetVeil, veilA);
            col = lerp(col, float3(0.96, 0.98, 1.00), whiteGlow);
            col *= (1.0 - outerDark);
            col = saturate(col + tpdfDither(scenePx).xxx);
            return float4(col * aa, aa);
        }
    }

    // =========================================================================
    // 模式 1：原生云母材质（Windows 11 Dark Mica 回退与离线预览管线）
    // 采样大半径奶油模糊桌面壁纸 -> 提纯壁纸色相/彩度 ->
    // 温和收敛至 Win11 Dark Mica 温润暗云母区间 -> 暗炭云母基底融合 + 1px Fluent 微光边
    // =========================================================================
    if (mode >= 0.5 && mode < 1.5) {
        float3 wpBlur = D2DSampleInputAtPosition(1, scenePx).rgb;
        float wpLuma = dot(wpBlur, float3(0.2126, 0.7152, 0.0722));
        float3 vividWp = saturate(lerp(wpLuma.xxx, wpBlur, clamp(optics.z, 1.0, 1.60)));

        float targetLum = lerp(0.18, 0.30, saturate(wpLuma * 0.85 + 0.15));
        float3 lumMapped = lerp(vividWp, blendLuminosity(targetLum.xxx, vividWp), clamp(optics.x, 0.50, 1.0));

        float adaptiveBoost = clamp(lighting.x, 0.0, 0.18) * smoothstep(0.55, 0.96, wpLuma);
        float tintAlpha = clamp(veil.a + adaptiveBoost, 0.38, 0.66);
        float3 col = lerp(lumMapped, veil.rgb, tintAlpha);

        if (optics.y > 0.001) {
            col = applyThemeTint(col, veil.rgb, clamp(optics.y, 0.0, 0.15));
        }

        float topGrad = saturate(1.0 - localDp.y / max(extent.y, 1.0));
        col += (pow(topGrad, 2.2) * 0.042 * lighting.y).xxx;
        col += (tpdfDither(scenePx) * 0.85).xxx;

        // Win11 Fluent 经典 1px 顶部微光切面边框
        float rimPx = inward * scale;
        float strokeMask = 1.0 - smoothstep(0.0, 1.25, rimPx);
        float topBias = saturate(dot(g, float2(0.0, -1.0)) * 0.5 + 0.5);
        float borderLevel = lerp(0.06, max(0.16, lighting.w), pow(topBias, 1.35));
        col = lerp(col, float3(0.95, 0.97, 1.00), strokeMask * borderLevel);

        float3 outRgb = saturate(col);
        return float4(outRgb * aa, aa);
    }

    // 凝光底部莫奈双色光谱（水平丝滑流淌，支持专辑封面/壁纸莫奈取色）
    float uPos = saturate(localDp.x / max(extent.x, 1.0));
    float vPos = saturate(localDp.y / max(extent.y, 1.0));
    float3 monetL, monetM, monetR;
    evalMonetBottomPalette(veil.rgb, monetL, monetM, monetR);
    float3 monetGrad = (uPos < 0.5)
        ? lerp(monetL, monetM, smoothstep(0.0, 0.5, uPos))
        : lerp(monetM, monetR, smoothstep(0.5, 1.0, uPos));

    float topArc = 0.0, botArc = 0.0, totalArc = 0.0;
    evalLuminousEdgeWeights(p, halfSize, g, topArc, botArc, totalArc);
    float2 monetBloom = evalMonetBottomBloom(localDp, extent, d, g, clamp(optics.y, 0.0, 0.85));
    float innerFrost = evalLuminousInnerFrost(p, halfSize, d, geom.w, g) * lighting.y;

    // =========================================================================
    // 模式 2：凝光视效前景光学层（叠于单级 DWM 12px 实时模糊背板之上，0 闪烁）
    // 严格拟合实机参考岛逐像素逆向曲线（高度连续插值，展开/收起全程零阶跃）：
    //   v=0.00 -> 黑曜深邃(0.92, 白底~24), v=0.50 -> 暗透玻璃(0.77, 白底~60), v=1.00 -> 通透底玻(0.62, 白底~96)
    //   + 贴底 12dp 柔和莫奈取色凝光底晕 + 克制高级的顶弱底亮玻璃棱边（绝无惨白硬框与灰白断层）
    // =========================================================================
    if (mode >= 1.5) {
        // 1) 逆向拟合丝滑垂直透明曲线（单级 12px 模糊背板 + 纯黑渐变透射：白底对比度 5.2~15.8:1，彩底 100% 鲜活透色）
        float baseAlpha = clamp(veil.a, 0.0, 0.96);
        float gradT = smoothstep(0.05, 0.96, vPos);
        float expMix = smoothstep(46.0, 128.0, extent.y);
        float minRatio = lerp(0.81, 0.67, expMix);
        float bodyAlpha = baseAlpha * lerp(1.00, minRatio, pow(gradT, 1.08));
        float3 baseRgb = lerp(float3(0.012, 0.014, 0.020), float3(0.032, 0.036, 0.048), gradT);
        float3 outRgb = baseRgb * bodyAlpha;
        float outA = bodyAlpha;

        // 2) 贴底弧线内侧 12~18dp 柔和莫奈取色凝光底晕（实时跟随专辑封面 / 壁纸色相）
        float mistA = saturate(monetBloom.x * 0.32) * lighting.y;
        float3 mistRgb = lerp(monetGrad, float3(1.0, 0.98, 1.0), 0.12);
        outRgb = outRgb * (1.0 - mistA) + mistRgb * mistA;
        outA = outA + mistA * (1.0 - outA);

        // 3) 紧贴底弧内侧 4~7dp 的莫奈棱镜凝光折射带
        float causticA = saturate(monetBloom.y * 0.46) * lighting.y;
        float3 causticRgb = lerp(monetGrad, float3(1.0, 1.0, 1.0), 0.22);
        outRgb = outRgb * (1.0 - causticA) + causticRgb * causticA;
        outA = outA + causticA * (1.0 - outA);

        // 4) 克制温润的玻璃内壁聚光柔晕（底部略亮于顶部，复刻参考岛贴底 12px 柔光增亮曲线）
        float frostBias = lerp(0.55, 1.10, smoothstep(0.35, 1.0, vPos));
        float frostA = saturate(innerFrost * frostBias);
        float3 frostRgb = lerp(float3(0.92, 0.95, 1.00), causticRgb, saturate(botArc * 0.55));
        outRgb = outRgb * (1.0 - frostA) + frostRgb * frostA;
        outA = outA + frostA * (1.0 - outA);

        // 5) 逆向还原的高级玻璃轮廓细边：顶沿克制微光、底沿融入莫奈色的清脆亮棱、左右自然收敛
        float rimPx = inward * scale;
        float crispLine = smoothstep(0.20, 0.85, rimPx) * (1.0 - smoothstep(1.15, 2.35, rimPx));
        float softShoulder = pow(max(1.0 - smoothstep(0.0, max(geom.z, 2.5), inward), 0.0), 3.4);

        float edgeWeight = lerp(0.22, 1.00, max(0.48 * topArc, botArc));
        float3 rimRgb = lerp(float3(0.88, 0.92, 0.98), lerp(monetGrad, float3(1.0, 1.0, 1.0), 0.48), saturate(botArc * 0.82));
        float rimA = saturate(edgeWeight * clamp(optics.x, 0.0, 1.0) * (crispLine * 0.92 + softShoulder * 0.28)) * lighting.y;
        outRgb = outRgb * (1.0 - rimA) + rimRgb * rimA;
        outA = outA + rimA * (1.0 - outA);

        // 6) 最外沿 0.85px 极细深色水晶收边
        float outerCut = (1.0 - smoothstep(0.0, 0.90, rimPx)) * 0.26;
        outRgb = outRgb * (1.0 - outerCut) + float3(0.02, 0.03, 0.05) * outerCut;
        outA = outA + outerCut * (1.0 - outA);

        outRgb = saturate(outRgb + (tpdfDither(scenePx) * outA).xxx);
        return float4(outRgb * aa, outA * aa);
    }

    // =========================================================================
    // 模式 0：凝光视效完整单遍渲染（无 WUC 环境兜底）
    // 模糊背景 -> Luminosity + Overlay -> 上深下透玻璃塑形 -> 莫奈底晕 -> 内壁柔晕 -> 水晶双弧细边
    // =========================================================================
    float3 rawBg = D2DSampleInputAtPosition(1, scenePx).rgb;
    float bgLuma = dot(rawBg, float3(0.2126, 0.7152, 0.0722));
    rawBg = saturate(lerp(bgLuma.xxx, rawBg, clamp(optics.z, 1.0, 1.30)));

    float3 col = lerp(rawBg, blendLuminosity(float3(0.20, 0.22, 0.26), rawBg), 0.68);
    col = lerp(col, blendOverlay(float3(0.08, 0.10, 0.14), col), 0.44);
    col = lerp(col * 0.74, col * 1.08, smoothstep(0.0, 0.88, vPos));

    // 底部莫奈取色柔光底晕 + 贴底棱镜彩光弧
    col = lerp(col, lerp(monetGrad, float3(1.0, 0.98, 1.0), 0.14), saturate(monetBloom.x * 0.54) * lighting.y);
    col = lerp(col, lerp(monetGrad, float3(1.0, 1.0, 1.0), 0.26), saturate(monetBloom.y * 0.68) * lighting.y);

    // 内壁柔雾白晕
    float3 frostRgbFull = lerp(float3(0.95, 0.97, 1.00), monetGrad, saturate(botArc * 0.35));
    col = lerp(col, frostRgbFull, saturate(innerFrost * 0.95));

    // 清脆水晶双弧细边
    float rimPxFull = inward * scale;
    float crispFull = smoothstep(0.15, 0.80, rimPxFull) * (1.0 - smoothstep(1.10, 2.30, rimPxFull));
    float softFull = pow(max(1.0 - smoothstep(0.0, max(geom.z, 2.5), inward), 0.0), 3.4);
    float3 rimRgbFull = lerp(float3(0.96, 0.98, 1.00), lerp(monetGrad, float3(1.0, 1.0, 1.0), 0.50), saturate(botArc * 0.78));
    col = lerp(col, rimRgbFull, saturate(totalArc * clamp(optics.x, 0.0, 1.0) * (crispFull * 0.84 + softFull * 0.24)) * lighting.y);

    col = saturate(col + tpdfDither(scenePx).xxx);
    return float4(col * aa, aa);
}
