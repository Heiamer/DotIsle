#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::accessible {

// Minimum idle strip opacity floor (%) guaranteeing >= 4.5:1 text contrast over #FFFFFF.
inline constexpr int kMinIdleOpacityPct = 75;
inline constexpr float kMinIdleOpacity = 0.75f;

// Shared WCAG 2.2 SC 1.4.11 (>= 3.0:1) unfilled track and border opacity floors on dark surfaces.
inline constexpr float kIslandTrackUnfilledAlpha = 0.48f;
inline constexpr float kIslandTrackHoverAlpha = 0.60f;
inline constexpr float kIslandSessionBorderAlpha = 0.48f;
inline constexpr float kIslandSessionBorderHoverAlpha = 0.62f;

// LightField backdrop minimum opacity floors so composited surfaces over #FFFFFF stay dark enough
// for >= 4.5:1 muted text, artist text, and dimmed inline strip text.
inline constexpr float kLightFieldTallAlpha0 = 0.96f;
inline constexpr float kLightFieldTallAlpha1 = 0.94f;
inline constexpr float kLightFieldTallAlpha2 = 0.92f;
inline constexpr float kLightFieldTallAlpha3 = 0.90f;
inline constexpr float kLightFieldCompactAlpha0 = 0.96f;
inline constexpr float kLightFieldCompactAlpha1 = 0.94f;
inline constexpr float kLightFieldCompactAlpha2 = 0.92f;
inline constexpr float kAcrylicExpandedMinAlpha = 0.90f;
inline constexpr float kAcrylicCompactMinAlpha = 0.92f;

struct RgbF {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
};

inline constexpr RgbF unpackRgb(uint32_t hex) noexcept {
    return {
        static_cast<float>((hex >> 16) & 0xffu) / 255.f,
        static_cast<float>((hex >> 8) & 0xffu) / 255.f,
        static_cast<float>(hex & 0xffu) / 255.f,
    };
}

inline constexpr RgbF compositeOver(uint32_t fgHex, float alpha, RgbF bg) noexcept {
    const float a = std::clamp(alpha, 0.f, 1.f);
    const RgbF fg = unpackRgb(fgHex);
    return {
        fg.r * a + bg.r * (1.f - a),
        fg.g * a + bg.g * (1.f - a),
        fg.b * a + bg.b * (1.f - a),
    };
}

// Composites a 32-bit ARGB color (0xAARRGGBB) over an opaque 24-bit RGB background (0xRRGGBB).
inline constexpr uint32_t compositeArgbOver(uint32_t argb, uint32_t bgRgb) noexcept {
    const uint32_t a = (argb >> 24) & 0xffu;
    const uint32_t inv = 255u - a;
    const uint32_t fr = (argb >> 16) & 0xffu;
    const uint32_t fg = (argb >> 8) & 0xffu;
    const uint32_t fb = argb & 0xffu;
    const uint32_t br = (bgRgb >> 16) & 0xffu;
    const uint32_t bg = (bgRgb >> 8) & 0xffu;
    const uint32_t bb = bgRgb & 0xffu;
    const uint32_t r = (fr * a + br * inv + 127u) / 255u;
    const uint32_t g = (fg * a + bg * inv + 127u) / 255u;
    const uint32_t b = (fb * a + bb * inv + 127u) / 255u;
    return (r << 16) | (g << 8) | b;
}

inline double srgbChannelToLinear(float c) noexcept {
    const double v = std::clamp(static_cast<double>(c), 0.0, 1.0);
    return v <= 0.04045 ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
}

inline double relativeLuminance(RgbF rgb) noexcept {
    return 0.2126 * srgbChannelToLinear(rgb.r) + 0.7152 * srgbChannelToLinear(rgb.g) +
           0.0722 * srgbChannelToLinear(rgb.b);
}

inline double contrastRatio(RgbF a, RgbF b) noexcept {
    const double la = relativeLuminance(a);
    const double lb = relativeLuminance(b);
    const double hi = std::max(la, lb);
    const double lo = std::min(la, lb);
    return (hi + 0.05) / (lo + 0.05);
}

struct HighContrastPalette {
    bool active = false;
    uint32_t windowBg = 0x000000u;
    uint32_t windowText = 0xffffffu;
    uint32_t highlightBg = 0x1aebffu;
    uint32_t highlightText = 0x000000u;
    uint32_t buttonBg = 0x000000u;
    uint32_t buttonText = 0xffffffu;
    uint32_t disabledText = 0x3ff23fu;
    uint32_t border = 0xffffffu;

    bool operator==(const HighContrastPalette&) const = default;
};

#ifdef _WIN32
inline uint32_t colorRefToRgb(COLORREF cref) noexcept {
    return (static_cast<uint32_t>(GetRValue(cref)) << 16) | (static_cast<uint32_t>(GetGValue(cref)) << 8) |
           static_cast<uint32_t>(GetBValue(cref));
}

inline HighContrastPalette queryHighContrast() noexcept {
    HighContrastPalette hc{};
    HIGHCONTRASTW info{};
    info.cbSize = sizeof(info);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(info), &info, 0) != FALSE &&
        (info.dwFlags & HCF_HIGHCONTRASTON) != 0) {
        hc.active = true;
        hc.windowBg = colorRefToRgb(GetSysColor(COLOR_WINDOW));
        hc.windowText = colorRefToRgb(GetSysColor(COLOR_WINDOWTEXT));
        hc.highlightBg = colorRefToRgb(GetSysColor(COLOR_HIGHLIGHT));
        hc.highlightText = colorRefToRgb(GetSysColor(COLOR_HIGHLIGHTTEXT));
        hc.buttonBg = colorRefToRgb(GetSysColor(COLOR_BTNFACE));
        hc.buttonText = colorRefToRgb(GetSysColor(COLOR_BTNTEXT));
        hc.disabledText = colorRefToRgb(GetSysColor(COLOR_GRAYTEXT));
        const uint32_t frameCol = colorRefToRgb(GetSysColor(COLOR_WINDOWFRAME));
        hc.border = (frameCol != hc.windowBg) ? frameCol : hc.windowText;
    }
    return hc;
}
#else
inline HighContrastPalette queryHighContrast() noexcept {
    return HighContrastPalette{};
}
#endif

namespace detail {
struct HighContrastCache {
    std::mutex mu;
    HighContrastPalette value{};
    std::atomic<bool> initialized{false};
};

inline HighContrastCache& highContrastCache() noexcept {
    static HighContrastCache cache;
    return cache;
}
} // namespace detail

inline HighContrastPalette refreshHighContrastCache() noexcept {
    const auto fresh = queryHighContrast();
    auto& cache = detail::highContrastCache();
    std::scoped_lock lock(cache.mu);
    cache.value = fresh;
    cache.initialized.store(true, std::memory_order_release);
    return fresh;
}

inline HighContrastPalette cachedHighContrast() noexcept {
    auto& cache = detail::highContrastCache();
    if (!cache.initialized.load(std::memory_order_acquire)) {
        return refreshHighContrastCache();
    }
    std::scoped_lock lock(cache.mu);
    return cache.value;
}

// -----------------------------------------------------------------------------
// 1. Island Surface Tokens (renderer.cpp, progress.cpp, host.cpp)
// -----------------------------------------------------------------------------
struct IslandTokens {
    bool highContrast = false;
    uint32_t surfaceBg = 0x0c0c0eu;
    uint32_t surfaceBorder = 0xffffffu;
    float surfaceBorderAlpha = 0.26f;

    uint32_t textPrimary = 0xffffffu;
    uint32_t textSecondary = 0xd0d7e2u;
    uint32_t textMuted = 0xcbd5e1u;    // Replaces #8d97a6 (8.10:1 over LightField-on-white)
    float artistTextAlpha = 0.82f;     // Replaces 0.56f (8.67:1 over LightField-on-white)
    float timestampAlpha = 0.82f;      // Replaces 0.58f (8.67:1 over LightField-on-white)
    float stripSecondaryAlpha = 0.88f; // Replaces 0.58f/0.62f (6.55:1 at 75% dim over LightField-on-white)

    uint32_t primaryBtnBg = 0x1a5fd6u;        // 5.75:1 with #ffffff
    uint32_t primaryBtnHoverBg = 0x1e68e6u;   // Replaces #357bff (5.03:1 with #ffffff)
    uint32_t primaryBtnPressedBg = 0x144eb8u; // 7.47:1 with #ffffff
    uint32_t primaryBtnText = 0xffffffu;

    uint32_t secondaryBtnBg = 0xffffffu;
    float secondaryBtnAlpha = 0.18f;
    float secondaryBtnHoverAlpha = 0.26f;
    float secondaryBtnPressedAlpha = 0.34f;
    uint32_t secondaryBtnText = 0xffffffu;
    uint32_t secondaryBtnBorder = 0xffffffu;
    float secondaryBtnBorderAlpha = 0.0f;

    uint32_t trackUnfilled = 0xffffffu;
    float trackUnfilledAlpha = kIslandTrackUnfilledAlpha; // 4.09:1+ on LightField/dark
    float trackUnfilledHoverAlpha = kIslandTrackHoverAlpha;
    uint32_t trackFilled = 0xffffffu;

    uint32_t sessionPillBg = 0xffffffu;
    float sessionPillBgAlpha = 0.14f;
    float sessionPillBgHoverAlpha = 0.24f;
    uint32_t sessionPillBorder = 0xffffffu;
    float sessionPillBorderAlpha = kIslandSessionBorderAlpha; // 4.09:1+
    float sessionPillBorderHoverAlpha = kIslandSessionBorderHoverAlpha;
    uint32_t sessionPillText = 0xffffffu;

    uint32_t metricCpu = 0x5ce1f5u; // 5.39:1 even dimmed 75% on LightField-on-white
    uint32_t metricGpu = 0xb4c2ffu; // Replaces #6366f1 (4.90:1 even dimmed 75% on LightField-on-white)
    uint32_t metricRam = 0x93c5fdu; // 4.74:1 even dimmed 75% on LightField-on-white

    // Semantic activity & quota accent tokens (dark #0C0C0E / LightField / light #F5F5F7 / High Contrast).
    uint32_t accentAmber = 0xffb340u;       // 10.96:1 on #0C0C0E, 6.77:1 on LightField-over-white
    uint32_t accentSky = 0x64caffu;         // 10.64:1 on #0C0C0E, 6.58:1 on LightField-over-white
    uint32_t accentMint = 0x52e5afu;        // 12.27:1 on #0C0C0E, 7.59:1 on LightField-over-white
    uint32_t accentLilac = 0xc3a6ffu;       // 9.51:1 on #0C0C0E, 5.88:1 on LightField-over-white
    uint32_t quotaHour = 0x4da3ffu;         // 7.44:1 on #0C0C0E, 4.60:1 on LightField-over-white
    uint32_t quotaWeek = 0xc084fcu;         // 7.40:1 on #0C0C0E, 4.57:1 on LightField-over-white
    uint32_t accentMuted = 0xcbd5e1u;       // 13.16:1 on #0C0C0E, 8.14:1 on LightField-over-white
    uint32_t quotaFallbackText = 0xd3c6ffu; // 10.89:1 on #0C0C0E, 6.73:1 on LightField-over-white
};

inline IslandTokens islandTokens(const HighContrastPalette& hc, bool light = false) noexcept {
    IslandTokens t{};
    if (hc.active) {
        t.highContrast = true;
        t.surfaceBg = hc.windowBg;
        t.surfaceBorder = hc.border;
        t.surfaceBorderAlpha = 1.0f;

        t.textPrimary = hc.windowText;
        t.textSecondary = hc.windowText;
        t.textMuted = hc.windowText;
        t.artistTextAlpha = 1.0f;
        t.timestampAlpha = 1.0f;
        t.stripSecondaryAlpha = 1.0f;

        t.primaryBtnBg = hc.highlightBg;
        t.primaryBtnHoverBg = hc.highlightBg;
        t.primaryBtnPressedBg = hc.highlightBg;
        t.primaryBtnText = hc.highlightText;

        t.secondaryBtnBg = hc.buttonBg;
        t.secondaryBtnAlpha = 1.0f;
        t.secondaryBtnHoverAlpha = 1.0f;
        t.secondaryBtnPressedAlpha = 1.0f;
        t.secondaryBtnText = hc.buttonText;
        t.secondaryBtnBorder = hc.border;
        t.secondaryBtnBorderAlpha = 1.0f;

        t.trackUnfilled = hc.border;
        t.trackUnfilledAlpha = 1.0f;
        t.trackUnfilledHoverAlpha = 1.0f;
        t.trackFilled = hc.highlightBg;

        t.sessionPillBg = hc.buttonBg;
        t.sessionPillBgAlpha = 1.0f;
        t.sessionPillBgHoverAlpha = 1.0f;
        t.sessionPillBorder = hc.border;
        t.sessionPillBorderAlpha = 1.0f;
        t.sessionPillBorderHoverAlpha = 1.0f;
        t.sessionPillText = hc.buttonText;

        t.metricCpu = hc.highlightBg;
        t.metricGpu = hc.highlightBg;
        t.metricRam = hc.highlightBg;

        t.accentAmber = hc.highlightBg;
        t.accentSky = hc.highlightBg;
        t.accentMint = hc.highlightBg;
        t.accentLilac = hc.highlightBg;
        t.quotaHour = hc.highlightBg;
        t.quotaWeek = hc.highlightBg;
        t.accentMuted = hc.windowText;
        t.quotaFallbackText = hc.windowText;
        return t;
    }

    if (light) {
        t.surfaceBg = 0xf5f5f7u;
        t.surfaceBorder = 0x4b5563u;
        t.surfaceBorderAlpha = 0.72f;
        t.textPrimary = 0x0f172au;
        t.textSecondary = 0x334155u;
        t.textMuted = 0x4b5563u;
        t.trackUnfilled = 0x4b5563u;
        t.trackUnfilledAlpha = 0.72f; // 3.56:1 on #F5F5F7, 3.73:1 on #FFFFFF
        t.trackUnfilledHoverAlpha = 0.85f;
        t.trackFilled = 0x0062ccu;

        t.accentAmber = 0xb45309u;       // 4.61:1 on #F5F5F7, 5.02:1 on #FFFFFF
        t.accentSky = 0x0369a1u;         // 5.45:1 on #F5F5F7, 5.93:1 on #FFFFFF
        t.accentMint = 0x157f3du;        // 4.66:1 on #F5F5F7, 5.08:1 on #FFFFFF
        t.accentLilac = 0x7e22ceu;       // 6.41:1 on #F5F5F7, 6.98:1 on #FFFFFF
        t.quotaHour = 0x0062ccu;         // 5.33:1 on #F5F5F7, 5.80:1 on #FFFFFF
        t.quotaWeek = 0x7e22ceu;         // 6.41:1 on #F5F5F7, 6.98:1 on #FFFFFF
        t.accentMuted = 0x4b5563u;       // 6.94:1 on #F5F5F7, 7.56:1 on #FFFFFF
        t.quotaFallbackText = 0x323441u; // 11.41:1 on #F5F5F7, 12.42:1 on #FFFFFF
    }
    return t;
}

// -----------------------------------------------------------------------------
// 2. Desktop Widgets Surface Tokens (desktop_bridge.cpp)
// -----------------------------------------------------------------------------
enum class WidgetTheme {
    SolidDark = 0,
    SolidLight = 1,
    CouiLight = 2,
    CouiDark = 3,
};

inline constexpr bool isCouiWidgetTheme(WidgetTheme theme) noexcept {
    return theme == WidgetTheme::CouiLight || theme == WidgetTheme::CouiDark;
}

inline constexpr WidgetTheme parseWidgetTheme(std::string_view material, bool darkDefault = true) noexcept {
    if (material == "solidLight") return WidgetTheme::SolidLight;
    if (material == "solidDark") return WidgetTheme::SolidDark;
    if (material == "couiLight" || material == "m3eLight") return WidgetTheme::CouiLight;
    if (material == "couiDark" || material == "m3eDark") return WidgetTheme::CouiDark;
    return darkDefault ? WidgetTheme::SolidDark : WidgetTheme::SolidLight;
}

inline constexpr WidgetTheme parseWidgetTheme(std::wstring_view material, bool darkDefault = true) noexcept {
    if (material == L"solidLight") return WidgetTheme::SolidLight;
    if (material == L"solidDark") return WidgetTheme::SolidDark;
    if (material == L"couiLight" || material == L"m3eLight") return WidgetTheme::CouiLight;
    if (material == L"couiDark" || material == L"m3eDark") return WidgetTheme::CouiDark;
    return darkDefault ? WidgetTheme::SolidDark : WidgetTheme::SolidLight;
}

inline constexpr std::string_view widgetThemeKey(WidgetTheme theme) noexcept {
    switch (theme) {
    case WidgetTheme::SolidLight:
        return "solidLight";
    case WidgetTheme::CouiLight:
        return "couiLight";
    case WidgetTheme::CouiDark:
        return "couiDark";
    case WidgetTheme::SolidDark:
    default:
        return "solidDark";
    }
}

// ColorOS 17 (COUI) desktop widget structural metrics aligned to suqi8/coui (com.android.settings 17.0.0).
struct CouiWidgetMetrics {
    // Radii: coui_round_corner_xl_radius_normal_16_1 (24dp outer) -> 16dp nested sub-block -> 12dp compact inner tile.
    static constexpr float kOuterRadius = 24.0f;
    static constexpr float kInnerRadius = 16.0f;
    static constexpr float kSubInnerRadius = 12.0f;
    static constexpr float kDividerInset = 16.0f;
    static constexpr float kDividerThickness = 1.0f;
    static constexpr float kProgressHeight = 18.0f;
    static constexpr float kCompactProgressHeight = 12.0f;
    static constexpr float kPadSmall = 16.0f;
    static constexpr float kPadMedium = 16.0f;
    static constexpr float kPadLarge = 18.0f;
    static constexpr float kCompactScaleRefDip = 140.0f;
    static constexpr float kPadMinCompact = 10.0f;

    // COUI 17 typography scale (suqi8/coui TextStyles.kt).
    static constexpr float kFontHeadlineL = 28.0f;
    static constexpr float kFontHeadlineM = 20.0f;
    static constexpr float kFontHeadlineS = 18.0f;
    static constexpr int kWeightHeadlineS = 550;
    static constexpr float kFontHeadlineXS = 16.0f;
    static constexpr float kFontBodyXL = 16.0f;
    static constexpr float kFontBodyL = 15.0f;
    static constexpr float kFontBodyM = 14.0f;
    static constexpr float kFontBodyS = 13.0f;
    static constexpr float kFontBodyXS = 12.0f;

    // Adaptive card padding: 16dp baseline, scaled proportionally below 140dp to prevent clipping on compact widgets.
    static constexpr float adaptivePadding(float minSideDip) noexcept {
        if (minSideDip <= 0.0f) return kPadMinCompact;
        if (minSideDip >= kCompactScaleRefDip) return kPadSmall;
        return std::clamp(kPadSmall * (minSideDip / kCompactScaleRefDip), kPadMinCompact, kPadSmall);
    }

    static constexpr bool shouldDrawListDivider(int index, int count) noexcept { return index > 0 && index < count; }

    struct DividerSpan {
        float x0 = 0.0f;
        float x1 = 0.0f;
        constexpr bool valid() const noexcept { return x1 > x0; }
    };

    static constexpr DividerSpan listDividerSpan(float left, float right) noexcept {
        const float x0 = left + kDividerInset;
        const float x1 = right - kDividerInset;
        if (x1 <= x0) return {left, left};
        return {x0, x1};
    }

    static constexpr float kStatRowInset = 16.0f;
    static constexpr float kStatRowLabelWidth = 44.0f;
    static constexpr float kStatRowColumnGap = 8.0f;

    struct StatRowColumns {
        float labelLeft = 0.0f;
        float labelRight = 0.0f;
        float valueLeft = 0.0f;
        float valueRight = 0.0f;
        constexpr bool valid() const noexcept {
            return labelRight > labelLeft && valueLeft > labelRight && valueRight > valueLeft;
        }
        constexpr float gap() const noexcept { return valueLeft - labelRight; }
    };

    static constexpr StatRowColumns wideStatRowColumns(float groupLeft, float groupRight) noexcept {
        const float innerLeft = groupLeft + kStatRowInset;
        const float innerRight = groupRight - kStatRowInset;
        if (innerRight <= innerLeft + kStatRowColumnGap) {
            return {innerLeft, innerLeft, innerLeft, innerLeft};
        }
        const float maxLabelW = (innerRight - innerLeft - kStatRowColumnGap) * 0.5f;
        const float labelW = std::min(kStatRowLabelWidth, std::max(0.0f, maxLabelW));
        const float labelRight = innerLeft + labelW;
        const float valueLeft = labelRight + kStatRowColumnGap;
        return {innerLeft, labelRight, valueLeft, innerRight};
    }
};

struct WidgetTokens {
    bool light = false;
    bool highContrast = false;
    bool coui = false;
    float outerRadius = 24.0f;
    float cardAlpha = 1.0f;
    uint32_t canvasBg = 0x1c1c1eu;
    uint32_t cardBg = 0x1c1c1eu;
    uint32_t cardBgArgb = 0xff1c1c1eu;
    uint32_t floatingBg = 0x1c1c1eu;
    uint32_t surfaceContainer = 0x2c2c2eu;
    uint32_t surfaceContainerArgb = 0xff2c2c2eu;
    uint32_t primaryContainer = 0x3a3a3cu;
    uint32_t primaryContainerArgb = 0xff3a3a3cu;
    uint32_t onPrimaryContainer = 0xffffffu;
    uint32_t accent = 0x4da3ffu;
    uint32_t accentText = 0x4da3ffu;
    uint32_t accentSolid = 0x2b59ffu;
    uint32_t onAccent = 0xffffffu;
    uint32_t stopIndicator = 0x4da3ffu;
    uint32_t border = 0xffffffu;
    float borderAlpha = 0.24f;
    uint32_t textPrimary = 0xffffffu;
    float textPrimaryAlpha = 1.0f;
    uint32_t textPrimaryArgb = 0xffffffffu;
    uint32_t textSecondary = 0xebebf5u;
    float textSecondaryAlpha = 0.78f;
    uint32_t textSecondaryArgb = 0xc7ebebf5u;
    uint32_t textTertiary = 0xebebf5u;
    float textTertiaryAlpha = 0.72f; // Replaces 0.30f (7.99:1 on #1c1c1e)
    uint32_t textTertiaryArgb = 0xb8ebebf5u;
    uint32_t hoverOverlay = 0xffffffu;
    float hoverOverlayAlpha = 0.08f;
    uint32_t hoverOverlayArgb = 0x14ffffffu;
    uint32_t pressOverlay = 0xffffffu;
    float pressOverlayAlpha = 0.14f;
    uint32_t pressOverlayArgb = 0x24ffffffu;
    uint32_t divider = 0x767680u;
    float dividerAlpha = 0.65f;
    uint32_t trackBg = 0x9898a2u;
    float trackBgAlpha = 0.72f; // 3.74:1 on #1c1c1e
    uint32_t pillBg = 0x787880u;
    float pillBgAlpha = 0.28f;
    uint32_t sliderTrack = 0x767680u; // Replaces #2c2c2e (3.79:1 on #1c1c1e)
    uint32_t sliderFill = 0xffffffu;
    uint32_t red = 0xff6961u;       // 6.03:1 on #1c1c1e
    uint32_t blue = 0x4da3ffu;      // 6.48:1 on #1c1c1e
    uint32_t green = 0x30d158u;     // 8.42:1 on #1c1c1e
    uint32_t cyan = 0x64d2ffu;      // 9.89:1 on #1c1c1e
    uint32_t pink = 0xff6b8bu;      // 6.26:1 on #1c1c1e
    uint32_t amber = 0xffb340u;     // 9.54:1 on #1c1c1e
    uint32_t orange = 0xffa033u;    // 8.37:1 on #1c1c1e
    uint32_t purple = 0xc084fcu;    // 6.44:1 on #1c1c1e
    uint32_t yellow = 0xffd60au;    // 12.6:1 on #1c1c1e
    uint32_t badgeFill = 0xc81e1eu; // Calendar today badge fill (5.74:1 with #ffffff)
    uint32_t badgeText = 0xffffffu;
};

inline WidgetTokens widgetTokens(bool light, float requestedOpacity, const HighContrastPalette& hc) noexcept {
    WidgetTokens t{};
    if (hc.active) {
        t.light = false;
        t.highContrast = true;
        t.cardAlpha = 1.0f;
        t.canvasBg = hc.windowBg;
        t.cardBg = hc.windowBg;
        t.floatingBg = hc.windowBg;
        t.surfaceContainer = hc.buttonBg;
        t.primaryContainer = hc.highlightBg;
        t.onPrimaryContainer = hc.highlightText;
        t.accent = hc.highlightBg;
        t.accentText = hc.highlightBg;
        t.accentSolid = hc.highlightBg;
        t.onAccent = hc.highlightText;
        t.stopIndicator = hc.highlightBg;
        t.border = hc.border;
        t.borderAlpha = 1.0f;
        t.textPrimary = hc.windowText;
        t.textSecondary = hc.windowText;
        t.textSecondaryAlpha = 1.0f;
        t.textTertiary = hc.windowText;
        t.textTertiaryAlpha = 1.0f;
        t.divider = hc.border;
        t.dividerAlpha = 1.0f;
        t.trackBg = hc.border;
        t.trackBgAlpha = 1.0f;
        t.pillBg = hc.buttonBg;
        t.pillBgAlpha = 1.0f;
        t.sliderTrack = hc.border;
        t.sliderFill = hc.highlightBg;
        t.red = hc.highlightBg;
        t.blue = hc.highlightBg;
        t.green = hc.highlightBg;
        t.cyan = hc.highlightBg;
        t.pink = hc.highlightBg;
        t.amber = hc.highlightBg;
        t.orange = hc.highlightBg;
        t.purple = hc.highlightBg;
        t.yellow = hc.highlightBg;
        t.badgeFill = hc.highlightBg;
        t.badgeText = hc.highlightText;
        return t;
    }

    t.light = light;
    t.cardAlpha = std::clamp(requestedOpacity, 0.05f, 1.0f);
    if (light) {
        t.canvasBg = 0xf5f5f7u;
        t.cardBg = 0xffffffu;
        t.surfaceContainer = 0xf2f2f7u;
        t.primaryContainer = 0xe5f0ffu;
        t.onPrimaryContainer = 0x004fa6u;
        t.accent = 0x0062ccu;
        t.accentText = 0x0062ccu;
        t.accentSolid = 0x0062ccu;
        t.onAccent = 0xffffffu;
        t.stopIndicator = 0x0062ccu;
        t.border = 0x767680u;
        t.borderAlpha = 0.60f;
        t.textPrimary = 0x1c1c1eu;
        t.textSecondary = 0x4b4b52u;
        t.textSecondaryAlpha = 1.0f;
        t.textTertiary = 0x595960u; // 6.95:1 on #ffffff
        t.textTertiaryAlpha = 1.0f;
        t.divider = 0x767680u;
        t.dividerAlpha = 0.50f;
        t.trackBg = 0x767680u;
        t.trackBgAlpha = 0.80f; // 3.11:1 on #ffffff
        t.pillBg = 0x787880u;
        t.pillBgAlpha = 0.16f;
        t.sliderTrack = 0x85858fu; // Replaces #e5e5ea (3.65:1 on #ffffff)
        t.sliderFill = 0x1c1c1eu;
        t.red = 0xc81e1eu;       // Replaces #ff3b30 (5.74:1 on #ffffff)
        t.blue = 0x0062ccu;      // Replaces #007aff (5.80:1 on #ffffff)
        t.green = 0x157f3du;     // Replaces #34c759 (5.08:1 on #ffffff)
        t.cyan = 0x0369a1u;      // Replaces #32ade6 (5.93:1 on #ffffff)
        t.pink = 0xbe123cu;      // Replaces #ff2d55 (6.29:1 on #ffffff)
        t.amber = 0xb45309u;     // Replaces #ff9f0a (5.02:1 on #ffffff)
        t.orange = 0xc2410cu;    // Replaces #ff9500 (5.18:1 on #ffffff)
        t.purple = 0x7e22ceu;    // Replaces #af52de (6.98:1 on #ffffff)
        t.yellow = 0xa16207u;    // Replaces #ffd60a (4.92:1 on #ffffff)
        t.badgeFill = 0xc81e1eu; // 5.74:1 with #ffffff
        t.badgeText = 0xffffffu;
    }
    return t;
}

inline WidgetTokens widgetTokens(WidgetTheme theme, float requestedOpacity, const HighContrastPalette& hc) noexcept {
    if (theme == WidgetTheme::SolidDark) return widgetTokens(false, requestedOpacity, hc);
    if (theme == WidgetTheme::SolidLight) return widgetTokens(true, requestedOpacity, hc);

    if (hc.active) {
        WidgetTokens t = widgetTokens(theme == WidgetTheme::CouiLight, requestedOpacity, hc);
        t.coui = true;
        t.outerRadius = CouiWidgetMetrics::kOuterRadius;
        return t;
    }

    WidgetTokens t{};
    t.coui = true;
    t.outerRadius = CouiWidgetMetrics::kOuterRadius;
    t.cardAlpha = std::clamp(requestedOpacity, 0.05f, 1.0f);

    if (theme == WidgetTheme::CouiLight) {
        // ColorOS 17 (COUI) Light aligned to suqi8/coui (com.android.settings 17.0.0):
        // Pure white #FFFFFF card, #F0F1F2 canvas/nested groove, #0080FF primary, #260080FF tertiaryContainer,
        // #E6/#8A/#42 black label hierarchy, #14000000 hover / #1F000000 press.
        t.light = true;
        t.canvasBg = 0xf0f1f2u;
        t.cardBg = 0xffffffu;
        t.cardBgArgb = 0xffffffffu;
        t.floatingBg = 0xffffffu;
        t.surfaceContainer = 0xf0f1f2u;
        t.surfaceContainerArgb = 0xfff0f1f2u;
        t.primaryContainerArgb = 0x260080ffu;
        t.primaryContainer = compositeArgbOver(t.primaryContainerArgb, t.cardBg); // #D9ECFF
        t.onPrimaryContainer = 0x0052b4u;                                         // 6.07:1 on #D9ECFF
        t.accent = 0x0080ffu;      // suqi8/coui primary #0080FF (3.80:1 on #FFFFFF, >= 3.0:1 non-text UI)
        t.accentText = 0x0066ccu;  // WCAG 2.2 AA accent text (5.57:1 on #FFFFFF, 4.92:1 on #F0F1F2)
        t.accentSolid = 0x0080ffu; // suqi8/coui primary #0080FF
        t.onAccent = 0xffffffu;
        t.stopIndicator = 0x0080ffu;
        t.border = 0x000000u;
        t.borderAlpha = 20.0f / 255.0f; // #14000000 subtle 1px hairline border
        t.textPrimaryArgb = 0xe6000000u;
        t.textPrimary = compositeArgbOver(t.textPrimaryArgb, t.cardBg); // #191919 (17.58:1 on #FFFFFF)
        t.textPrimaryAlpha = 230.0f / 255.0f;
        t.textSecondaryArgb = 0x8a000000u;
        t.textSecondary = compositeArgbOver(t.textSecondaryArgb, t.cardBg); // #757575 (4.61:1 on #FFFFFF)
        t.textSecondaryAlpha = 138.0f / 255.0f;
        t.textTertiaryArgb = 0x89000000u;
        t.textTertiary = compositeArgbOver(t.textTertiaryArgb, t.cardBg); // #767676 (4.54:1 on #FFFFFF, WCAG AA)
        t.textTertiaryAlpha = 137.0f / 255.0f;
        t.hoverOverlay = 0x000000u;
        t.hoverOverlayAlpha = 20.0f / 255.0f; // #14000000
        t.hoverOverlayArgb = 0x14000000u;
        t.pressOverlay = 0x000000u;
        t.pressOverlayAlpha = 31.0f / 255.0f; // #1F000000
        t.pressOverlayArgb = 0x1f000000u;
        t.divider = 0x000000u;
        t.dividerAlpha = 20.0f / 255.0f; // #14000000 subtle 1px divider
        t.trackBg = 0x868c9au;           // 3.37:1 on #FFFFFF (WCAG 1.4.11)
        t.trackBgAlpha = 1.0f;
        t.pillBg = 0xf0f1f2u;
        t.pillBgAlpha = 1.0f;
        t.sliderTrack = 0xe5e6eau; // COUI 17 18px capsule track
        t.sliderFill = 0x0080ffu;  // suqi8/coui primary #0080FF (3.04:1 on #E5E6EA, 3.80:1 on #FFFFFF)
        t.red = 0xc92a2au;
        t.blue = 0x0080ffu;
        t.green = 0x006b48u;
        t.cyan = 0x0369a1u;
        t.pink = 0xbe123cu;
        t.amber = 0x8c4500u;
        t.orange = 0xc2410cu;
        t.purple = 0x4338cau;
        t.yellow = 0xa16207u;
        t.badgeFill = 0x0080ffu;
        t.badgeText = 0xffffffu;
        return t;
    }

    // WidgetTheme::CouiDark aligned to suqi8/coui (com.android.settings 17.0.0):
    // #000000 OLED canvas, #1AFFFFFF card (#1A1A1A on black), #1E1E1E floating surface, #14FFFFFF groove (#141414),
    // #1A8CFF primary, #5C9DFF dark primary text, #401A8CFF tertiaryContainer (#1A3753 on card),
    // #E6/#8A/#4D white label hierarchy, #26FFFFFF hover / #33FFFFFF press.
    t.light = false;
    t.canvasBg = 0x000000u;
    t.cardBgArgb = 0x1affffffu;
    t.cardBg = compositeArgbOver(t.cardBgArgb, t.canvasBg); // #1A1A1A
    t.floatingBg = 0x1e1e1eu;
    t.surfaceContainerArgb = 0x14ffffffu;
    t.surfaceContainer = compositeArgbOver(t.surfaceContainerArgb, t.canvasBg); // #141414
    t.primaryContainerArgb = 0x401a8cffu;
    t.primaryContainer = compositeArgbOver(t.primaryContainerArgb, t.cardBg); // #1A3753
    t.onPrimaryContainer = 0x5c9dffu;                                         // 4.52:1 on #1A3753
    t.accent = 0x5c9dffu;                                                     // 6.40:1 on #1A1A1A, 6.77:1 on #141414
    t.accentText = 0x5c9dffu;                                                 // 6.40:1 on #1A1A1A, 6.08:1 on #1E1E1E
    t.accentSolid = 0x1a8cffu;                                                // 5.44:1 with #001433
    t.onAccent = 0x001433u;
    t.stopIndicator = 0x1a8cffu;
    t.border = 0xffffffu;
    t.borderAlpha = 34.0f / 255.0f; // #22FFFFFF subtle 1px inner hairline border
    t.textPrimaryArgb = 0xe6ffffffu;
    t.textPrimary = compositeArgbOver(t.textPrimaryArgb, t.cardBg); // #E9E9E9 (14.28:1 on #1A1A1A)
    t.textPrimaryAlpha = 230.0f / 255.0f;
    t.textSecondaryArgb = 0x8affffffu;
    t.textSecondary = compositeArgbOver(t.textSecondaryArgb, t.cardBg); // #969696 (5.88:1 on #1A1A1A)
    t.textSecondaryAlpha = 138.0f / 255.0f;
    t.textTertiaryArgb = 0x78ffffffu;
    t.textTertiary = compositeArgbOver(t.textTertiaryArgb, t.cardBg); // #868686 (4.78:1 on #1A1A1A, 4.58:1 on #1E1E1E)
    t.textTertiaryAlpha = 120.0f / 255.0f;
    t.hoverOverlay = 0xffffffu;
    t.hoverOverlayAlpha = 38.0f / 255.0f; // #26FFFFFF
    t.hoverOverlayArgb = 0x26ffffffu;
    t.pressOverlay = 0xffffffu;
    t.pressOverlayAlpha = 51.0f / 255.0f; // #33FFFFFF
    t.pressOverlayArgb = 0x33ffffffu;
    t.divider = 0xffffffu;
    t.dividerAlpha = 36.0f / 255.0f; // #24FFFFFF subtle 1px divider
    t.trackBg = 0x727885u;           // 3.93:1 on #1A1A1A (WCAG 1.4.11)
    t.trackBgAlpha = 1.0f;
    t.pillBg = t.surfaceContainer;
    t.pillBgAlpha = 1.0f;
    t.sliderTrack = 0x2c2c2eu; // COUI 17 18px capsule track
    t.sliderFill = 0x1a8cffu;  // suqi8/coui dark primary #1A8CFF (4.14:1 on #2C2C2E, 5.17:1 on #1A1A1A)
    t.red = 0xff7b73u;
    t.blue = 0x1a8cffu;
    t.green = 0x4ade80u;
    t.cyan = 0x64d2ffu;
    t.pink = 0xff7aa0u;
    t.amber = 0xffb84du;
    t.orange = 0xffa447u;
    t.purple = 0xc494ffu;
    t.yellow = 0xffd93du;
    t.badgeFill = 0x1a8cffu;
    t.badgeText = 0x001433u;
    return t;
}

// -----------------------------------------------------------------------------
// 3. Consent Dialog Surface Tokens (consent.cpp)
// -----------------------------------------------------------------------------
struct ConsentTokens {
    bool highContrast = false;
    uint32_t bg = 0x16181du;
    uint32_t cardBg = 0x1e2027u;
    uint32_t border = 0x525866u;
    uint32_t fg = 0xf4f6fau;
    uint32_t muted = 0xb8c0ccu;
    float mutedAlpha = 1.0f;
    uint32_t badgeBg = 0x0062ccu;
    float badgeBgAlpha = 0.22f;
    uint32_t badgeFg = 0x4da3ffu;
    uint32_t closeHoverBg = 0xffffffu;
    float closeHoverAlpha = 0.14f;
    uint32_t statusReady = 0x4ade80u; // 10.19:1 on #16181d
    uint32_t cancelBg = 0x262934u;
    uint32_t cancelHoverBg = 0x313645u;
    uint32_t cancelText = 0xf4f6fau;
    uint32_t acceptBg = 0x0062ccu;      // Replaces #007aff (5.80:1 with #ffffff)
    uint32_t acceptHoverBg = 0x004fa6u; // 7.87:1 with #ffffff
    uint32_t acceptText = 0xffffffu;
    uint32_t acceptDisabledBg = 0x2b303cu;
    uint32_t acceptDisabledText = 0xb8c0ccu;
};

inline ConsentTokens consentTokens(bool light, const HighContrastPalette& hc) noexcept {
    ConsentTokens t{};
    if (hc.active) {
        t.highContrast = true;
        t.bg = hc.windowBg;
        t.cardBg = hc.windowBg;
        t.border = hc.border;
        t.fg = hc.windowText;
        t.muted = hc.windowText;
        t.mutedAlpha = 1.0f;
        t.badgeBg = hc.highlightBg;
        t.badgeBgAlpha = 1.0f;
        t.badgeFg = hc.highlightText;
        t.closeHoverBg = hc.highlightBg;
        t.closeHoverAlpha = 1.0f;
        t.statusReady = hc.windowText;
        t.cancelBg = hc.buttonBg;
        t.cancelHoverBg = hc.highlightBg;
        t.cancelText = hc.buttonText;
        t.acceptBg = hc.highlightBg;
        t.acceptHoverBg = hc.highlightBg;
        t.acceptText = hc.highlightText;
        t.acceptDisabledBg = hc.buttonBg;
        t.acceptDisabledText = hc.disabledText;
        return t;
    }

    if (light) {
        t.bg = 0xf8f9fcu;
        t.cardBg = 0xffffffu;
        t.border = 0x8a92a3u; // >= 3.0:1 on #ffffff / #f8f9fc
        t.fg = 0x18191cu;
        t.muted = 0x4b5563u; // Replaces #6b7280@0.92 (7.18:1 on #f8f9fc)
        t.mutedAlpha = 1.0f;
        t.badgeBg = 0x0062ccu;
        t.badgeBgAlpha = 0.14f;
        t.badgeFg = 0x0062ccu;
        t.closeHoverBg = 0x000000u;
        t.closeHoverAlpha = 0.10f;
        t.statusReady = 0x157f3du; // Replaces #16a34a@0.95 (4.82:1 on #f8f9fc)
        t.cancelBg = 0xeef1f6u;
        t.cancelHoverBg = 0xe2e7f0u;
        t.cancelText = 0x18191cu;
        t.acceptBg = 0x0062ccu;      // Replaces #007aff (5.80:1 with #ffffff)
        t.acceptHoverBg = 0x004fa6u; // 7.87:1 with #ffffff
        t.acceptText = 0xffffffu;
        t.acceptDisabledBg = 0xdbe2eeu;
        t.acceptDisabledText = 0x4b5563u;
    }
    return t;
}

// -----------------------------------------------------------------------------
// 4. Updater Surface Tokens (updater_app.cpp)
// -----------------------------------------------------------------------------
struct UpdaterTokens {
    bool highContrast = false;
    uint32_t cardBg = 0x161922u;
    uint32_t border = 0xffffffu;
    float borderAlpha = 0.45f; // >= 3.0:1 on #232630
    uint32_t tileBg = 0xffffffu;
    float tileBgAlpha = 0.12f;
    uint32_t tileBorder = 0xffffffu;
    float tileBorderAlpha = 0.32f;
    uint32_t tileGlyph = 0xffffffu;
    uint32_t title = 0xffffffu;
    uint32_t titleError = 0xff6961u;
    uint32_t muted = 0xb8c0ccu; // 7.20:1 on #232630
    float mutedAlpha = 0.92f;
    uint32_t success = 0x30d158u;
    uint32_t trackUnfilled = 0xffffffu;
    float trackUnfilledAlpha = 0.48f; // Replaces 0.16f (4.62:1 on #232630)
    uint32_t trackFilled = 0xffffffu;
};

inline UpdaterTokens updaterTokens(const HighContrastPalette& hc) noexcept {
    UpdaterTokens t{};
    if (!hc.active) return t;
    t.highContrast = true;
    t.cardBg = hc.windowBg;
    t.border = hc.border;
    t.borderAlpha = 1.0f;
    t.tileBg = hc.buttonBg;
    t.tileBgAlpha = 1.0f;
    t.tileBorder = hc.border;
    t.tileBorderAlpha = 1.0f;
    t.tileGlyph = hc.buttonText;
    t.title = hc.windowText;
    t.titleError = hc.windowText;
    t.muted = hc.windowText;
    t.mutedAlpha = 1.0f;
    t.success = hc.highlightBg;
    t.trackUnfilled = hc.border;
    t.trackUnfilledAlpha = 1.0f;
    t.trackFilled = hc.highlightBg;
    return t;
}

} // namespace island::accessible
