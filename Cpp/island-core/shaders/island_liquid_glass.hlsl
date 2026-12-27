#define D2D_ENTRY IslandLiquidGlass
#define D2D_FULL_SHADER
#define D2D_INPUT_COUNT 2
#define D2D_INPUT0_COMPLEX
#define D2D_INPUT1_COMPLEX
#define D2D_REQUIRES_SCENE_POSITION
#include "d2d1effecthelpers.hlsli"

cbuffer LiquidGlassFrame : register(b0) {
    float4 rectDp;   // x=left, y=top, z=width, w=height (DIP)
    float4 geom;     // x=radius, y=scale, z=rimWidth, w=refractionThickness
    float4 optics;   // x=ior, y=slopeFactor, z=saturation, w=dispersion
    float4 veil;     // rgb=tintColor, a=veilCenterAlpha
    float4 lighting; // x=veilEdgeAlpha, y=specularBoost, z=shadowStrength, w=hairAlpha
};

static const float2 kLightDir = float2(-0.6, -0.8);

float sdRoundedBox(float2 p, float2 halfSize, float radius) {
    float r = min(radius, min(halfSize.x, halfSize.y));
    float2 q = abs(p) - halfSize + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float2 calcRoundedBoxNormal(float2 p, float2 halfSize, float radius) {
    float r = min(radius, min(halfSize.x, halfSize.y));
    float2 q = abs(p) - halfSize + r;
    float2 s = float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    float2 g = (q.x > 0.0 || q.y > 0.0)
        ? normalize(max(q, 0.0) + float2(1e-5, 1e-5))
        : (q.x > q.y ? float2(1.0, 0.0) : float2(0.0, 1.0));
    return g * s;
}

// 纯净高级磨砂玻璃着色器（Frosted Glass）：100% 均匀丝滑高斯磨砂透底、零液态折射扭曲、细腻顶边漫反射高光与 1px 玻璃发丝边
D2D_PS_ENTRY(IslandLiquidGlass) {
    float scale = max(geom.y, 0.5);
    float2 extent = max(rectDp.zw, float2(2.0, 2.0));
    float2 halfSize = extent * 0.5;
    float2 scenePx = D2DGetScenePosition().xy;
    float2 localDp = scenePx / scale - rectDp.xy;
    float2 p = localDp - halfSize;

    float radius = min(geom.x, min(halfSize.x, halfSize.y));
    float d = sdRoundedBox(p, halfSize, radius);
    float pixelDist = d * scale;
    float aaWidth = 0.72 * max(1.0, fwidth(pixelDist));
    float aa = 1.0 - smoothstep(-aaWidth, aaWidth, pixelDist);
    if (aa <= 0.0005) return float4(0.0, 0.0, 0.0, 0.0);

    float inward = max(-d, 0.0);
    float2 n = calcRoundedBoxNormal(p, halfSize, radius);

    // 1) 100% 纯净均匀高斯磨砂透底（零边缘透镜折射位移，零边沿清晰杂纹）
    float3 frosted = D2DSampleInputAtPosition(1, scenePx).rgb;

    // 2) 磨砂玻璃色彩提纯（保留壁纸通透色彩氛围，绝不灰脏）
    float luma = dot(frosted, float3(0.2126, 0.7152, 0.0722));
    float3 col = saturate(lerp(luma.xxx, frosted, clamp(optics.z, 1.05, 1.28)));

    // 3) 均匀丝绒磨砂面纱（全卡面一致，托住白字高对比度）
    float veilAlpha = clamp(veil.a, 0.25, 0.88);
    col = lerp(col, veil.rgb, veilAlpha);

    // 4) 极轻微顶部自然漫反射柔光（模拟平面磨砂玻璃受顶光照明，绝非厚重水滴反光）
    float topGrad = saturate(1.0 - (localDp.y / max(extent.y, 1.0)));
    float topSheen = pow(topGrad, 2.6) * 0.055 * lighting.y;

    // 5) 亚像素微弱磨砂颗粒纹理（极克制 ±0.008 蚀刻玻璃触感，去塑料感）
    float2 cell = floor(scenePx);
    float grain = frac(sin(dot(cell, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    col += (grain * 0.014).xxx;

    // 6) 精致 1px 平面磨砂玻璃外轮廓 + 柔和左上顶边微亮丝线
    float2 lightDir = normalize(kLightDir);
    float rimMask = 1.0 - smoothstep(0.0, 1.25, inward * scale);
    float topEdgeBias = 0.62 + 0.38 * saturate(dot(n, lightDir) * 0.5 + 0.5);
    float borderGlow = rimMask * lighting.w * topEdgeBias;

    // 极轻微底部内收暗边（1.5px 细腻收口）
    float bottomShade = saturate(dot(n, -lightDir)) * (1.0 - smoothstep(0.0, 2.5, inward)) * lighting.z * 0.28;
    col *= saturate(1.0 - bottomShade);

    float3 outRgb = saturate(col + (topSheen + borderGlow).xxx);
    return float4(outRgb * aa, aa);
}
