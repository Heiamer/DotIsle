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

        // M3E tonal surface & container contrast pairs
        CC_CHECK(contrastRatio(t.onSurface, t.surface) >= 7.0f);
        CC_CHECK(contrastRatio(t.onSurface, t.surfaceContainerLowest) >= 7.0f);
        CC_CHECK(contrastRatio(t.onSurfaceVariant, t.surfaceContainerLowest) >= minText);
        CC_CHECK(contrastRatio(t.onPrimaryContainer, t.primaryContainer) >= minText);
        CC_CHECK(contrastRatio(t.onPrimaryFixed, t.primaryFixed) >= minText);
        CC_CHECK(contrastRatio(t.onSecondaryContainer, t.secondaryContainer) >= minText);
        CC_CHECK(contrastRatio(t.outline, t.surfaceContainerLowest) >= 3.0f);
        CC_CHECK(contrastRatio(t.outline, t.surfaceContainer) >= 3.0f);
        CC_CHECK(contrastRatio(t.outline, t.cardBg) >= 3.0f);

        // Concentric radii hierarchy & M3E radii tokens
        CC_CHECK(t.radii.heroCard == 28.0f);
        CC_CHECK(t.radii.bentoCard == 24.0f);
        CC_CHECK(t.radii.brandCard == 20.0f);
        CC_CHECK(t.radii.innerTile == 16.0f);
        CC_CHECK(t.radii.segmentedInnerCorner == 6.0f);
        CC_CHECK(t.radii.segmentedGap == 3.0f);
        CC_CHECK(t.radii.inputField == 16.0f);
        CC_CHECK(t.radii.sliderTrack == 8.0f);
        CC_CHECK(t.radii.fullPill >= 999.0f);
        CC_CHECK(t.radii.navPill >= 999.0f);
        CC_CHECK(t.radii.heroCard > t.radii.bentoCard);
        CC_CHECK(t.radii.bentoCard > t.radii.brandCard);
        CC_CHECK(t.radii.brandCard > t.radii.innerTile);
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

    // Light vs Dark canvas luminance sanity & M3E Light exact hex tokens
    const auto light = makeTheme(ThemeMode::Light);
    const auto dark = makeTheme(ThemeMode::Dark);
    CC_CHECK(relativeLuminance(light.canvasBg) > 0.80f);
    CC_CHECK(relativeLuminance(dark.canvasBg) < 0.05f);

    auto sameRgb = [](const Color& a, std::uint32_t hex) {
        const Color b = Color::fromHex(hex);
        return std::abs(a.r - b.r) < 0.002f && std::abs(a.g - b.g) < 0.002f && std::abs(a.b - b.b) < 0.002f;
    };
    CC_CHECK(sameRgb(light.surface, 0xF9F9FF));
    CC_CHECK(sameRgb(light.surfaceContainerLow, 0xF1F3FC));
    CC_CHECK(sameRgb(light.surfaceContainerHigh, 0xE3E7F5));
    CC_CHECK(sameRgb(light.surfaceContainerLowest, 0xFFFFFF));
    CC_CHECK(sameRgb(light.primary, 0x003FDD));
    CC_CHECK(sameRgb(light.primaryContainer, 0x2B59FF));
    CC_CHECK(sameRgb(light.primaryFixed, 0xDCE2FF));
    CC_CHECK(sameRgb(light.secondaryContainer, 0xDBE1FE));
    CC_CHECK(sameRgb(light.onSurface, 0x191C20));
    CC_CHECK(sameRgb(light.onSurfaceVariant, 0x434656));
    CC_CHECK(sameRgb(light.outline, 0x747688));
    CC_CHECK(sameRgb(light.outlineVariant, 0xC4C5D9));

    // Tonal surface hierarchy monotonicity (Light: Lowest brightest -> Highest darkest; Dark: inverse)
    CC_CHECK(relativeLuminance(light.surfaceContainerLowest) > relativeLuminance(light.surface));
    CC_CHECK(relativeLuminance(light.surface) > relativeLuminance(light.surfaceContainerLow));
    CC_CHECK(relativeLuminance(light.surfaceContainerLow) > relativeLuminance(light.surfaceContainerHigh));
    CC_CHECK(relativeLuminance(light.surfaceContainerHigh) > relativeLuminance(light.surfaceContainerHighest));
    CC_CHECK(relativeLuminance(dark.surfaceContainerLowest) < relativeLuminance(dark.surface));
    CC_CHECK(relativeLuminance(dark.surface) < relativeLuminance(dark.surfaceContainerLow));
    CC_CHECK(relativeLuminance(dark.surfaceContainerLow) < relativeLuminance(dark.surfaceContainerHigh));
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
