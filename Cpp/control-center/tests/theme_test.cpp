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
        CC_CHECK(contrastRatioOnSurface(t.indigo, t.indigoSoftBg, t.cardBg) >= minText);

        // Non-text UI component & state pairs (SC 1.4.11: >= 3.0:1)
        CC_CHECK(contrastRatio(t.switchTrackOff, t.cardBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.switchThumb, t.switchTrackOff) >= 3.0f);
        CC_CHECK(contrastRatio(t.sliderTrackBg, t.cardBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.cardBorder, t.cardBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.cardBorder, t.canvasBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.borderStrong, t.cardBg) >= 4.5f);
        CC_CHECK(contrastRatio(t.tileOffBorder, t.tileOffBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.accentBorder, t.cardBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.navRailBorder, navBg) >= 3.0f);
        CC_CHECK(contrastRatio(t.focusRing, t.cardBg) >= (t.highContrast ? 7.0f : 3.0f));
        CC_CHECK(contrastRatio(t.focusRing, t.canvasBg) >= (t.highContrast ? 7.0f : 3.0f));
        CC_CHECK(contrastRatio(t.focusRing, t.tileOffBg) >= (t.highContrast ? 7.0f : 3.0f));

        // Concentric radii hierarchy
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

    // Light vs Dark canvas luminance sanity
    const auto light = makeTheme(ThemeMode::Light);
    const auto dark = makeTheme(ThemeMode::Dark);
    CC_CHECK(relativeLuminance(light.canvasBg) > 0.80f);
    CC_CHECK(relativeLuminance(dark.canvasBg) < 0.05f);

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
            }
        }
    }

    std::cout << "theme_test PASSED\n";
    return 0;
}
