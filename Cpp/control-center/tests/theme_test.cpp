#include "cc/theme.h"
#include "cc/appearance_model.h"

#include "test_check.h"
#include <iostream>

int main() {
    using namespace dotisle::cc;

    auto auditTheme = [](const ThemeTokens& t) {
        const Color navBg = compositeOver(t.navRailBg, t.canvasBg);
        const float minText = t.highContrast ? 7.0f : 4.5f;

        // Text pairs (SC 1.4.3: >= 4.5:1; High Contrast >= 7.0:1)
        CC_CHECK(contrastRatio(t.inkPrimary, t.cardBg) >= 7.0f);
        CC_CHECK(contrastRatio(t.inkPrimary, t.canvasBg) >= 7.0f);
        CC_CHECK(contrastRatio(t.inkPrimary, t.tileOffBg) >= 7.0f);
        CC_CHECK(contrastRatio(t.inkSecondary, t.cardBg) >= minText);
        CC_CHECK(contrastRatio(t.inkSecondary, t.tileOffBg) >= minText);
        CC_CHECK(contrastRatio(t.inkTertiary, t.cardBg) >= minText);
        CC_CHECK(contrastRatio(t.inkTertiary, t.tileOffBg) >= minText);
        CC_CHECK(contrastRatio(t.inkOnAccent, t.accentSolid) >= minText);
        CC_CHECK(contrastRatio(t.inkOnAccent, t.accentGradient.start) >= minText);
        CC_CHECK(contrastRatio(t.inkOnAccent, t.accentGradient.end) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.navPillActiveText, t.navPillActiveBg, navBg) >= minText);
        CC_CHECK(contrastRatio(t.navPillActiveText, t.segmentedThumbBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.accentSolid, t.accentSoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.success, t.successSoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.warning, t.warningSoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.danger, t.dangerSoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatio(t.danger, t.dangerSoftBg) >= minText);
        CC_CHECK(contrastRatio(t.onDanger, t.danger) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.onDanger, t.danger.withAlpha(0.88f), t.cardBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.indigo, t.indigoSoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.sponsorRose, t.sponsorRoseSoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatio(t.sponsorRose, t.sponsorRoseSoftBg) >= minText);
        CC_CHECK(contrastRatio(t.sponsorRose, t.cardBg) >= minText);
        CC_CHECK(contrastRatio(t.inkPrimary, t.sponsorRoseSoftBg) >= minText);
        CC_CHECK(contrastRatioOnSurface(t.sponsorAlipay, t.sponsorAlipaySoftBg, t.cardBg) >= minText);
        CC_CHECK(contrastRatio(t.sponsorAlipay, t.sponsorAlipaySoftBg) >= minText);
        CC_CHECK(contrastRatio(t.sponsorAlipay, t.cardBg) >= minText);

        // Non-text UI component & state pairs (SC 1.4.11: >= 3.0:1)
        CC_CHECK(contrastRatio(t.switchTrackOn, t.cardBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.switchThumb, t.switchTrackOn) >= 3.0f);
        CC_CHECK(contrastRatio(t.sliderFillBg, t.cardBg) >= 3.0f);
        if (t.highContrast) {
            CC_CHECK(contrastRatio(t.switchTrackOff, t.cardBg) >= 3.0f);
            CC_CHECK(contrastRatio(t.switchThumb, t.switchTrackOff) >= 3.0f);
            CC_CHECK(contrastRatio(t.sliderTrackBg, t.cardBg) >= 3.0f);
            CC_CHECK(contrastRatio(t.cardBorder, t.cardBg) >= 3.0f);
            CC_CHECK(contrastRatio(t.cardBorder, t.canvasBg) >= 3.0f);
            CC_CHECK(contrastRatio(t.tileOffBorder, t.tileOffBg) >= 3.0f);
            CC_CHECK(contrastRatio(t.navRailBorder, navBg) >= 3.0f);
            CC_CHECK(t.sponsorRose.a >= 0.999f);
            CC_CHECK(t.sponsorRoseSoftBg.a >= 0.999f);
            CC_CHECK(t.sponsorAlipay.a >= 0.999f);
            CC_CHECK(t.sponsorAlipaySoftBg.a >= 0.999f);
        }
        CC_CHECK(contrastRatio(t.borderStrong, t.cardBg) >= 4.5f);
        CC_CHECK(contrastRatio(t.accentBorder, t.cardBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.focusRing, t.cardBg) >= (t.highContrast ? 7.0f : 3.0f));
        CC_CHECK(contrastRatio(t.focusRing, t.canvasBg) >= (t.highContrast ? 7.0f : 3.0f));
        CC_CHECK(contrastRatio(t.focusRing, t.tileOffBg) >= (t.highContrast ? 7.0f : 3.0f));

        // COUI 17 tonal surface & container contrast pairs
        CC_CHECK(contrastRatio(t.onSurface, t.surface) >= 7.0f);
        CC_CHECK(contrastRatio(t.onSurface, t.surfaceContainerLowest) >= 7.0f);
        CC_CHECK(contrastRatio(t.onSurfaceVariant, t.surfaceContainerLowest) >= minText);
        CC_CHECK(contrastRatio(t.onPrimaryContainer, t.primaryContainer) >= minText);
        CC_CHECK(contrastRatio(t.onPrimaryFixed, t.primaryFixed) >= minText);
        CC_CHECK(contrastRatio(t.onSecondaryContainer, t.secondaryContainer) >= minText);
        CC_CHECK(contrastRatio(t.outline, t.surfaceContainerLowest) >= 3.0f);
        CC_CHECK(contrastRatio(t.outline, t.surfaceContainer) >= 3.0f);
        CC_CHECK(contrastRatio(t.outline, t.cardBg) >= 3.0f);

        // COUI 17 zero drop-shadow & zero top specular highlight invariant
        CC_CHECK(t.cardShadowNear.a == 0.0f);
        CC_CHECK(t.cardShadowFar.a == 0.0f);
        CC_CHECK(t.cardSpecularTop.a == 0.0f);
        CC_CHECK(t.ambientGlowTopLeft.a == 0.0f);
        CC_CHECK(t.ambientGlowBottomRight.a == 0.0f);

        // COUI 17 concentric superellipse radii hierarchy (20px grouping cards, 18px seekbar track)
        CC_CHECK(t.radii.heroCard == 24.0f);
        CC_CHECK(t.radii.bentoCard == 20.0f);
        CC_CHECK(t.radii.brandCard == 20.0f);
        CC_CHECK(t.radii.innerTile == 16.0f);
        CC_CHECK(t.radii.segmentedInnerCorner == 6.0f);
        CC_CHECK(t.radii.segmentedGap == 3.0f);
        CC_CHECK(t.radii.dividerInset == 16.0f);
        CC_CHECK(t.radii.inputField == 16.0f);
        CC_CHECK(t.radii.searchPill >= 999.0f);
        CC_CHECK(t.radii.sliderTrack == 9.0f);
        CC_CHECK(t.radii.fullPill >= 999.0f);
        CC_CHECK(t.radii.navPill >= 999.0f);
        CC_CHECK(t.radii.heroCard > t.radii.bentoCard);
        CC_CHECK(t.radii.bentoCard > t.radii.innerTile);
        CC_CHECK(t.radii.segmentedOuter > t.radii.segmentedThumb);
        CC_CHECK(t.radii.segmentedOuter - t.radii.segmentedThumb == 4.0f);
    };

    for (ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
        for (bool hc : {false, true}) {
            const auto t = makeTheme(mode, hc);
            CC_CHECK(t.highContrast == hc);
            auditTheme(t);
        }
    }

    // Light vs Dark AMOLED canvas luminance & COUI 17 exact hex tokens
    const auto light = makeTheme(ThemeMode::Light);
    const auto dark = makeTheme(ThemeMode::Dark);
    CC_CHECK(relativeLuminance(light.canvasBg) > 0.85f);
    CC_CHECK(relativeLuminance(dark.canvasBg) < 0.001f);

    auto sameRgb = [](const Color& a, std::uint32_t hex) {
        const Color b = Color::fromHex(hex);
        return std::abs(a.r - b.r) < 0.002f && std::abs(a.g - b.g) < 0.002f && std::abs(a.b - b.b) < 0.002f;
    };
    // COUI 17 Light Inverted Surface Hierarchy (#F0F1F3 canvas + #FFFFFF cards + #007AFF controls)
    CC_CHECK(sameRgb(light.canvasBg, 0xF0F1F3));
    CC_CHECK(sameRgb(light.cardBg, 0xFFFFFF));
    CC_CHECK(light.cardBorder.a == 0.0f);
    CC_CHECK(sameRgb(light.switchTrackOn, 0x007AFF));
    CC_CHECK(sameRgb(light.sliderFillBg, 0x007AFF));
    CC_CHECK(sameRgb(light.switchTrackOff, 0xD8DADC));
    CC_CHECK(sameRgb(light.sliderTrackBg, 0xE5E6EA));
    CC_CHECK(sameRgb(light.primary, 0x0066DB));
    CC_CHECK(sameRgb(light.primaryContainer, 0x0070EB));
    CC_CHECK(sameRgb(light.primaryFixed, 0xEAF3FF));
    CC_CHECK(sameRgb(light.onSurface, 0x111317));
    CC_CHECK(std::abs(light.pressOverlay.a - 0.06f) < 0.005f);

    // COUI 17 Dark AMOLED Surface Hierarchy (#000000 canvas + #1C1C1E matte cards + subtle 1px #22FFFFFF border)
    CC_CHECK(sameRgb(dark.canvasBg, 0x000000));
    CC_CHECK(sameRgb(dark.cardBg, 0x1C1C1E));
    CC_CHECK(dark.cardBorder.a >= 0.11f && dark.cardBorder.a <= 0.15f);
    CC_CHECK(sameRgb(dark.switchTrackOn, 0x1A8CFF));
    CC_CHECK(sameRgb(dark.sliderFillBg, 0x1A8CFF));
    CC_CHECK(sameRgb(dark.switchTrackOff, 0x3A3A3C));
    CC_CHECK(sameRgb(dark.sliderTrackBg, 0x2C2C2E));
    CC_CHECK(std::abs(dark.pressOverlay.a - 0.08f) < 0.005f);

    // Inverted Surface Hierarchy monotonicity (Light: card brighter than canvas; Dark AMOLED: card brighter than pure black canvas)
    CC_CHECK(relativeLuminance(light.cardBg) > relativeLuminance(light.canvasBg));
    CC_CHECK(relativeLuminance(light.surfaceContainerLowest) > relativeLuminance(light.surfaceContainerLow));
    CC_CHECK(relativeLuminance(light.surfaceContainerLow) > relativeLuminance(light.surface));
    CC_CHECK(relativeLuminance(light.surface) > relativeLuminance(light.surfaceContainerHigh));
    CC_CHECK(relativeLuminance(light.surfaceContainerHigh) > relativeLuminance(light.surfaceContainerHighest));
    CC_CHECK(relativeLuminance(dark.cardBg) > relativeLuminance(dark.canvasBg));
    CC_CHECK(relativeLuminance(dark.surfaceContainerLowest) < relativeLuminance(dark.surfaceContainerLow));
    CC_CHECK(relativeLuminance(dark.surfaceContainerLow) < relativeLuminance(dark.surfaceContainer));
    CC_CHECK(relativeLuminance(dark.surfaceContainer) < relativeLuminance(dark.surfaceContainerHigh));
    CC_CHECK(relativeLuminance(dark.surfaceContainerHigh) < relativeLuminance(dark.surfaceContainerHighest));

    // High Contrast pure black / pure white canvas sanity
    const auto hcLight = makeTheme(ThemeMode::Light, true);
    const auto hcDark = makeTheme(ThemeMode::Dark, true);
    CC_CHECK(relativeLuminance(hcLight.canvasBg) > 0.99f);
    CC_CHECK(relativeLuminance(hcDark.canvasBg) < 0.001f);

    // Phase 3: Monet dynamic accent themes must preserve WCAG 2.2 AA contrast across all 8 swatches
    for (const auto& sw : colorSwatchPresets()) {
        for (ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            for (bool hc : {false, true}) {
                const auto t = makeThemeWithAccent(mode, sw.rgb, hc);
                CC_CHECK(contrastRatio(t.inkOnAccent, t.accentSolid) >= 4.5f);
                CC_CHECK(contrastRatio(t.inkOnAccent, t.accentGradient.start) >= 4.5f);
                CC_CHECK(contrastRatio(t.inkOnAccent, t.accentGradient.end) >= 4.5f);
                CC_CHECK(contrastRatio(t.inkPrimary, t.cardBg) >= 7.0f);
                CC_CHECK(contrastRatio(t.inkSecondary, t.cardBg) >= 4.5f);
                CC_CHECK(contrastRatio(t.onDanger, t.danger) >= (hc ? 7.0f : 4.5f));
                CC_CHECK(contrastRatio(t.danger, t.dangerSoftBg) >= (hc ? 7.0f : 4.5f));
                CC_CHECK(contrastRatio(t.outline, t.cardBg) >= 3.0f);
            }
        }
    }

    std::cout << "theme_test PASSED\n";
    return 0;
}
