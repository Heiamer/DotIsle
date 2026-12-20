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
inline constexpr float kRadiusCard = 24.0f;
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
    .bgSidebar = 0xFAFAFAu,
    .bgCanvas = 0xF0F1F2u,
    .bgSurface = 0xFFFFFFu,
    .borderSurface = AlphaColor{0x0F172Au, 0.56f},
    .shadowSurface = AlphaColor{0x000000u, 0.0f},
    .hasSurfaceShadow = false,
    .bgInset = 0xF4F5F6u,
    .bgControl = 0x8D929Cu,
    .bgControlSelected = 0xFFFFFFu,
    .shadowSelected = AlphaColor{0x000000u, 0.0f},
    .hasSelectedShadow = false,
    .bgRowHover = AlphaColor{0x000000u, 0.08f},
    .bgRowActive = AlphaColor{0x0060CEu, 0.12f},
    .divider = AlphaColor{0x0F172Au, 0.56f},
    .switchTrackOff = 0x767A84u,
    .textPrimary = 0x1A1A1Au,
    .textSecondary = 0x24272Eu,
    .textTertiary = 0x595C62u,
    .accent = 0x0060CEu,
    .accentTextOn = 0xFFFFFFu,
    .semFocus = 0x4B46C8u,
    .semWater = 0x006794u,
    .semHealth = 0x116E30u,
    .semWarning = 0x9B4400u,
    .semCritical = 0xB91620u,
    .semMusic = 0x7E5300u,
};

inline constexpr Palette kDark = {
    .dark = true,
    .bgSidebar = 0x0A0A0Cu,
    .bgCanvas = 0x000000u,
    .bgSurface = 0x1A1A1Au,
    .borderSurface = AlphaColor{0xFFFFFFu, 0.45f},
    .shadowSurface = AlphaColor{0x000000u, 0.0f},
    .hasSurfaceShadow = false,
    .bgInset = 0x242426u,
    .bgControl = 0x666A73u,
    .bgControlSelected = 0x121214u,
    .shadowSelected = AlphaColor{0x000000u, 0.0f},
    .hasSelectedShadow = false,
    .bgRowHover = AlphaColor{0xFFFFFFu, 0.15f},
    .bgRowActive = AlphaColor{0x66A6FFu, 0.16f},
    .divider = AlphaColor{0xFFFFFFu, 0.45f},
    .switchTrackOff = 0x7E828Du,
    .textPrimary = 0xF2F2F2u,
    .textSecondary = 0xEDEDEFu,
    .textTertiary = 0x9E9FA6u,
    .accent = 0x66A6FFu,
    .accentTextOn = 0x0A0E14u,
    .semFocus = 0xA4A2FFu,
    .semWater = 0x78D8FFu,
    .semHealth = 0x5EE07Eu,
    .semWarning = 0xFFB640u,
    .semCritical = 0xFF827Au,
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
