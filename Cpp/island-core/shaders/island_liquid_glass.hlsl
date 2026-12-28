#define D2D_ENTRY IslandLiquidGlass
#define D2D_FULL_SHADER
#define D2D_INPUT_COUNT 2
#define D2D_INPUT0_COMPLEX
#define D2D_INPUT1_COMPLEX
#define D2D_REQUIRES_SCENE_POSITION
#include "d2d1effecthelpers.hlsli"

cbuffer LiquidGlassFrame : register(b0) {
    float4 rectDp;   // x=left, y=top, z=width, w=height (DIP)
    float4 geom;     // x=radius, y=scale, z=bezelWidth, w=thickness
    float4 optics;   // x=ior, y=displacementFactor, z=saturation, w=dispersion (<=0.001 => 均匀磨砂玻璃; >0.001 => 折射液态玻璃)
    float4 veil;     // rgb=tintColor, a=baseTintAlpha
    float4 lighting; // x=legibilityBoost, y=specularBoost, z=shadowStrength, w=hairAlpha
};

static const float kEps = 0.0001;
static const float kMaxSlope = 11.430052;
static const float kHighlightSideLevel = 0.45;
static const float2 kFrostedLightDir = float2(-0.6, -0.8);
static const float2 kLiquidLightDir = float2(0.0, -1.0);

// 苹果级 G2 连续曲线有向距离场（Continuous Squircle SDF）：
// 展开卡片（height > 72dp）自动采用平滑 G2 超椭圆曲率过渡（p = 2.65），收起胶囊自然保持精准半圆，与 D2D 几何像素级对齐
float sdRoundedBox(float2 p, float2 halfSize, float radius, out float2 g) {
    float r = clamp(radius, 1.0, min(halfSize.x, halfSize.y));
    float2 sgn = float2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
    float2 q = abs(p) - halfSize + r;
    float result = max(q.x, q.y) - r;
    g = (q.x > q.y) ? float2(sgn.x, 0.0) : float2(0.0, sgn.y);
    if (q.x > 0.0 && q.y > 0.0) {
        float squircleMix = smoothstep(34.0, 52.0, halfSize.y);
        float expP = lerp(2.0, 2.65, squircleMix);
        float2 nq = max(q / r, float2(kEps, kEps));
        float sumP = pow(nq.x, expP) + pow(nq.y, expP);
        result = (pow(sumP, 1.0 / expP) - 1.0) * r;
        float2 grad = pow(nq, (expP - 1.0).xx) * sgn;
        float gl = length(grad);
        g = (gl > kEps) ? (grad / gl) : (float2(0.7071, 0.7071) * sgn);
    }
    return result;
}

float3 sampleLiquidBackdrop(float2 px, float softMix) {
    float3 clearCol = D2DSampleInputAtPosition(0, px).rgb;
    float3 softCol = D2DSampleInputAtPosition(1, px).rgb;
    return lerp(clearCol, softCol, softMix);
}

// 灵动岛双模光学玻璃着色器：
// - 磨砂玻璃模式（optics.w <= 0.001）：100% 深度均匀高斯磨砂、零清晰杂字穿透、细腻蚀刻质感与 1px 柔和亮边
// - 液态玻璃模式（optics.w > 0.001）：中央深度柔雾防文字干扰 + 18dp 边缘斯涅尔折射（IOR 1.45）+ 柔和 RGB 色散 + 顶部晶莹弧光与底侧柔反光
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
    float aaWidth = 0.85 * max(1.0, fwidth(pixelDist));
    float aa = 1.0 - smoothstep(-aaWidth, aaWidth, pixelDist);
    if (aa <= 0.0005) return float4(0.0, 0.0, 0.0, 0.0);

    float inward = max(-d, 0.0);

    // =========================================================================
    // 分支 A：莫奈毛玻璃（MonetFrost）— 超柔奶油级高斯雾化 + 柔和莫奈暗底 + 左上→右下丝滑 1px 冰光边
    // =========================================================================
    if (optics.w <= 0.001) {
        float3 frosted = D2DSampleInputAtPosition(1, scenePx).rgb;
        float luma = dot(frosted, float3(0.2126, 0.7152, 0.0722));
        float3 col = saturate(lerp(luma.xxx, frosted, clamp(optics.z, 1.08, 1.32)));

        // 深邃奶油压暗：暗背景保留迷人彩色光晕渗透，亮背景自动压稳托住白字清晰度
        float legibility = clamp(lighting.x, 0.0, 0.45);
        float veilAlpha = clamp(veil.a + legibility * smoothstep(0.32, 0.92, luma), 0.36, 0.84);
        col = lerp(col, veil.rgb, veilAlpha);

        float topGrad = saturate(1.0 - (localDp.y / max(extent.y, 1.0)));
        float topSheen = pow(topGrad, 2.2) * 0.055 * lighting.y;

        float2 cell = floor(scenePx);
        float grain = frac(sin(dot(cell, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
        col += (grain * 0.009).xxx;

        // 左上亮、右下柔隐的 1.1px 丝滑冰光轮廓线
        float2 lightDir = normalize(kFrostedLightDir);
        float rimMask = 1.0 - smoothstep(0.0, 1.25, inward * scale);
        float topEdgeBias = 0.28 + 0.72 * saturate(dot(g, lightDir) * 0.55 + 0.45);
        float borderGlow = rimMask * lighting.w * topEdgeBias;

        float3 outRgb = saturate(col + (topSheen + borderGlow).xxx);
        return float4(outRgb * aa, aa);
    }

    // =========================================================================
    // 分支 B：晶透玻璃（LiquidGlass）— 深烟熏清透光学玻璃 + 边缘 22dp 厚壁凸镜弯折折射 + 克制细腻玻璃边
    // =========================================================================
    float bezelWidth = max(geom.z, 1.0);
    float thickness = max(geom.w, 1.0);
    float band = clamp(inward / bezelWidth, 0.0, 1.0);
    float u = 1.0 - band;
    float u2 = u * u;
    float slope = (inward <= bezelWidth)
        ? min(2.0 * u2 * u / sqrt(max(1.0 - u2 * u2, kEps)), kMaxSlope)
        : 0.0;
    float3 normal = normalize(float3(g * slope, 1.0));

    float glassIor = max(optics.x, 1.0001);
    float dispFactor = max(optics.y, 0.0);
    float3 ray = refract(float3(0.0, 0.0, -1.0), normal, 1.0 / glassIor);
    float2 shiftDp = (ray.z < 0.0)
        ? (ray.xy / -ray.z) * (thickness + inward * 0.55) * dispFactor
        : float2(0.0, 0.0);
    float maxShiftDp = max(bezelWidth * 1.35, 16.0);
    float shiftLen = length(shiftDp);
    if (shiftLen > maxShiftDp) {
        shiftDp *= (maxShiftDp / shiftLen);
    }
    float2 shiftPx = shiftDp * scale;

    float spread = clamp(optics.w, 0.0, 0.20);
    // 复刻深烟熏晶透玻璃：保持近透明清澈层次，边缘凸镜弯折清晰可见，靠深黑烟熏压暗保障前景白字锐利
    float softMix = lerp(0.06, 0.16, band);
    float3 glass;
    if (dot(shiftPx, shiftPx) < 0.0025) {
        glass = sampleLiquidBackdrop(scenePx, softMix);
    } else {
        float3 colR = sampleLiquidBackdrop(scenePx + shiftPx * (1.0 + spread), softMix);
        float3 colG = sampleLiquidBackdrop(scenePx + shiftPx, softMix);
        float3 colB = sampleLiquidBackdrop(scenePx + shiftPx * (1.0 - spread), softMix);
        glass = float3(colR.r, colG.g, colB.b);
    }

    float rawLuma = dot(glass, float3(0.2126, 0.7152, 0.0722));
    glass = saturate(lerp(rawLuma.xxx, glass, clamp(optics.z, 1.05, 1.30)));

    // 深黑烟熏光学压暗层：暗背景清透高级、亮背景自适应压深保证清晰可读
    float luma = dot(glass, float3(0.2126, 0.7152, 0.0722));
    float legibility = clamp(lighting.x, 0.0, 0.65);
    float tintAmount = min(veil.a + legibility * smoothstep(0.25, 0.88, luma), 0.84);
    glass = lerp(glass, veil.rgb, tintAmount);

    // 极克制的玻璃外缘折射反光（边缘柔和发丝光，绝不出现廉价亮白粗框）
    float topSheen = pow(saturate(1.0 - localDp.y / max(extent.y, 1.0)), 3.2) * 0.045 * lighting.y;
    glass += topSheen.xxx;

    float borderThicknessPx = 1.05;
    float outerRing = 1.0 - smoothstep(0.0, borderThicknessPx, inward * scale);
    float2 edgeLightDir = normalize(kFrostedLightDir);
    float edgeBias = 0.42 + 0.58 * saturate(dot(g, edgeLightDir) * 0.5 + 0.5);
    glass = lerp(glass, float3(0.88, 0.92, 0.98), outerRing * lighting.w * 0.52 * edgeBias);

    float rimWidthPx = 2.0;
    float rimCenterPx = borderThicknessPx + rimWidthPx * 0.5;
    float rim = 1.0 - smoothstep(0.0, rimWidthPx, abs(inward * scale - rimCenterPx));
    if (rim > 0.001) {
        float across = saturate(abs(p.x) / max(halfSize.x, 1.0));
        float sides = lerp(1.0, kHighlightSideLevel, smoothstep(0.12, 1.0, across));
        float falloff = 0.30 * band * band;
        float topDot = saturate(dot(g, kLiquidLightDir));
        float botDot = saturate(dot(g, -kLiquidLightDir));
        float spec = (topDot * sides + botDot * 0.32 * sides + 0.08) * (1.0 - falloff) * rim * lighting.y;
        glass += float3(0.86, 0.91, 0.98) * (spec * 0.24);
    }

    float3 outRgb = saturate(glass);
    return float4(outRgb * aa, aa);
}
