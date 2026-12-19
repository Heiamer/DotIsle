#include "center/theme.h"
#include <algorithm>
#include <cmath>

namespace dotisle::center {

namespace {

float linearizeChannel(float c) noexcept {
    const float clamped = std::clamp(c, 0.f, 1.f);
    if (clamped <= 0.03928f) return clamped / 12.92f;
    return std::pow((clamped + 0.055f) / 1.055f, 2.4f);
}

} // namespace

float Color::relativeLuminance() const noexcept {
    return 0.2126f * linearizeChannel(r)
         + 0.7152f * linearizeChannel(g)
         + 0.0722f * linearizeChannel(b);
}

float Color::contrastRatio(const Color& a, const Color& b) noexcept {
    const float la = a.relativeLuminance();
    const float lb = b.relativeLuminance();
    const float lighter = std::max(la, lb);
    const float darker = std::min(la, lb);
    return (lighter + 0.05f) / (darker + 0.05f);
}

Theme makeColorOS17Theme(bool dark, bool reducedMotion) {
    Theme theme;
    theme.isDark = dark;
    theme.motion.reducedMotion = reducedMotion;

    if (!dark) {
        // ColorOS 17 Light: Airy porcelain canvas, translucent white sidebar, crisp cobalt accent.
        theme.colors = ColorTokens{
            .windowBackdrop = Color::hex(0xF5F7FA),
            .windowBackdropTop = Color::hex(0xEEF3FA),
            .sidebarSurface = Color::hex(0xFFFFFF, 0.78f),
            .sidebarBorder = Color::hex(0x0F172A, 0.07f),
            .cardSurface = Color::hex(0xFFFFFF, 0.96f),
            .cardHoverSurface = Color::hex(0xF8FAFD, 0.98f),
            .cardBorder = Color::hex(0x0F172A, 0.065f),
            .cardShadow = Color::hex(0x0F172A, 0.055f),
            .subtleSurface = Color::hex(0xEDF1F7),
            .subtleHoverSurface = Color::hex(0xE3EAF3),
            .divider = Color::hex(0x0F172A, 0.06f),

            .textPrimary = Color::hex(0x14181F),
            .textSecondary = Color::hex(0x525C6A),
            .textTertiary = Color::hex(0x7C8798),
            .textOnAccent = Color::hex(0xFFFFFF),

            .accent = Color::hex(0x0A6CFF),
            .accentHover = Color::hex(0x005CE6),
            .accentPressed = Color::hex(0x004EC4),
            .accentSoft = Color::hex(0x0A6CFF, 0.11f),
            .accentSoftBorder = Color::hex(0x0A6CFF, 0.22f),
            .focusRing = Color::hex(0x0A6CFF, 0.65f),

            .switchTrackOff = Color::hex(0xCBD5E1),
            .switchTrackOffHover = Color::hex(0xB8C5D6),
            .switchThumb = Color::hex(0xFFFFFF),
            .segmentedThumb = Color::hex(0xFFFFFF),
            .sliderFill = Color::hex(0x0A6CFF),
            .sliderKnobBorder = Color::hex(0x0A6CFF, 0.35f),
            .scrollbarThumb = Color::hex(0x0F172A, 0.18f),

            .success = Color::hex(0x15803D),
            .successSoft = Color::hex(0x16A34A, 0.12f),
            .warning = Color::hex(0xB45309),
            .warningSoft = Color::hex(0xD97706, 0.13f),
            .danger = Color::hex(0xBE123C),
            .dangerSoft = Color::hex(0xE11D48, 0.12f),
        };
    } else {
        // ColorOS 17 Dark: Deep obsidian slate, frosted graphite sidebar, luminous sky-blue accent.
        theme.colors = ColorTokens{
            .windowBackdrop = Color::hex(0x0E1117),
            .windowBackdropTop = Color::hex(0x131926),
            .sidebarSurface = Color::hex(0x151A22, 0.86f),
            .sidebarBorder = Color::hex(0xFFFFFF, 0.08f),
            .cardSurface = Color::hex(0x181E27, 0.94f),
            .cardHoverSurface = Color::hex(0x1E2633, 0.96f),
            .cardBorder = Color::hex(0xFFFFFF, 0.085f),
            .cardShadow = Color::hex(0x000000, 0.38f),
            .subtleSurface = Color::hex(0x232B38),
            .subtleHoverSurface = Color::hex(0x2B3545),
            .divider = Color::hex(0xFFFFFF, 0.07f),

            .textPrimary = Color::hex(0xF3F6FA),
            .textSecondary = Color::hex(0xA3AEBE),
            .textTertiary = Color::hex(0x758296),
            .textOnAccent = Color::hex(0x08111F),

            .accent = Color::hex(0x5B9EFF),
            .accentHover = Color::hex(0x73ADFF),
            .accentPressed = Color::hex(0x3D89FA),
            .accentSoft = Color::hex(0x5B9EFF, 0.16f),
            .accentSoftBorder = Color::hex(0x5B9EFF, 0.30f),
            .focusRing = Color::hex(0x73ADFF, 0.78f),

            .switchTrackOff = Color::hex(0x364152),
            .switchTrackOffHover = Color::hex(0x435065),
            .switchThumb = Color::hex(0xF8FAFC),
            .segmentedThumb = Color::hex(0x2E3849),
            .sliderFill = Color::hex(0x5B9EFF),
            .sliderKnobBorder = Color::hex(0x73ADFF, 0.45f),
            .scrollbarThumb = Color::hex(0xFFFFFF, 0.22f),

            .success = Color::hex(0x34D399),
            .successSoft = Color::hex(0x10B981, 0.18f),
            .warning = Color::hex(0xFBBF24),
            .warningSoft = Color::hex(0xF59E0B, 0.18f),
            .danger = Color::hex(0xFB7185),
            .dangerSoft = Color::hex(0xF43F5E, 0.18f),
        };
    }

    return theme;
}

ThemeMode parseThemeMode(std::string_view value) noexcept {
    if (value == "Dark" || value == "dark") return ThemeMode::Dark;
    if (value == "Light" || value == "light") return ThemeMode::Light;
    return ThemeMode::System;
}

std::string_view themeModeToString(ThemeMode mode) noexcept {
    switch (mode) {
    case ThemeMode::Light: return "Light";
    case ThemeMode::Dark: return "Dark";
    case ThemeMode::System:
    default: return "System";
    }
}

} // namespace dotisle::center
