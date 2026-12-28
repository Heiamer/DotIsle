#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifdef _WIN32
#include <d2d1_1.h>
#endif

namespace island {

/// 灵动岛双模光学玻璃着色器常量缓冲（严格 80 字节、16 字节对齐，独立于 crystal.hlsl）
struct IslandLiquidGlassParams {
    float left = 0.f;
    float top = 0.f;
    float width = 220.f;
    float height = 42.f;

    float radius = 21.f;
    float scale = 1.f;
    float rimWidth = 18.f;
    float refractionThickness = 14.f;

    float ior = 1.45f;
    float slopeFactor = 1.0f;
    float saturation = 1.20f;
    float dispersion = 0.08f;

    float tintR = 0.06f;
    float tintG = 0.07f;
    float tintB = 0.09f;
    float veilCenterAlpha = 0.28f;

    float veilEdgeAlpha = 0.46f;
    float specularBoost = 0.85f;
    float shadowStrength = 0.16f;
    float hairAlpha = 0.24f;
};

static_assert(sizeof(IslandLiquidGlassParams) == 80, "IslandLiquidGlassParams must be 16-byte aligned (80 bytes)");

/// 根据灵动岛几何、展开态、莫奈主题色与玻璃模式生成着色器参数（跨平台纯函数，便于单测）
/// refractiveLiquid = false -> 纯净均匀高斯磨砂玻璃（LightField）
/// refractiveLiquid = true  -> 超椭圆斯涅尔折射液态玻璃（LiquidGlass）
inline IslandLiquidGlassParams makeIslandLiquidGlassParams(
    float rectLeft,
    float rectTop,
    float rectWidth,
    float rectHeight,
    float cornerRadius,
    float dpiScale,
    bool isExpanded,
    bool hasLiveHostBackdrop,
    unsigned accentRgb,
    bool useMonet,
    bool refractiveLiquid = false) noexcept {
    IslandLiquidGlassParams p{};
    p.left = rectLeft;
    p.top = rectTop;
    p.width = std::max(2.f, rectWidth);
    p.height = std::max(2.f, rectHeight);
    const float minSide = std::min(p.width, p.height);
    p.radius = std::clamp(cornerRadius, 0.f, minSide * 0.5f);
    p.scale = std::clamp(dpiScale, 0.5f, 4.f);

    // 晶透玻璃采用深黑烟熏压暗基底；莫奈毛玻璃采用深邃冷蓝灰 + 莫奈主题色柔和叠合
    float baseR = refractiveLiquid ? 0.024f : 0.045f;
    float baseG = refractiveLiquid ? 0.026f : 0.056f;
    float baseB = refractiveLiquid ? 0.032f : 0.082f;
    if (useMonet || !refractiveLiquid) {
        const float ar = static_cast<float>((accentRgb >> 16) & 0xffu) / 255.f;
        const float ag = static_cast<float>((accentRgb >> 8) & 0xffu) / 255.f;
        const float ab = static_cast<float>(accentRgb & 0xffu) / 255.f;
        const float mix = refractiveLiquid ? 0.08f : (isExpanded ? 0.26f : 0.22f);
        baseR = std::clamp(baseR * (1.f - mix) + ar * 0.28f * mix, 0.02f, 0.24f);
        baseG = std::clamp(baseG * (1.f - mix) + ag * 0.28f * mix, 0.02f, 0.24f);
        baseB = std::clamp(baseB * (1.f - mix) + ab * 0.30f * mix, 0.02f, 0.28f);
    }
    p.tintR = baseR;
    p.tintG = baseG;
    p.tintB = baseB;

    if (refractiveLiquid) {
        // 晶透玻璃（LiquidGlass）：22dp 强凸镜边缘弯折折射 + 深黑烟熏清透中央 + 克制玻璃丝光外缘
        p.rimWidth = isExpanded ? 22.f : std::min(14.f, minSide * 0.38f);
        p.refractionThickness = isExpanded ? 16.f : 11.f;
        p.ior = 1.52f;
        p.slopeFactor = 0.92f;
        p.saturation = 1.18f;
        p.dispersion = 0.05f;

        p.veilCenterAlpha = hasLiveHostBackdrop
            ? (isExpanded ? 0.54f : 0.58f)
            : (isExpanded ? 0.56f : 0.60f);
        p.veilEdgeAlpha = isExpanded ? 0.30f : 0.28f;
        p.specularBoost = isExpanded ? 0.82f : 0.76f;
        p.shadowStrength = isExpanded ? 0.14f : 0.08f;
        p.hairAlpha = 0.24f;
        return p;
    }

    // 莫奈毛玻璃（MonetFrost）：奶油级超柔高斯模糊 + 柔和暗调莫奈雾感 + 左上→右下 1px 丝滑冰光边
    p.rimWidth = isExpanded ? 12.f : 6.f;
    p.refractionThickness = isExpanded ? 14.f : 10.f;
    p.ior = 1.45f;
    p.slopeFactor = 1.0f;
    p.saturation = 1.24f;
    p.dispersion = 0.0f;

    p.veilCenterAlpha = hasLiveHostBackdrop
        ? (isExpanded ? 0.46f : 0.52f)
        : (isExpanded ? 0.50f : 0.56f);
    p.veilEdgeAlpha = isExpanded ? 0.30f : 0.28f;
    p.specularBoost = isExpanded ? 0.90f : 0.84f;
    p.shadowStrength = isExpanded ? 0.14f : 0.0f;
    p.hairAlpha = 0.26f;
    return p;
}

#ifdef _WIN32
void createIslandLiquidGlass(ID2D1Factory1* factory, ID2D1DeviceContext* context, ID2D1Effect** effect);
#endif

} // namespace island
