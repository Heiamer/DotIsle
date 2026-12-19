#include "cc/theme.h"
#include "cc/appearance_model.h"

#include "test_check.h"
#include <iostream>

int main() {
    using namespace dotisle::cc;

    for (ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
        const auto t = makeTheme(mode);

        // Primary ink on card background must exceed WCAG AAA (>= 7.0)
        const float primaryOnCard = contrastRatio(t.inkPrimary, t.cardBg);
        CC_CHECK(primaryOnCard >= 7.0f);

        // Secondary ink on card background must meet WCAG AA (>= 4.5)
        const float secondaryOnCard = contrastRatio(t.inkSecondary, t.cardBg);
        CC_CHECK(secondaryOnCard >= 4.5f);

        // White text on primary ColorOS accent must meet WCAG AA (>= 4.5)
        const float onAccent = contrastRatio(t.inkOnAccent, t.accentSolid);
        CC_CHECK(onAccent >= 4.5f);

        // Concentric radii hierarchy
        CC_CHECK(t.radii.heroCard > t.radii.bentoCard);
        CC_CHECK(t.radii.bentoCard > t.radii.innerTile);
        CC_CHECK(t.radii.segmentedOuter > t.radii.segmentedThumb);
        CC_CHECK(t.radii.segmentedOuter - t.radii.segmentedThumb == 4.0f);
    }

    // Light vs Dark canvas luminance sanity
    const auto light = makeTheme(ThemeMode::Light);
    const auto dark = makeTheme(ThemeMode::Dark);
    CC_CHECK(relativeLuminance(light.canvasBg) > 0.80f);
    CC_CHECK(relativeLuminance(dark.canvasBg) < 0.05f);

    // Phase 3: Monet dynamic accent themes must preserve WCAG AA contrast across all 8 swatches
    for (const auto& sw : colorSwatchPresets()) {
        for (ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            for (bool hc : {false, true}) {
                const auto t = makeThemeWithAccent(mode, sw.rgb, hc);
                CC_CHECK(contrastRatio(t.inkOnAccent, t.accentSolid) >= 4.5f);
                CC_CHECK(contrastRatio(t.inkPrimary, t.cardBg) >= 7.0f);
                CC_CHECK(contrastRatio(t.inkSecondary, t.cardBg) >= 4.5f);
            }
        }
    }

    std::cout << "theme_test PASSED\n";
    return 0;
}
