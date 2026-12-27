#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifdef _WIN32
#include <d2d1_1.h>
#endif

namespace island {

/// 灵动岛物理液态玻璃着色器常量缓冲（严格 80 字节、16 字节对齐，独立于 crystal.hlsl）
struct IslandLiquidGlassParams {
    float left = 0.f;
    float top = 0.f;
    float width = 220.f;
    float height = 42.f;

    float radius = 21.f;
    float scale = 1.f;
    float rimWidth = 14.f;
    float refractionThickness = 8.f;

    float ior = 1.50f;
    float slopeFactor = 1.60f;
    float saturation = 1.22f;
    float dispersion = 0.45f;

    float tintR = 0.06f;
    float tintG = 0.07f;
    float tintB = 0.09f;
    float veilCenterAlpha = 0.54f;

    float veilEdgeAlpha = 0.16f;
    float specularBoost = 1.0f;
    float shadowStrength = 0.18f;
    float hairAlpha = 0.26f;
};

static_assert(sizeof(IslandLiquidGlassParams) == 80, "IslandLiquidGlassParams must be 16-byte aligned (80 bytes)");

/// 根据灵动岛几何、展开态与莫奈主题色生成物理液态玻璃参数（跨平台纯函数，便于单测）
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
    bool useMonet) noexcept {
    IslandLiquidGlassParams p{};
    p.left = rectLeft;
    p.top = rectTop;
    p.width = std::max(2.f, rectWidth);
    p.height = std::max(2.f, rectHeight);
    const float minSide = std::min(p.width, p.height);
    p.radius = std::clamp(cornerRadius, 0.f, minSide * 0.5f);
    p.scale = std::clamp(dpiScale, 0.5f, 4.f);

    // 严格克制的磨砂玻璃参数：展开面板 12 DIP 边沿 / maxShift 6 DIP；收起胶囊 6 DIP 边沿 / maxShift 3.5 DIP
    p.rimWidth = isExpanded ? 12.f : 6.f;
    p.refractionThickness = isExpanded ? 14.f : 10.f;

    p.ior = 1.50f;
    p.slopeFactor = 1.60f;
    p.saturation = 1.20f;
    // dispersion 槽位复用为最大边缘折射位移上限（DIP），严格 <= 6 DIP，彻底杜绝厚果冻畸变
    p.dispersion = isExpanded ? 6.0f : 3.5f;

    // 深空冷蓝灰磨砂玻璃基底：均匀沉稳，无论浅色还是深色壁纸均通透清晰
    float baseR = 0.062f, baseG = 0.070f, baseB = 0.092f;
    if (useMonet) {
        const float ar = static_cast<float>((accentRgb >> 16) & 0xffu) / 255.f;
        const float ag = static_cast<float>((accentRgb >> 8) & 0xffu) / 255.f;
        const float ab = static_cast<float>(accentRgb & 0xffu) / 255.f;
        const float mix = isExpanded ? 0.12f : 0.16f;
        baseR = std::clamp(baseR * (1.f - mix) + ar * 0.24f * mix, 0.03f, 0.22f);
        baseG = std::clamp(baseG * (1.f - mix) + ag * 0.24f * mix, 0.03f, 0.22f);
        baseB = std::clamp(baseB * (1.f - mix) + ab * 0.24f * mix, 0.03f, 0.22f);
    }
    p.tintR = baseR;
    p.tintG = baseG;
    p.tintB = baseB;

    // 均匀磨砂面纱：中心沉稳、边沿略微透光（绝不露出刺眼白边）
    p.veilCenterAlpha = hasLiveHostBackdrop
        ? (isExpanded ? 0.66f : 0.72f)
        : (isExpanded ? 0.74f : 0.78f);
    p.veilEdgeAlpha = hasLiveHostBackdrop
        ? (isExpanded ? 0.56f : 0.64f)
        : (isExpanded ? 0.64f : 0.70f);
    p.specularBoost = isExpanded ? 1.0f : 0.90f;
    p.shadowStrength = isExpanded ? 0.18f : 0.0f;
    p.hairAlpha = 0.21f;
    return p;
}

#ifdef _WIN32
void createIslandLiquidGlass(ID2D1Factory1* factory, ID2D1DeviceContext* context, ID2D1Effect** effect);
#endif

} // namespace island
