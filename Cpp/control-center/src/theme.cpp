#include "cc/theme.h"
#include "cc/appearance_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dotisle::cc {

std::string Color::toCssHex() const {
    auto byte = [](float v) -> unsigned {
        return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", byte(r), byte(g), byte(b));
    return std::string(buf);
}

std::string Color::toCssRgba() const {
    auto byte = [](float v) -> unsigned {
        return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    if (a >= 0.999f) return toCssHex();
    char buf[48];
    std::snprintf(buf, sizeof(buf), "rgba(%u,%u,%u,%.3f)", byte(r), byte(g), byte(b), std::clamp(a, 0.0f, 1.0f));
    return std::string(buf);
}

ThemeTokens makeTheme(ThemeMode mode, bool highContrast) noexcept {
    ThemeTokens t{};
    t.mode = mode;
    t.highContrast = highContrast;

    // Concentric radii hierarchy: R_outer = R_inner + inset
    t.radii.heroCard = 26.0f;
    t.radii.bentoCard = 22.0f;
    t.radii.cardPadding = 16.0f;
    t.radii.innerTile = 16.0f;
    t.radii.sliderTrack = 14.0f;
    t.radii.navPill = 14.0f;
    t.radii.buttonPill = 14.0f;
    t.radii.iconBadge = 11.0f;
    t.radii.segmentedOuter = 14.0f;
    t.radii.segmentedThumb = dotisle::geometry::concentricInnerRadius(t.radii.segmentedOuter, 4.0f);
    t.radii.miniPill = 10.0f;

    if (highContrast) {
        if (mode == ThemeMode::Light) {
            t.canvasBg = Color::fromHex(0xFFFFFF);
            t.ambientGlowTopLeft = Color::fromHex(0xFFFFFF, 0.0f);
            t.ambientGlowBottomRight = Color::fromHex(0xFFFFFF, 0.0f);

            t.navRailBg = Color::fromHex(0xFFFFFF);
            t.navRailBorder = Color::fromHex(0x000000);
            t.navPillActiveBg = Color::fromHex(0xE0EBFF);
            t.navPillHoverBg = Color::fromHex(0xEFEFEF);
            t.navPillActiveText = Color::fromHex(0x002B80);

            t.cardBg = Color::fromHex(0xFFFFFF);
            t.cardElevatedBg = Color::fromHex(0xF5F5F5);
            t.cardBorder = Color::fromHex(0x000000);
            t.borderStrong = Color::fromHex(0x000000);
            t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.0f);
            t.cardShadowNear = Color::fromHex(0x000000, 0.0f);
            t.cardShadowFar = Color::fromHex(0x000000, 0.0f);

            t.heroStageTop = Color::fromHex(0xFFFFFF);
            t.heroStageBottom = Color::fromHex(0xF5F5F5);
            t.heroStageGlow = Color::fromHex(0x0033AA, 0.0f);
            t.heroStageBorder = Color::fromHex(0x000000);

            t.tileOffBg = Color::fromHex(0xF5F5F5);
            t.tileOffHoverBg = Color::fromHex(0xE6E6E6);
            t.tileOffBorder = Color::fromHex(0x000000);
            t.tileIconBadgeOffBg = Color::fromHex(0xFFFFFF);
            t.sliderTrackBg = Color::fromHex(0x666666);
            t.switchTrackOff = Color::fromHex(0x525252);
            t.switchThumb = Color::fromHex(0xFFFFFF);
            t.segmentedBg = Color::fromHex(0xE8E8E8);
            t.segmentedThumbBg = Color::fromHex(0xFFFFFF);

            t.accentGradient = {Color::fromHex(0x0033AA), Color::fromHex(0x002288)};
            t.accentSolid = Color::fromHex(0x0033AA);
            t.accentSoftBg = Color::fromHex(0xE6EEFF);
            t.accentBorder = Color::fromHex(0x002288);
            t.success = Color::fromHex(0x004D2B);
            t.successSoftBg = Color::fromHex(0xE2F7EC);
            t.warning = Color::fromHex(0x6B3200);
            t.warningSoftBg = Color::fromHex(0xFFF3DB);
            t.danger = Color::fromHex(0x7F0000);
            t.dangerSoftBg = Color::fromHex(0xFFF0F0);
            t.indigo = Color::fromHex(0x2B0F8F);
            t.indigoSoftBg = Color::fromHex(0xEDE9FE);

            t.inkPrimary = Color::fromHex(0x000000);
            t.inkSecondary = Color::fromHex(0x1F2937);
            t.inkTertiary = Color::fromHex(0x27272A);
            t.inkOnAccent = Color::fromHex(0xFFFFFF);
            t.divider = Color::fromHex(0x000000);
            t.focusRing = Color::fromHex(0x002B80);
        } else {
            t.canvasBg = Color::fromHex(0x000000);
            t.ambientGlowTopLeft = Color::fromHex(0x000000, 0.0f);
            t.ambientGlowBottomRight = Color::fromHex(0x000000, 0.0f);

            t.navRailBg = Color::fromHex(0x000000);
            t.navRailBorder = Color::fromHex(0xFFFFFF);
            t.navPillActiveBg = Color::fromHex(0x002B3D);
            t.navPillHoverBg = Color::fromHex(0x1A1A1A);
            t.navPillActiveText = Color::fromHex(0x66ECFF);

            t.cardBg = Color::fromHex(0x000000);
            t.cardElevatedBg = Color::fromHex(0x121212);
            t.cardBorder = Color::fromHex(0xFFFFFF);
            t.borderStrong = Color::fromHex(0xFFFFFF);
            t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.0f);
            t.cardShadowNear = Color::fromHex(0x000000, 0.0f);
            t.cardShadowFar = Color::fromHex(0x000000, 0.0f);

            t.heroStageTop = Color::fromHex(0x000000);
            t.heroStageBottom = Color::fromHex(0x0A0A0A);
            t.heroStageGlow = Color::fromHex(0x38E8FF, 0.0f);
            t.heroStageBorder = Color::fromHex(0xFFFFFF);

            t.tileOffBg = Color::fromHex(0x0D0D0D);
            t.tileOffHoverBg = Color::fromHex(0x1F1F1F);
            t.tileOffBorder = Color::fromHex(0xFFFFFF);
            t.tileIconBadgeOffBg = Color::fromHex(0x1F1F1F);
            t.sliderTrackBg = Color::fromHex(0x666666);
            t.switchTrackOff = Color::fromHex(0x737373);
            t.switchThumb = Color::fromHex(0xFFFFFF);
            t.segmentedBg = Color::fromHex(0x141414);
            t.segmentedThumbBg = Color::fromHex(0x002B3D);

            t.accentGradient = {Color::fromHex(0x38E8FF), Color::fromHex(0x7CF2FF)};
            t.accentSolid = Color::fromHex(0x38E8FF);
            t.accentSoftBg = Color::fromHex(0x002838);
            t.accentBorder = Color::fromHex(0x38E8FF);
            t.success = Color::fromHex(0x4ADE80);
            t.successSoftBg = Color::fromHex(0x052E16);
            t.warning = Color::fromHex(0xFDE047);
            t.warningSoftBg = Color::fromHex(0x2E2200);
            t.danger = Color::fromHex(0xFF9E9E);
            t.dangerSoftBg = Color::fromHex(0x290000);
            t.indigo = Color::fromHex(0xC4B5FD);
            t.indigoSoftBg = Color::fromHex(0x1E1B4B);

            t.inkPrimary = Color::fromHex(0xFFFFFF);
            t.inkSecondary = Color::fromHex(0xE5E7EB);
            t.inkTertiary = Color::fromHex(0xD4D4D8);
            t.inkOnAccent = Color::fromHex(0x000000);
            t.divider = Color::fromHex(0xFFFFFF);
            t.focusRing = Color::fromHex(0xFFE600);
        }
        return t;
    }

    if (mode == ThemeMode::Light) {
        t.canvasBg = Color::fromHex(0xF3F5F9);
        t.ambientGlowTopLeft = Color::fromHex(0xCCE2FF, 0.62f);
        t.ambientGlowBottomRight = Color::fromHex(0xE1ECFF, 0.45f);

        t.navRailBg = Color::fromHex(0xF9FBFE, 0.94f);
        t.navRailBorder = Color::fromHex(0x768294);
        t.navPillActiveBg = Color::fromHex(0x135BD1, 0.11f);
        t.navPillHoverBg = Color::fromHex(0x0F172A, 0.06f);
        t.navPillActiveText = Color::fromHex(0x0F4BB5);

        t.cardBg = Color::fromHex(0xFFFFFF);
        t.cardElevatedBg = Color::fromHex(0xF6F8FC);
        t.cardBorder = Color::fromHex(0x7A8494);
        t.borderStrong = Color::fromHex(0x525D70);
        t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.96f);
        t.cardShadowNear = Color::fromHex(0x0F172A, 0.04f);
        t.cardShadowFar = Color::fromHex(0x1E3A5F, 0.065f);

        t.heroStageTop = Color::fromHex(0xEEF4FF);
        t.heroStageBottom = Color::fromHex(0xF7F9FD);
        t.heroStageGlow = Color::fromHex(0x5B9BFF, 0.22f);
        t.heroStageBorder = Color::fromHex(0x6D82A8);

        t.tileOffBg = Color::fromHex(0xF4F6FA);
        t.tileOffHoverBg = Color::fromHex(0xE8EEF8);
        t.tileOffBorder = Color::fromHex(0x6E7A8D);
        t.tileIconBadgeOffBg = Color::fromHex(0xFFFFFF);
        t.sliderTrackBg = Color::fromHex(0x7C899D);
        t.switchTrackOff = Color::fromHex(0x748196);
        t.switchThumb = Color::fromHex(0xFFFFFF);
        t.segmentedBg = Color::fromHex(0xE7ECF5);
        t.segmentedThumbBg = Color::fromHex(0xFFFFFF);

        t.accentGradient = {Color::fromHex(0x135BD1), Color::fromHex(0x1A62D8)};
        t.accentSolid = Color::fromHex(0x135BD1);
        t.accentSoftBg = Color::fromHex(0x135BD1, 0.10f);
        t.accentBorder = Color::fromHex(0x135BD1, 0.85f);
        t.success = Color::fromHex(0x046C4E);
        t.successSoftBg = Color::fromHex(0x10B981, 0.12f);
        t.warning = Color::fromHex(0x9A4A00);
        t.warningSoftBg = Color::fromHex(0xF59E0B, 0.13f);
        t.danger = Color::fromHex(0xB91C1C);
        t.dangerSoftBg = Color::fromHex(0xEF4444, 0.12f);
        t.indigo = Color::fromHex(0x4338CA);
        t.indigoSoftBg = Color::fromHex(0x6366F1, 0.12f);

        t.inkPrimary = Color::fromHex(0x111827);
        t.inkSecondary = Color::fromHex(0x434D5E);
        t.inkTertiary = Color::fromHex(0x596375);
        t.inkOnAccent = Color::fromHex(0xFFFFFF);
        t.divider = Color::fromHex(0x7A8494);
        t.focusRing = Color::fromHex(0x0F4BB5);
    } else {
        t.canvasBg = Color::fromHex(0x0E1117);
        t.ambientGlowTopLeft = Color::fromHex(0x1B3B73, 0.48f);
        t.ambientGlowBottomRight = Color::fromHex(0x152544, 0.36f);

        t.navRailBg = Color::fromHex(0x131720, 0.94f);
        t.navRailBorder = Color::fromHex(0x6B7890);
        t.navPillActiveBg = Color::fromHex(0x60A5FA, 0.18f);
        t.navPillHoverBg = Color::fromHex(0xFFFFFF, 0.07f);
        t.navPillActiveText = Color::fromHex(0x93C5FD);

        t.cardBg = Color::fromHex(0x181C25);
        t.cardElevatedBg = Color::fromHex(0x202634);
        t.cardBorder = Color::fromHex(0x6C7A93);
        t.borderStrong = Color::fromHex(0x94A3B8);
        t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.12f);
        t.cardShadowNear = Color::fromHex(0x000000, 0.30f);
        t.cardShadowFar = Color::fromHex(0x000000, 0.45f);

        t.heroStageTop = Color::fromHex(0x131926);
        t.heroStageBottom = Color::fromHex(0x192030);
        t.heroStageGlow = Color::fromHex(0x2D7BFF, 0.24f);
        t.heroStageBorder = Color::fromHex(0x6C7A93);

        t.tileOffBg = Color::fromHex(0x202634);
        t.tileOffHoverBg = Color::fromHex(0x272F40);
        t.tileOffBorder = Color::fromHex(0x74829C);
        t.tileIconBadgeOffBg = Color::fromHex(0x2A3244);
        t.sliderTrackBg = Color::fromHex(0x62718A);
        t.switchTrackOff = Color::fromHex(0x64748B);
        t.switchThumb = Color::fromHex(0xF8FAFC);
        t.segmentedBg = Color::fromHex(0x131722);
        t.segmentedThumbBg = Color::fromHex(0x283145);

        t.accentGradient = {Color::fromHex(0x60A5FA), Color::fromHex(0x7CC0FF)};
        t.accentSolid = Color::fromHex(0x60A5FA);
        t.accentSoftBg = Color::fromHex(0x60A5FA, 0.16f);
        t.accentBorder = Color::fromHex(0x60A5FA, 0.85f);
        t.success = Color::fromHex(0x4ADE80);
        t.successSoftBg = Color::fromHex(0x10B981, 0.18f);
        t.warning = Color::fromHex(0xFCD34D);
        t.warningSoftBg = Color::fromHex(0xF59E0B, 0.18f);
        t.danger = Color::fromHex(0xFCA5A5);
        t.dangerSoftBg = Color::fromHex(0xEF4444, 0.20f);
        t.indigo = Color::fromHex(0xA5B4FC);
        t.indigoSoftBg = Color::fromHex(0x6366F1, 0.20f);

        t.inkPrimary = Color::fromHex(0xF3F6FC);
        t.inkSecondary = Color::fromHex(0xB4C0D4);
        t.inkTertiary = Color::fromHex(0x8F9DB5);
        t.inkOnAccent = Color::fromHex(0x0B1120);
        t.divider = Color::fromHex(0x6C7A93);
        t.focusRing = Color::fromHex(0x93C5FD);
    }

    return t;
}

ThemeTokens makeThemeWithAccent(ThemeMode mode, uint32_t seedRgb, bool highContrast) noexcept {
    ThemeTokens t = makeTheme(mode, highContrast);
    if (highContrast) {
        return t;
    }
    const MonetPalette pal = deriveMonetPalette(seedRgb, mode, highContrast);
    t.accentSolid = pal.primary;
    t.accentGradient = {pal.primary, pal.primaryEnd};
    t.accentSoftBg = pal.primarySoft;
    t.accentBorder = pal.primary.withAlpha(0.85f);
    t.navPillActiveBg = pal.primary.withAlpha(mode == ThemeMode::Light ? 0.11f : 0.18f);
    t.navPillActiveText = (mode == ThemeMode::Light) ? pal.primary : pal.primaryEnd;
    t.heroStageGlow = pal.surfaceTint.withAlpha(mode == ThemeMode::Light ? 0.28f : 0.26f);
    t.heroStageBorder = t.cardBorder;
    t.ambientGlowTopLeft = pal.surfaceTint.withAlpha(mode == ThemeMode::Light ? 0.45f : 0.36f);
    const Color white = Color::fromHex(0xFFFFFF);
    const Color darkInk = Color::fromHex(0x0B1120);
    const float whiteMin = std::min(contrastRatio(white, pal.primary), contrastRatio(white, pal.primaryEnd));
    const float darkMin = std::min(contrastRatio(darkInk, pal.primary), contrastRatio(darkInk, pal.primaryEnd));
    t.inkOnAccent = (whiteMin >= darkMin) ? white : darkInk;
    return t;
}

float relativeLuminance(const Color& c) noexcept {
    auto linearize = [](float v) -> float {
        v = std::clamp(v, 0.0f, 1.0f);
        return (v <= 0.04045f) ? (v / 12.92f) : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * linearize(c.r) + 0.7152f * linearize(c.g) + 0.0722f * linearize(c.b);
}

Color compositeOver(const Color& fg, const Color& bg) noexcept {
    const float a = std::clamp(fg.a, 0.0f, 1.0f);
    const float invA = 1.0f - a;
    return Color{
        fg.r * a + bg.r * invA,
        fg.g * a + bg.g * invA,
        fg.b * a + bg.b * invA,
        1.0f,
    };
}

float contrastRatio(const Color& fg, const Color& bg) noexcept {
    const Color opaqueFg = (fg.a < 0.999f) ? compositeOver(fg, bg) : fg;
    const float l1 = relativeLuminance(opaqueFg);
    const float l2 = relativeLuminance(bg);
    const float lighter = std::max(l1, l2);
    const float darker = std::min(l1, l2);
    return (lighter + 0.05f) / (darker + 0.05f);
}

float contrastRatioOnSurface(const Color& fg, const Color& bg, const Color& surface) noexcept {
    const Color resolvedBg = (bg.a < 0.999f) ? compositeOver(bg, surface) : bg;
    return contrastRatio(fg, resolvedBg);
}

} // namespace dotisle::cc
