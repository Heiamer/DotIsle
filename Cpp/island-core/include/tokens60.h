// Auto-generated from Go/settings-center/themes/tokens60.json.
// Do not edit manually; regenerate with: python3 tools/generate_tokens60.py
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dotisle::tokens60 {

struct AlphaColor {
    uint32_t rgb;
    float alpha;
};

struct Palette {
    bool dark;
    uint32_t bgSidebar;
    uint32_t bgCanvas;
    uint32_t bgSurface;
    AlphaColor borderSurface;
    AlphaColor shadowSurface;
    bool hasSurfaceShadow;
    uint32_t bgInset;
    uint32_t bgControl;
    uint32_t bgControlSelected;
    AlphaColor shadowSelected;
    bool hasSelectedShadow;
    AlphaColor bgRowHover;
    AlphaColor bgRowActive;
    AlphaColor divider;
    uint32_t switchTrackOff;
    uint32_t textPrimary;
    uint32_t textSecondary;
    uint32_t textTertiary;
    uint32_t accent;
    uint32_t accentTextOn;
    uint32_t semFocus;
    uint32_t semWater;
    uint32_t semHealth;
    uint32_t semWarning;
    uint32_t semCritical;
    uint32_t semMusic;
};

inline constexpr float kMinFontSize = 12.0f;
inline constexpr uint32_t kCjkMaxWeight = 600u;

inline constexpr float kGrid = 4.0f;
inline constexpr float kCardPad = 20.0f;
inline constexpr float kCardGap = 16.0f;
inline constexpr float kRadiusCard = 16.0f;
inline constexpr float kRadiusControl = 10.0f;
inline constexpr float kRadiusSegment = 8.0f;
inline constexpr float kRadiusTag = 6.0f;

inline constexpr std::array<const wchar_t*, 4> kFontFallbacks = {
    L"Segoe UI Variable",
    L"Segoe UI Variable Text",
    L"Segoe UI",
    L"Noto Sans SC",
};

inline constexpr Palette kLight = {
    .dark = false,
    .bgSidebar = 0xECEEF2u,
    .bgCanvas = 0xF5F6F8u,
    .bgSurface = 0xFFFFFFu,
    .borderSurface = AlphaColor{0x0F172Au, 0.56f},
    .shadowSurface = AlphaColor{0x0F172Au, 0.04f},
    .hasSurfaceShadow = true,
    .bgInset = 0xF3F4F7u,
    .bgControl = 0x8D929Cu,
    .bgControlSelected = 0xFFFFFFu,
    .shadowSelected = AlphaColor{0x000000u, 0.08f},
    .hasSelectedShadow = true,
    .bgRowHover = AlphaColor{0x0F172Au, 0.06f},
    .bgRowActive = AlphaColor{0x0060CCu, 0.08f},
    .divider = AlphaColor{0x0F172Au, 0.56f},
    .switchTrackOff = 0x767A84u,
    .textPrimary = 0x14171Fu,
    .textSecondary = 0x23262Eu,
    .textTertiary = 0x595D66u,
    .accent = 0x0060CCu,
    .accentTextOn = 0xFFFFFFu,
    .semFocus = 0x4B46C8u,
    .semWater = 0x006794u,
    .semHealth = 0x137333u,
    .semWarning = 0x9B4400u,
    .semCritical = 0xB91620u,
    .semMusic = 0x7E5300u,
};

inline constexpr Palette kDark = {
    .dark = true,
    .bgSidebar = 0x121316u,
    .bgCanvas = 0x0E0F11u,
    .bgSurface = 0x1A1B1Fu,
    .borderSurface = AlphaColor{0xFFFFFFu, 0.45f},
    .shadowSurface = AlphaColor{0x000000u, 0.0f},
    .hasSurfaceShadow = false,
    .bgInset = 0x232429u,
    .bgControl = 0x656973u,
    .bgControlSelected = 0x121316u,
    .shadowSelected = AlphaColor{0x000000u, 0.0f},
    .hasSelectedShadow = false,
    .bgRowHover = AlphaColor{0xFFFFFFu, 0.06f},
    .bgRowActive = AlphaColor{0x52A8FFu, 0.14f},
    .divider = AlphaColor{0xFFFFFFu, 0.45f},
    .switchTrackOff = 0x7A7E89u,
    .textPrimary = 0xF7F8FAu,
    .textSecondary = 0xECEDF0u,
    .textTertiary = 0x9A9EA8u,
    .accent = 0x52A8FFu,
    .accentTextOn = 0x0B0F17u,
    .semFocus = 0x9E9CFFu,
    .semWater = 0x78D8FFu,
    .semHealth = 0x5EE07Eu,
    .semWarning = 0xFFB640u,
    .semCritical = 0xFF7B73u,
    .semMusic = 0xFFE0A8u,
};

inline constexpr const Palette& palette(bool dark) {
    return dark ? kDark : kLight;
}

inline constexpr float clampFontSize(float size) {
    return size < kMinFontSize ? kMinFontSize : size;
}

inline uint32_t mixRgb(uint32_t a, uint32_t b, float t) {
    const float u = std::clamp(t, 0.0f, 1.0f);
    auto mixChannel = [u](uint32_t ca, uint32_t cb) -> uint32_t {
        const float v = static_cast<float>(ca) + (static_cast<float>(cb) - static_cast<float>(ca)) * u;
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
    };
    const uint32_t r = mixChannel((a >> 16) & 0xFFu, (b >> 16) & 0xFFu);
    const uint32_t g = mixChannel((a >> 8) & 0xFFu, (b >> 8) & 0xFFu);
    const uint32_t bl = mixChannel(a & 0xFFu, b & 0xFFu);
    return (r << 16) | (g << 8) | bl;
}

inline uint32_t compositeOver(uint32_t base, AlphaColor overlay) {
    return mixRgb(base, overlay.rgb, overlay.alpha);
}

#if defined(__dwrite_h__) || defined(DWRITE_EXPORT)
inline const wchar_t* resolveFontFamily(IDWriteFactory* dw) {
    if (dw) {
        IDWriteFontCollection* collection = nullptr;
        if (SUCCEEDED(dw->GetSystemFontCollection(&collection)) && collection) {
            const wchar_t* chosen = nullptr;
            for (const wchar_t* family : kFontFallbacks) {
                UINT32 index = 0;
                BOOL exists = FALSE;
                if (SUCCEEDED(collection->FindFamilyName(family, &index, &exists)) && exists) {
                    chosen = family;
                    break;
                }
            }
            collection->Release();
            if (chosen) {
                return chosen;
            }
        }
    }
    return kFontFallbacks[0];
}
#endif

} // namespace dotisle::tokens60
