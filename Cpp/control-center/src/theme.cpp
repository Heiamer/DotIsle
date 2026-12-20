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

    // ColorOS 17 (COUI) concentric superellipse radii hierarchy (20px grouping cards, 18px seekbar track)
    t.radii.heroCard = 24.0f;
    t.radii.bentoCard = 20.0f;
    t.radii.brandCard = 20.0f;
    t.radii.cardPadding = 16.0f;
    t.radii.innerTile = 16.0f;
    t.radii.segmentedInnerCorner = 6.0f;
    t.radii.segmentedGap = 3.0f;
    t.radii.dividerInset = 16.0f;
    t.radii.inputField = 16.0f;
    t.radii.searchPill = 9999.0f;
    t.radii.sliderTrack = 9.0f;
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
            t.pressOverlay = Color::fromHex(0x000000, 0.12f);

            t.heroStageTop = Color::fromHex(0xFFFFFF);
            t.heroStageBottom = Color::fromHex(0xF5F5F5);
            t.heroStageGlow = Color::fromHex(0x0033AA, 0.0f);
            t.heroStageBorder = Color::fromHex(0x000000);

            t.tileOffBg = Color::fromHex(0xF5F5F5);
            t.tileOffHoverBg = Color::fromHex(0xE6E6E6);
            t.tileOffBorder = Color::fromHex(0x000000);
            t.tileIconBadgeOffBg = Color::fromHex(0xFFFFFF);
            t.sliderTrackBg = Color::fromHex(0x666666);
            t.sliderFillBg = Color::fromHex(0x0033AA);
            t.switchTrackOn = Color::fromHex(0x0033AA);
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
            t.sponsorRose = Color::fromHex(0x7F0024);
            t.sponsorRoseSoftBg = Color::fromHex(0xFFF0F4);
            t.sponsorAlipay = Color::fromHex(0x002B80);
            t.sponsorAlipaySoftBg = Color::fromHex(0xE0EBFF);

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
            t.pressOverlay = Color::fromHex(0xFFFFFF, 0.16f);

            t.heroStageTop = Color::fromHex(0x000000);
            t.heroStageBottom = Color::fromHex(0x0A0A0A);
            t.heroStageGlow = Color::fromHex(0x38E8FF, 0.0f);
            t.heroStageBorder = Color::fromHex(0xFFFFFF);

            t.tileOffBg = Color::fromHex(0x0D0D0D);
            t.tileOffHoverBg = Color::fromHex(0x1F1F1F);
            t.tileOffBorder = Color::fromHex(0xFFFFFF);
            t.tileIconBadgeOffBg = Color::fromHex(0x1F1F1F);
            t.sliderTrackBg = Color::fromHex(0x666666);
            t.sliderFillBg = Color::fromHex(0x38E8FF);
            t.switchTrackOn = Color::fromHex(0x38E8FF);
            t.switchTrackOff = Color::fromHex(0x737373);
            t.switchThumb = Color::fromHex(0x000000);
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
            t.sponsorRose = Color::fromHex(0xFFB3C6);
            t.sponsorRoseSoftBg = Color::fromHex(0x2B0010);
            t.sponsorAlipay = Color::fromHex(0x7AD7FF);
            t.sponsorAlipaySoftBg = Color::fromHex(0x002238);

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
        // ColorOS 17 (COUI) Light Inverted Surface Hierarchy: #F0F1F3 cool gray canvas + #FFFFFF pure white cards
        t.surface = Color::fromHex(0xF0F1F3);
        t.surfaceContainerLowest = Color::fromHex(0xFFFFFF);
        t.surfaceContainerLow = Color::fromHex(0xF5F6F8);
        t.surfaceContainer = Color::fromHex(0xECEEF2);
        t.surfaceContainerHigh = Color::fromHex(0xE5E6EA);
        t.surfaceContainerHighest = Color::fromHex(0xD8DADC);
        t.primary = Color::fromHex(0x0066DB);
        t.primaryContainer = Color::fromHex(0x0070EB);
        t.onPrimaryContainer = Color::fromHex(0xFFFFFF);
        t.primaryFixed = Color::fromHex(0xEAF3FF);
        t.onPrimaryFixed = Color::fromHex(0x0052B4);
        t.secondaryContainer = Color::fromHex(0xEAF3FF);
        t.onSecondaryContainer = Color::fromHex(0x0052B4);
        t.onSurface = Color::fromHex(0x111317);
        t.onSurfaceVariant = Color::fromHex(0x4B5160);
        t.outline = Color::fromHex(0x707582);
        t.outlineVariant = Color::fromHex(0x000000, 20.0f / 255.0f); // #14000000

        t.canvasBg = t.surface;
        t.ambientGlowTopLeft = Color::fromHex(0xF0F1F3, 0.0f);
        t.ambientGlowBottomRight = Color::fromHex(0xF0F1F3, 0.0f);

        t.navRailBg = Color::fromHex(0xF0F1F3);
        t.navRailBorder = Color::fromHex(0x000000, 14.0f / 255.0f);
        t.navPillActiveBg = Color::fromHex(0xFFFFFF);
        t.navPillHoverBg = Color::fromHex(0xE6E8EC);
        t.navPillActiveText = t.primary;

        // Inverted Surface Hierarchy: pure white #FFFFFF cards on #F0F1F3 canvas, zero drop shadow, zero specular rim
        t.cardBg = Color::fromHex(0xFFFFFF);
        t.cardElevatedBg = Color::fromHex(0xF5F6F8);
        t.cardBorder = Color::fromHex(0x000000, 0.0f);
        t.borderStrong = Color::fromHex(0x4E5360);
        t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.0f);
        t.cardShadowNear = Color::fromHex(0x000000, 0.0f);
        t.cardShadowFar = Color::fromHex(0x000000, 0.0f);
        t.pressOverlay = Color::fromHex(0x000000, 0.06f);

        t.heroStageTop = Color::fromHex(0xF0F1F3);
        t.heroStageBottom = Color::fromHex(0xF0F1F3);
        t.heroStageGlow = Color::fromHex(0x007AFF, 0.0f);
        t.heroStageBorder = Color::fromHex(0x000000, 0.0f);

        t.tileOffBg = Color::fromHex(0xF5F6F8);
        t.tileOffHoverBg = Color::fromHex(0xECEEF2);
        t.tileOffBorder = Color::fromHex(0x000000, 16.0f / 255.0f);
        t.tileIconBadgeOffBg = Color::fromHex(0xECEEF2);
        t.sliderTrackBg = Color::fromHex(0xE5E6EA);
        t.sliderFillBg = Color::fromHex(0x007AFF);
        t.switchTrackOn = Color::fromHex(0x007AFF);
        t.switchTrackOff = Color::fromHex(0xD8DADC);
        t.switchThumb = Color::fromHex(0xFFFFFF);
        t.segmentedBg = Color::fromHex(0xF0F1F3);
        t.segmentedThumbBg = Color::fromHex(0xFFFFFF);

        t.accentGradient = {t.primary, t.primaryContainer};
        t.accentSolid = t.primary;
        t.accentSoftBg = t.primaryFixed;
        t.accentBorder = t.primaryContainer;
        t.success = Color::fromHex(0x006B48);
        t.successSoftBg = Color::fromHex(0xE3F7EE);
        t.warning = Color::fromHex(0x8C4500);
        t.warningSoftBg = Color::fromHex(0xFFF2DE);
        t.danger = Color::fromHex(0xC92A2A);
        t.onDanger = Color::fromHex(0xFFFFFF);
        t.dangerSoftBg = Color::fromHex(0xFEECEB);
        t.indigo = Color::fromHex(0x4338CA);
        t.indigoSoftBg = Color::fromHex(0xECEBFF);
        t.sponsorRose = Color::fromHex(0xBE123C);
        t.sponsorRoseSoftBg = Color::fromHex(0xFFF1F5);
        t.sponsorAlipay = Color::fromHex(0x0052CC);
        t.sponsorAlipaySoftBg = Color::fromHex(0xEAF2FF);

        t.inkPrimary = t.onSurface;
        t.inkSecondary = t.onSurfaceVariant;
        t.inkTertiary = Color::fromHex(0x5E6473);
        t.inkOnAccent = Color::fromHex(0xFFFFFF);
        t.divider = Color::fromHex(0x000000, 20.0f / 255.0f); // #14000000
        t.focusRing = t.primaryContainer;
    } else {
        // ColorOS 17 (COUI) Dark AMOLED Surface Hierarchy: #000000 pure black canvas + #1C1C1E matte anti-glare cards
        t.surface = Color::fromHex(0x000000);
        t.surfaceContainerLowest = Color::fromHex(0x000000);
        t.surfaceContainerLow = Color::fromHex(0x1C1C1E);
        t.surfaceContainer = Color::fromHex(0x242426);
        t.surfaceContainerHigh = Color::fromHex(0x2C2C2E);
        t.surfaceContainerHighest = Color::fromHex(0x3A3A3C);
        t.primary = Color::fromHex(0x1A8CFF);
        t.primaryContainer = Color::fromHex(0x0A84FF);
        t.onPrimaryContainer = Color::fromHex(0x001433);
        t.primaryFixed = Color::fromHex(0x091A2E);
        t.onPrimaryFixed = Color::fromHex(0x8AC4FF);
        t.secondaryContainer = Color::fromHex(0x091A2E);
        t.onSecondaryContainer = Color::fromHex(0x8AC4FF);
        t.onSurface = Color::fromHex(0xF5F6F8);
        t.onSurfaceVariant = Color::fromHex(0xB8BDC9);
        t.outline = Color::fromHex(0x8E929E);
        t.outlineVariant = Color::fromHex(0xFFFFFF, 36.0f / 255.0f); // #24FFFFFF

        t.canvasBg = t.surface;
        t.ambientGlowTopLeft = Color::fromHex(0x000000, 0.0f);
        t.ambientGlowBottomRight = Color::fromHex(0x000000, 0.0f);

        t.navRailBg = Color::fromHex(0x000000);
        t.navRailBorder = Color::fromHex(0xFFFFFF, 26.0f / 255.0f);
        t.navPillActiveBg = Color::fromHex(0x1C1C1E);
        t.navPillHoverBg = Color::fromHex(0x141416);
        t.navPillActiveText = Color::fromHex(0x6BB6FF);

        // Matte anti-glare #1C1C1E card with subtle 1px #22FFFFFF border; strictly NO fake white specular highlight
        t.cardBg = Color::fromHex(0x1C1C1E);
        t.cardElevatedBg = Color::fromHex(0x242426);
        t.cardBorder = Color::fromHex(0xFFFFFF, 34.0f / 255.0f); // #22FFFFFF (within #1EFFFFFF-#24FFFFFF)
        t.borderStrong = Color::fromHex(0xA6ABB8);
        t.cardSpecularTop = Color::fromHex(0xFFFFFF, 0.0f);
        t.cardShadowNear = Color::fromHex(0x000000, 0.0f);
        t.cardShadowFar = Color::fromHex(0x000000, 0.0f);
        t.pressOverlay = Color::fromHex(0xFFFFFF, 0.08f);

        t.heroStageTop = Color::fromHex(0x000000);
        t.heroStageBottom = Color::fromHex(0x000000);
        t.heroStageGlow = Color::fromHex(0x1A8CFF, 0.0f);
        t.heroStageBorder = Color::fromHex(0xFFFFFF, 28.0f / 255.0f);

        t.tileOffBg = Color::fromHex(0x242426);
        t.tileOffHoverBg = Color::fromHex(0x2C2C2E);
        t.tileOffBorder = Color::fromHex(0xFFFFFF, 32.0f / 255.0f);
        t.tileIconBadgeOffBg = Color::fromHex(0x2C2C2E);
        t.sliderTrackBg = Color::fromHex(0x2C2C2E);
        t.sliderFillBg = Color::fromHex(0x1A8CFF);
        t.switchTrackOn = Color::fromHex(0x1A8CFF);
        t.switchTrackOff = Color::fromHex(0x3A3A3C);
        t.switchThumb = Color::fromHex(0xFFFFFF);
        t.segmentedBg = Color::fromHex(0x242426);
        t.segmentedThumbBg = Color::fromHex(0x2C2C2E);

        t.accentGradient = {t.primary, t.primaryContainer};
        t.accentSolid = t.primary;
        t.accentSoftBg = t.primaryFixed;
        t.accentBorder = t.primary;
        t.success = Color::fromHex(0x4ADE80);
        t.successSoftBg = Color::fromHex(0x0B2E1E);
        t.warning = Color::fromHex(0xFCD34D);
        t.warningSoftBg = Color::fromHex(0x332406);
        t.danger = Color::fromHex(0xFF6B6B);
        t.onDanger = Color::fromHex(0x2B0000);
        t.dangerSoftBg = Color::fromHex(0x3B1214);
        t.indigo = Color::fromHex(0xA5B4FC);
        t.indigoSoftBg = Color::fromHex(0x1E1F47);
        t.sponsorRose = Color::fromHex(0xFF9EB5);
        t.sponsorRoseSoftBg = Color::fromHex(0x3B1220);
        t.sponsorAlipay = Color::fromHex(0x7CC0FF);
        t.sponsorAlipaySoftBg = Color::fromHex(0x0C223D);

        t.inkPrimary = t.onSurface;
        t.inkSecondary = t.onSurfaceVariant;
        t.inkTertiary = Color::fromHex(0x989EAC);
        t.inkOnAccent = Color::fromHex(0x001433);
        t.divider = Color::fromHex(0xFFFFFF, 36.0f / 255.0f); // #24FFFFFF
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
    t.switchTrackOn = pal.primary;
    t.sliderFillBg = pal.primary;
    t.primaryFixed =
        compositeOver(pal.primary.withAlpha(mode == ThemeMode::Light ? 0.14f : 0.24f), t.surfaceContainerLow);
    t.secondaryContainer = t.primaryFixed;
    t.navPillActiveBg = t.cardBg;
    t.navPillActiveText = (mode == ThemeMode::Light) ? pal.primary : Color::fromHex(0xF0F4FF);
    t.onPrimaryFixed = t.navPillActiveText;
    t.onSecondaryContainer = t.navPillActiveText;
    t.focusRing = (mode == ThemeMode::Light) ? pal.primary : pal.primaryEnd;
    t.heroStageGlow = pal.surfaceTint.withAlpha(0.0f);
    t.ambientGlowTopLeft = pal.surfaceTint.withAlpha(0.0f);
    const Color white = Color::fromHex(0xFFFFFF);
    const Color darkInk = Color::fromHex(0x001433);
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
