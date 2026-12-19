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

    // M3E Expressive concentric radii hierarchy: R_outer = R_inner + inset
    t.radii.heroCard = 28.0f;
    t.radii.bentoCard = 24.0f;
    t.radii.brandCard = 20.0f;
    t.radii.cardPadding = 16.0f;
    t.radii.innerTile = 16.0f;
    t.radii.segmentedInnerCorner = 6.0f;
    t.radii.segmentedGap = 3.0f;
    t.radii.inputField = 16.0f;
    t.radii.sliderTrack = 8.0f;
    t.radii.fullPill = 9999.0f;
    t.radii.navPill = 9999.0f;
    t.radii.buttonPill = 9999.0f;
    t.radii.iconBadge = 12.0f;
    t.radii.segmentedOuter = 18.0f;
    t.radii.segmentedThumb = dotisle::geometry::concentricInnerRadius(t.radii.segmentedOuter, 4.0f);
    t.radii.miniPill = 9999.0f;

    if (highContrast) {
        if (mode == ThemeMode::Light) {
            t.surface = Color::fromHex(0xFFFFFF);
            t.surfaceContainerLowest = Color::fromHex(0xFFFFFF);
            t.surfaceContainerLow = Color::fromHex(0xF5F5F5);
            t.surfaceContainer = Color::fromHex(0xEDEDED);
            t.surfaceContainerHigh = Color::fromHex(0xE6E6E6);
            t.surfaceContainerHighest = Color::fromHex(0xDCDCDC);
            t.primary = Color::fromHex(0x002B80);
            t.primaryContainer = Color::fromHex(0x0033AA);
            t.onPrimaryContainer = Color::fromHex(0xFFFFFF);
            t.primaryFixed = Color::fromHex(0xE0EBFF);
            t.onPrimaryFixed = Color::fromHex(0x001A4D);
            t.secondaryContainer = Color::fromHex(0xE0EBFF);
            t.onSecondaryContainer = Color::fromHex(0x001A4D);
            t.onSurface = Color::fromHex(0x000000);
            t.onSurfaceVariant = Color::fromHex(0x1F2937);
            t.outline = Color::fromHex(0x000000);
            t.outlineVariant = Color::fromHex(0x000000);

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
            t.onDanger = Color::fromHex(0xFFFFFF);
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
            t.surface = Color::fromHex(0x000000);
            t.surfaceContainerLowest = Color::fromHex(0x000000);
            t.surfaceContainerLow = Color::fromHex(0x0D0D0D);
            t.surfaceContainer = Color::fromHex(0x141414);
            t.surfaceContainerHigh = Color::fromHex(0x1F1F1F);
            t.surfaceContainerHighest = Color::fromHex(0x2B2B2B);
            t.primary = Color::fromHex(0x38E8FF);
            t.primaryContainer = Color::fromHex(0x38E8FF);
            t.onPrimaryContainer = Color::fromHex(0x000000);
            t.primaryFixed = Color::fromHex(0x002B3D);
            t.onPrimaryFixed = Color::fromHex(0x66ECFF);
            t.secondaryContainer = Color::fromHex(0x002B3D);
            t.onSecondaryContainer = Color::fromHex(0x66ECFF);
            t.onSurface = Color::fromHex(0xFFFFFF);
            t.onSurfaceVariant = Color::fromHex(0xE5E7EB);
            t.outline = Color::fromHex(0xFFFFFF);
            t.outlineVariant = Color::fromHex(0xFFFFFF);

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
            t.onDanger = Color::fromHex(0x000000);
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
        // Google Material 3 Expressive (M3E) Light Tonal Surface Scale
        t.surface = Color::fromHex(0xF9F9FF);
        t.surfaceContainerLowest = Color::fromHex(0xFFFFFF);
        t.surfaceContainerLow = Color::fromHex(0xF1F3FC);
        t.surfaceContainer = Color::fromHex(0xE9ECF8);
        t.surfaceContainerHigh = Color::fromHex(0xE3E7F5);
        t.surfaceContainerHighest = Color::fromHex(0xDCE0F0);
        t.primary = Color::fromHex(0x003FDD);
        t.primaryContainer = Color::fromHex(0x2B59FF);
        t.onPrimaryContainer = Color::fromHex(0xFFFFFF);
        t.primaryFixed = Color::fromHex(0xDCE2FF);
        t.onPrimaryFixed = Color::fromHex(0x001945);
        t.secondaryContainer = Color::fromHex(0xDBE1FE);
        t.onSecondaryContainer = Color::fromHex(0x1E2E52);
        t.onSurface = Color::fromHex(0x191C20);
        t.onSurfaceVariant = Color::fromHex(0x434656);
        t.outline = Color::fromHex(0x747688);
        t.outlineVariant = Color::fromHex(0xC4C5D9);

        t.canvasBg = t.surface;
        t.ambientGlowTopLeft = Color::fromHex(0xDCE2FF, 0.34f);
        t.ambientGlowBottomRight = Color::fromHex(0xE3E7F5, 0.28f);

        t.navRailBg = t.surfaceContainerLow;
        t.navRailBorder = t.outline;
        t.navPillActiveBg = t.primaryFixed;
        t.navPillHoverBg = t.surfaceContainerHigh;
        t.navPillActiveText = Color::fromHex(0x0035BE);

        // Tonal container hierarchy: #F1F3FC grouping bento cards holding #FFFFFF interactive tiles
        t.cardBg = t.surfaceContainerLow;
        t.cardElevatedBg = t.surfaceContainerLowest;
        t.cardBorder = t.outline;
        t.borderStrong = Color::fromHex(0x4E5163);
        t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.0f);
        t.cardShadowNear = Color::fromHex(0x001945, 0.02f);
        t.cardShadowFar = Color::fromHex(0x001945, 0.04f);

        t.heroStageTop = Color::fromHex(0xEEF1FD);
        t.heroStageBottom = Color::fromHex(0xF9F9FF);
        t.heroStageGlow = Color::fromHex(0x2B59FF, 0.14f);
        t.heroStageBorder = t.outlineVariant;

        t.tileOffBg = t.surfaceContainerLowest;
        t.tileOffHoverBg = t.surfaceContainerHigh;
        t.tileOffBorder = t.outline;
        t.tileIconBadgeOffBg = t.surfaceContainerLow;
        t.sliderTrackBg = t.outline;
        t.switchTrackOff = t.outline;
        t.switchThumb = Color::fromHex(0xFFFFFF);
        t.segmentedBg = t.surfaceContainerHigh;
        t.segmentedThumbBg = t.surfaceContainerLowest;

        t.accentGradient = {t.primary, t.primaryContainer};
        t.accentSolid = t.primary;
        t.accentSoftBg = t.primaryFixed;
        t.accentBorder = t.primaryContainer;
        t.success = Color::fromHex(0x006045);
        t.successSoftBg = Color::fromHex(0xD7F8E3);
        t.warning = Color::fromHex(0x8A4300);
        t.warningSoftBg = Color::fromHex(0xFFEDD5);
        t.danger = Color::fromHex(0xBA1A1A);
        t.onDanger = Color::fromHex(0xFFFFFF);
        t.dangerSoftBg = Color::fromHex(0xFFDAD6);
        t.indigo = Color::fromHex(0x3B2FD1);
        t.indigoSoftBg = Color::fromHex(0xE4E2FF);

        t.inkPrimary = t.onSurface;
        t.inkSecondary = t.onSurfaceVariant;
        t.inkTertiary = Color::fromHex(0x55586B);
        t.inkOnAccent = Color::fromHex(0xFFFFFF);
        t.divider = t.outlineVariant;
        t.focusRing = t.primaryContainer;
    } else {
        // Google Material 3 Expressive (M3E) Dark Tonal Surface Scale
        t.surface = Color::fromHex(0x111318);
        t.surfaceContainerLowest = Color::fromHex(0x0C0E13);
        t.surfaceContainerLow = Color::fromHex(0x191C22);
        t.surfaceContainer = Color::fromHex(0x1E2129);
        t.surfaceContainerHigh = Color::fromHex(0x272B35);
        t.surfaceContainerHighest = Color::fromHex(0x313643);
        t.primary = Color::fromHex(0xB9C3FF);
        t.primaryContainer = Color::fromHex(0x2B59FF);
        t.onPrimaryContainer = Color::fromHex(0xFFFFFF);
        t.primaryFixed = Color::fromHex(0x243366);
        t.onPrimaryFixed = Color::fromHex(0xDCE2FF);
        t.secondaryContainer = Color::fromHex(0x293556);
        t.onSecondaryContainer = Color::fromHex(0xDBE1FE);
        t.onSurface = Color::fromHex(0xE5E7F0);
        t.onSurfaceVariant = Color::fromHex(0xBCC0D2);
        t.outline = Color::fromHex(0x8E92A4);
        t.outlineVariant = Color::fromHex(0x444756);

        t.canvasBg = t.surface;
        t.ambientGlowTopLeft = Color::fromHex(0x1E3168, 0.36f);
        t.ambientGlowBottomRight = Color::fromHex(0x162244, 0.28f);

        t.navRailBg = t.surfaceContainerLow;
        t.navRailBorder = t.outline;
        t.navPillActiveBg = t.primaryFixed;
        t.navPillHoverBg = t.surfaceContainerHigh;
        t.navPillActiveText = t.onPrimaryFixed;

        t.cardBg = t.surfaceContainerLow;
        t.cardElevatedBg = t.surfaceContainer;
        t.cardBorder = t.outline;
        t.borderStrong = Color::fromHex(0xA4A9BD);
        t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.06f);
        t.cardShadowNear = Color::fromHex(0x000000, 0.20f);
        t.cardShadowFar = Color::fromHex(0x000000, 0.32f);

        t.heroStageTop = Color::fromHex(0x141824);
        t.heroStageBottom = Color::fromHex(0x1A1F2E);
        t.heroStageGlow = Color::fromHex(0x2B59FF, 0.20f);
        t.heroStageBorder = t.outlineVariant;

        t.tileOffBg = t.surfaceContainer;
        t.tileOffHoverBg = t.surfaceContainerHigh;
        t.tileOffBorder = t.outline;
        t.tileIconBadgeOffBg = t.surfaceContainerHigh;
        t.sliderTrackBg = t.outline;
        t.switchTrackOff = Color::fromHex(0x747A8F);
        t.switchThumb = Color::fromHex(0xF8FAFC);
        t.segmentedBg = t.surfaceContainerLowest;
        t.segmentedThumbBg = t.surfaceContainerHigh;

        t.accentGradient = {Color::fromHex(0x8EA4FF), Color::fromHex(0xB9C3FF)};
        t.accentSolid = Color::fromHex(0x95AAFF);
        t.accentSoftBg = t.primaryFixed;
        t.accentBorder = t.primary;
        t.success = Color::fromHex(0x6EE7B7);
        t.successSoftBg = Color::fromHex(0x0E3A29);
        t.warning = Color::fromHex(0xFCD34D);
        t.warningSoftBg = Color::fromHex(0x3D2A06);
        t.danger = Color::fromHex(0xFFB4AB);
        t.onDanger = Color::fromHex(0x410002);
        t.dangerSoftBg = Color::fromHex(0x4D1714);
        t.indigo = Color::fromHex(0xC7D2FE);
        t.indigoSoftBg = Color::fromHex(0x282759);

        t.inkPrimary = t.onSurface;
        t.inkSecondary = t.onSurfaceVariant;
        t.inkTertiary = Color::fromHex(0x9EA4B8);
        t.inkOnAccent = Color::fromHex(0x001945);
        t.divider = t.outlineVariant;
        t.focusRing = t.primary;
    }

    return t;
}

ThemeTokens makeThemeWithAccent(ThemeMode mode, uint32_t seedRgb, bool highContrast) noexcept {
    ThemeTokens t = makeTheme(mode, highContrast);
    if (highContrast) {
        return t;
    }
    const MonetPalette pal = deriveMonetPalette(seedRgb, mode, highContrast);
    t.primary = pal.primary;
    t.primaryContainer = pal.primaryEnd;
    t.accentSolid = pal.primary;
    t.accentGradient = {pal.primary, pal.primaryEnd};
    t.accentSoftBg = pal.primarySoft;
    t.accentBorder = pal.primary.withAlpha(0.85f);
    t.primaryFixed =
        compositeOver(pal.primary.withAlpha(mode == ThemeMode::Light ? 0.16f : 0.24f), t.surfaceContainerLow);
    t.secondaryContainer = t.primaryFixed;
    t.navPillActiveBg = t.primaryFixed;
    t.navPillActiveText = (mode == ThemeMode::Light) ? pal.primary : Color::fromHex(0xF0F4FF);
    t.onPrimaryFixed = t.navPillActiveText;
    t.onSecondaryContainer = t.navPillActiveText;
    t.focusRing = (mode == ThemeMode::Light) ? pal.primary : pal.primaryEnd;
    t.heroStageGlow = pal.surfaceTint.withAlpha(mode == ThemeMode::Light ? 0.22f : 0.24f);
    t.ambientGlowTopLeft = pal.surfaceTint.withAlpha(mode == ThemeMode::Light ? 0.34f : 0.30f);
    const Color white = Color::fromHex(0xFFFFFF);
    const Color darkInk = Color::fromHex(0x001945);
    const float whiteMin = std::min(contrastRatio(white, pal.primary), contrastRatio(white, pal.primaryEnd));
    const float darkMin = std::min(contrastRatio(darkInk, pal.primary), contrastRatio(darkInk, pal.primaryEnd));
    t.inkOnAccent = (whiteMin >= darkMin) ? white : darkInk;
    t.onPrimaryContainer = t.inkOnAccent;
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
