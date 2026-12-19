#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace dotisle::center {

struct Color {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
    float a = 1.f;

    static constexpr Color rgba(uint8_t red, uint8_t green, uint8_t blue, float alpha = 1.f) noexcept {
        return Color{
            static_cast<float>(red) / 255.f,
            static_cast<float>(green) / 255.f,
            static_cast<float>(blue) / 255.f,
            alpha,
        };
    }

    static constexpr Color hex(uint32_t rgb, float alpha = 1.f) noexcept {
        return rgba(
            static_cast<uint8_t>((rgb >> 16) & 0xFFu),
            static_cast<uint8_t>((rgb >> 8) & 0xFFu),
            static_cast<uint8_t>(rgb & 0xFFu),
            alpha);
    }

    [[nodiscard]] constexpr Color withAlpha(float alpha) const noexcept {
        return Color{r, g, b, alpha};
    }

    [[nodiscard]] static constexpr Color lerp(const Color& from, const Color& to, float t) noexcept {
        const float u = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
        return Color{
            from.r + (to.r - from.r) * u,
            from.g + (to.g - from.g) * u,
            from.b + (to.b - from.b) * u,
            from.a + (to.a - from.a) * u,
        };
    }

    [[nodiscard]] float relativeLuminance() const noexcept;
    [[nodiscard]] static float contrastRatio(const Color& a, const Color& b) noexcept;
};

enum class ThemeMode : uint8_t {
    Light = 0,
    Dark = 1,
    System = 2,
};

struct ColorTokens {
    // Layered surfaces (ColorOS 17 airy frosted hierarchy)
    Color windowBackdrop;
    Color windowBackdropTop;
    Color sidebarSurface;
    Color sidebarBorder;
    Color cardSurface;
    Color cardHoverSurface;
    Color cardBorder;
    Color cardShadow;
    Color subtleSurface;       // Segmented track, slider track, secondary pill
    Color subtleHoverSurface;
    Color divider;

    // Typography ink
    Color textPrimary;
    Color textSecondary;
    Color textTertiary;
    Color textOnAccent;

    // ColorOS 17 vibrant accent
    Color accent;
    Color accentHover;
    Color accentPressed;
    Color accentSoft;          // Active nav pill / chip tint
    Color accentSoftBorder;
    Color focusRing;

    // Switch / interactive control tokens
    Color switchTrackOff;
    Color switchTrackOffHover;
    Color switchThumb;
    Color segmentedThumb;
    Color sliderFill;
    Color sliderKnobBorder;
    Color scrollbarThumb;

    // Semantic status accents
    Color success;
    Color successSoft;
    Color warning;
    Color warningSoft;
    Color danger;
    Color dangerSoft;
};

struct RadiusTokens {
    float heroCard = 24.f;
    float card = 20.f;
    float navPill = 14.f;
    float buttonPill = 999.f;
    float segmentedTrack = 12.f;
    float segmentedThumb = 10.f;
    float chip = 999.f;
    float switchTrack = 14.f;
    float sliderTrack = 4.f;
    float focusInset = 2.f;
};

struct SpacingTokens {
    float xs = 4.f;
    float sm = 8.f;
    float md = 12.f;
    float lg = 16.f;
    float xl = 20.f;
    float xxl = 28.f;
    float sidebarWidth = 228.f;
    float contentMaxWidth = 860.f;
    float contentPaddingX = 28.f;
    float contentPaddingY = 24.f;
    float cardPadding = 20.f;
    float sectionGap = 20.f;
    float rowMinHeight = 56.f;
};

struct TypographyTokens {
    std::string primaryFont = "Segoe UI Variable Text";
    std::string displayFont = "Segoe UI Variable Display";
    std::string cjkFallbackFont = "Microsoft YaHei UI";
    float pageTitle = 26.f;
    float sectionTitle = 13.5f;
    float cardTitle = 16.f;
    float body = 14.f;
    float bodyStrong = 14.f;
    float caption = 12.f;
    float badge = 11.5f;
};

struct MotionTokens {
    float hoverSpeed = 16.f;
    float pressSpeed = 24.f;
    float switchSpeed = 18.f;
    float scrollSmoothing = 14.f;
    bool reducedMotion = false;
};

struct Theme {
    bool isDark = false;
    ColorTokens colors;
    RadiusTokens radii;
    SpacingTokens spacing;
    TypographyTokens typography;
    MotionTokens motion;
};

[[nodiscard]] Theme makeColorOS17Theme(bool dark, bool reducedMotion = false);
[[nodiscard]] ThemeMode parseThemeMode(std::string_view value) noexcept;
[[nodiscard]] std::string_view themeModeToString(ThemeMode mode) noexcept;

} // namespace dotisle::center
