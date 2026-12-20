#pragma once

#include "squircle.h"

#include <cstdint>
#include <string>

namespace dotisle::cc {

enum class ThemeMode {
    Light,
    Dark,
};

struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    static constexpr Color fromHex(uint32_t rgb, float alpha = 1.0f) noexcept {
        return Color{
            static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
            static_cast<float>(rgb & 0xFFu) / 255.0f,
            alpha,
        };
    }

    [[nodiscard]] Color withAlpha(float alpha) const noexcept { return Color{r, g, b, alpha}; }

    [[nodiscard]] std::string toCssRgba() const;
    [[nodiscard]] std::string toCssHex() const;
};

struct Gradient {
    Color start;
    Color end;
};

struct Radii {
    float heroCard = 24.0f;
    float bentoCard = 20.0f;
    float brandCard = 20.0f;
    float cardPadding = 16.0f;
    float innerTile = 16.0f;
    float segmentedInnerCorner = 6.0f;
    float segmentedGap = 3.0f;
    float dividerInset = 16.0f;
    float inputField = 16.0f;
    float searchPill = 9999.0f;
    float sliderTrack = 9.0f;
    float fullPill = 9999.0f;
    float navPill = 9999.0f;
    float buttonPill = 9999.0f;
    float iconBadge = 12.0f;
    float segmentedOuter = 18.0f;
    float segmentedThumb = 14.0f;
    float miniPill = 9999.0f;
};

struct ThemeTokens {
    ThemeMode mode = ThemeMode::Light;
    bool highContrast = false;
    Radii radii{};

    // ColorOS 17 (COUI) Inverted Surface Hierarchy
    Color surface;
    Color surfaceContainerLowest;
    Color surfaceContainerLow;
    Color surfaceContainer;
    Color surfaceContainerHigh;
    Color surfaceContainerHighest;
    Color primary;
    Color primaryContainer;
    Color onPrimaryContainer;
    Color primaryFixed;
    Color onPrimaryFixed;
    Color secondaryContainer;
    Color onSecondaryContainer;
    Color onSurface;
    Color onSurfaceVariant;
    Color outline;
    Color outlineVariant;

    // Canvas & ambient glow
    Color canvasBg;
    Color ambientGlowTopLeft;
    Color ambientGlowBottomRight;

    // Navigation rail
    Color navRailBg;
    Color navRailBorder;
    Color navPillActiveBg;
    Color navPillHoverBg;
    Color navPillActiveText;

    // Grouping cards & sub-surfaces (Light: #FFFFFF zero shadow; Dark AMOLED: #1C1C1E + subtle 1px border)
    Color cardBg;
    Color cardElevatedBg;
    Color cardBorder;
    Color borderStrong;
    Color cardSpecularTop;
    Color cardShadowNear;
    Color cardShadowFar;
    Color pressOverlay;

    // Hero Island stage
    Color heroStageTop;
    Color heroStageBottom;
    Color heroStageGlow;
    Color heroStageBorder;

    // Tactile tiles & COUI 17 controls
    Color tileOffBg;
    Color tileOffHoverBg;
    Color tileOffBorder;
    Color tileIconBadgeOffBg;
    Color sliderTrackBg;
    Color sliderFillBg;
    Color switchTrackOn;
    Color switchTrackOff;
    Color switchThumb;
    Color segmentedBg;
    Color segmentedThumbBg;

    // ColorOS 17 luminous accents
    Gradient accentGradient;
    Color accentSolid;
    Color accentSoftBg;
    Color accentBorder;
    Color success;
    Color successSoftBg;
    Color warning;
    Color warningSoftBg;
    Color danger;
    Color onDanger;
    Color dangerSoftBg;
    Color indigo;
    Color indigoSoftBg;
    Color sponsorRose;
    Color sponsorRoseSoftBg;
    Color sponsorAlipay;
    Color sponsorAlipaySoftBg;

    // Ink hierarchy & keyboard focus ring
    Color inkPrimary;
    Color inkSecondary;
    Color inkTertiary;
    Color inkOnAccent;
    Color divider;
    Color focusRing;
};

[[nodiscard]] ThemeTokens makeTheme(ThemeMode mode, bool highContrast = false) noexcept;
[[nodiscard]] ThemeTokens makeThemeWithAccent(ThemeMode mode, uint32_t seedRgb, bool highContrast = false) noexcept;

// WCAG 2.2 relative luminance & contrast ratio helpers
[[nodiscard]] float relativeLuminance(const Color& c) noexcept;
[[nodiscard]] Color compositeOver(const Color& fg, const Color& bg) noexcept;
[[nodiscard]] float contrastRatio(const Color& fg, const Color& bg) noexcept;
[[nodiscard]] float contrastRatioOnSurface(const Color& fg, const Color& bg, const Color& surface) noexcept;

} // namespace dotisle::cc
