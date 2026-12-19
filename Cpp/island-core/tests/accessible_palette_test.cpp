// WCAG 2.2 AA contrast and Windows High Contrast unit tests for DotIsle C++23 shared palette tokens.
#include "accessible_palette.h"
#include <cstdio>
#include <cstdlib>

using namespace island::accessible;

namespace {

int g_failures = 0;

void checkContrast(const char* name, RgbF fg, RgbF bg, double minRatio, int line) {
    const double ratio = contrastRatio(fg, bg);
    if (ratio < minRatio) {
        std::fprintf(stderr, "[FAIL] Line %d: %s measured %.2f:1 (expected >= %.1f:1)\n", line, name, ratio, minRatio);
        ++g_failures;
    }
}

void checkCond(bool cond, const char* msg, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] Line %d: %s\n", line, msg);
        ++g_failures;
    }
}

#define CHECK_CONTRAST(name, fg, bg, minRatio) checkContrast(name, fg, bg, minRatio, __LINE__)
#define CHECK(cond, msg) checkCond((cond), msg, __LINE__)

} // namespace

int main() {
    const HighContrastPalette normalHc{};
    const RgbF kWhite = unpackRgb(0xffffffu);
    const RgbF kIslandDark = unpackRgb(0x0c0c0eu);
    const RgbF kIslandBot = unpackRgb(0x222226u);
    const RgbF kLightFieldTallOverWhite = compositeOver(0x162036u, kLightFieldTallAlpha3, kWhite);
    const RgbF kLightFieldCompactOverWhite = compositeOver(0x162036u, kLightFieldCompactAlpha2, kWhite);

    // -------------------------------------------------------------------------
    // 1. Island surface tokens (renderer.cpp, progress.cpp, host.cpp)
    // -------------------------------------------------------------------------
    const auto island = islandTokens(normalHc);
    CHECK_CONTRAST("1a. Island primary button normal", unpackRgb(island.primaryBtnText), unpackRgb(island.primaryBtnBg),
                   4.5);
    CHECK_CONTRAST("1b. Island primary button hover", unpackRgb(island.primaryBtnText),
                   unpackRgb(island.primaryBtnHoverBg), 4.5);
    CHECK_CONTRAST("1c. Island primary button pressed", unpackRgb(island.primaryBtnText),
                   unpackRgb(island.primaryBtnPressedBg), 4.5);

    CHECK_CONTRAST("2a. Island timer ring track on dark",
                   compositeOver(island.trackUnfilled, island.trackUnfilledAlpha, kIslandDark), kIslandDark, 3.0);
    CHECK_CONTRAST("2b. Island timer ring track on LightField-over-white",
                   compositeOver(island.trackUnfilled, island.trackUnfilledAlpha, kLightFieldTallOverWhite),
                   kLightFieldTallOverWhite, 3.0);

    CHECK_CONTRAST("3. Island LightField muted text over white desktop", unpackRgb(island.textMuted),
                   kLightFieldTallOverWhite, 4.5);

    CHECK_CONTRAST("4a. Island session pill border on dark",
                   compositeOver(island.sessionPillBorder, island.sessionPillBorderAlpha, kIslandDark), kIslandDark,
                   3.0);
    CHECK_CONTRAST("4b. Island session pill border on LightField-over-white",
                   compositeOver(island.sessionPillBorder, island.sessionPillBorderAlpha, kLightFieldTallOverWhite),
                   kLightFieldTallOverWhite, 3.0);

    CHECK(kMinIdleOpacityPct >= 75 && kMinIdleOpacity >= 0.75f, "idleOpacity floor raised to >= 75%");
    CHECK_CONTRAST("5a. Island dimmed inline strip primary text over white desktop",
                   compositeOver(island.textPrimary, 0.96f * kMinIdleOpacity, kLightFieldCompactOverWhite),
                   kLightFieldCompactOverWhite, 4.5);
    CHECK_CONTRAST(
        "5b. Island dimmed inline strip secondary text over white desktop",
        compositeOver(island.textPrimary, island.stripSecondaryAlpha * kMinIdleOpacity, kLightFieldCompactOverWhite),
        kLightFieldCompactOverWhite, 4.5);

    CHECK_CONTRAST("6a. Island GPU label on dark", unpackRgb(island.metricGpu), kIslandDark, 4.5);
    CHECK_CONTRAST("6b. Island GPU label dimmed on LightField-over-white",
                   compositeOver(island.metricGpu, kMinIdleOpacity, kLightFieldCompactOverWhite),
                   kLightFieldCompactOverWhite, 4.5);
    CHECK_CONTRAST("6c. Island CPU label dimmed on LightField-over-white",
                   compositeOver(island.metricCpu, kMinIdleOpacity, kLightFieldCompactOverWhite),
                   kLightFieldCompactOverWhite, 4.5);
    CHECK_CONTRAST("6d. Island RAM label dimmed on LightField-over-white",
                   compositeOver(island.metricRam, kMinIdleOpacity, kLightFieldCompactOverWhite),
                   kLightFieldCompactOverWhite, 4.5);

    CHECK_CONTRAST("7a. Island expanded artist text on LightField-over-white",
                   compositeOver(island.textPrimary, island.artistTextAlpha, kLightFieldTallOverWhite),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("7b. Island expanded timestamps on LightField-over-white",
                   compositeOver(island.textPrimary, island.timestampAlpha, kLightFieldTallOverWhite),
                   kLightFieldTallOverWhite, 4.5);

    CHECK_CONTRAST("8a. Island unfilled seek track on dark",
                   compositeOver(island.trackUnfilled, island.trackUnfilledAlpha, kIslandBot), kIslandBot, 3.0);
    CHECK_CONTRAST("8b. Island unfilled seek track on LightField-over-white",
                   compositeOver(island.trackUnfilled, island.trackUnfilledAlpha, kLightFieldTallOverWhite),
                   kLightFieldTallOverWhite, 3.0);

    // 8c. Island semantic activity & quota accents on dark, LightField-over-white, and light #F5F5F7 / #FFFFFF
    const RgbF kLightSurface = unpackRgb(0xf5f5f7u);
    const auto islandLight = islandTokens(normalHc, true);
    CHECK_CONTRAST("8c. Island dark accentAmber on dark", unpackRgb(island.accentAmber), kIslandDark, 4.5);
    CHECK_CONTRAST("8d. Island dark accentAmber on LightField-over-white", unpackRgb(island.accentAmber),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8e. Island dark accentSky on LightField-over-white", unpackRgb(island.accentSky),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8f. Island dark accentMint on LightField-over-white", unpackRgb(island.accentMint),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8g. Island dark accentLilac on LightField-over-white", unpackRgb(island.accentLilac),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8h. Island dark quotaHour on LightField-over-white", unpackRgb(island.quotaHour),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8i. Island dark quotaWeek on LightField-over-white", unpackRgb(island.quotaWeek),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8j. Island dark accentMuted on LightField-over-white", unpackRgb(island.accentMuted),
                   kLightFieldTallOverWhite, 4.5);
    CHECK_CONTRAST("8k. Island dark quotaFallbackText on LightField-over-white", unpackRgb(island.quotaFallbackText),
                   kLightFieldTallOverWhite, 4.5);

    CHECK_CONTRAST("8l. Island light accentAmber on #F5F5F7", unpackRgb(islandLight.accentAmber), kLightSurface, 4.5);
    CHECK_CONTRAST("8m. Island light accentSky on #F5F5F7", unpackRgb(islandLight.accentSky), kLightSurface, 4.5);
    CHECK_CONTRAST("8n. Island light accentMint on #F5F5F7", unpackRgb(islandLight.accentMint), kLightSurface, 4.5);
    CHECK_CONTRAST("8o. Island light accentLilac on #F5F5F7", unpackRgb(islandLight.accentLilac), kLightSurface, 4.5);
    CHECK_CONTRAST("8p. Island light quotaHour on #F5F5F7", unpackRgb(islandLight.quotaHour), kLightSurface, 4.5);
    CHECK_CONTRAST("8q. Island light quotaWeek on #F5F5F7", unpackRgb(islandLight.quotaWeek), kLightSurface, 4.5);
    CHECK_CONTRAST("8r. Island light accentMuted on #F5F5F7", unpackRgb(islandLight.accentMuted), kLightSurface, 4.5);
    CHECK_CONTRAST("8s. Island light quotaFallbackText on #F5F5F7", unpackRgb(islandLight.quotaFallbackText),
                   kLightSurface, 4.5);
    CHECK_CONTRAST("8t. Island light unfilled track on #F5F5F7",
                   compositeOver(islandLight.trackUnfilled, islandLight.trackUnfilledAlpha, kLightSurface),
                   kLightSurface, 3.0);
    CHECK_CONTRAST("8u. Island light accentAmber on #FFFFFF", unpackRgb(islandLight.accentAmber), kWhite, 4.5);
    CHECK_CONTRAST("8v. Island light quotaHour on #FFFFFF", unpackRgb(islandLight.quotaHour), kWhite, 4.5);

    // -------------------------------------------------------------------------
    // 2. Desktop Widgets surface tokens (desktop_bridge.cpp)
    // -------------------------------------------------------------------------
    const auto wDark = widgetTokens(false, 1.0f, normalHc);
    const auto wLight = widgetTokens(true, 1.0f, normalHc);
    const RgbF kWidgetDarkBg = unpackRgb(wDark.cardBg);
    const RgbF kWidgetLightBg = unpackRgb(wLight.cardBg);

    CHECK_CONTRAST("9. Widget kBlueLight on white", unpackRgb(wLight.blue), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("10. Widget kGreenLight on white", unpackRgb(wLight.green), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("11a. Widget kRedLight on white", unpackRgb(wLight.red), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("11b. Widget calendar badge text on badge fill (light)", unpackRgb(wLight.badgeText),
                   unpackRgb(wLight.badgeFill), 4.5);
    CHECK_CONTRAST("11c. Widget calendar badge text on badge fill (dark)", unpackRgb(wDark.badgeText),
                   unpackRgb(wDark.badgeFill), 4.5);
    CHECK_CONTRAST("12a. Widget textTertiary (dark)",
                   compositeOver(wDark.textTertiary, wDark.textTertiaryAlpha, kWidgetDarkBg), kWidgetDarkBg, 4.5);
    CHECK_CONTRAST("12b. Widget textTertiary (light)", unpackRgb(wLight.textTertiary), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("13. Widget sliderTrack (dark)", unpackRgb(wDark.sliderTrack), kWidgetDarkBg, 3.0);
    CHECK_CONTRAST("14. Widget sliderTrack (light)", unpackRgb(wLight.sliderTrack), kWidgetLightBg, 3.0);
    CHECK_CONTRAST("14b. Widget trackBg (dark)", compositeOver(wDark.trackBg, wDark.trackBgAlpha, kWidgetDarkBg),
                   kWidgetDarkBg, 3.0);
    CHECK_CONTRAST("14c. Widget trackBg (light)", compositeOver(wLight.trackBg, wLight.trackBgAlpha, kWidgetLightBg),
                   kWidgetLightBg, 3.0);

    // 2b. Desktop Widgets M3E themes (m3eLight / m3eDark) parsing, tonal tokens & WCAG 2.2 AA
    CHECK(parseWidgetTheme("solidDark", false) == WidgetTheme::SolidDark, "parseWidgetTheme solidDark");
    CHECK(parseWidgetTheme("solidLight", true) == WidgetTheme::SolidLight, "parseWidgetTheme solidLight");
    CHECK(parseWidgetTheme("m3eLight", true) == WidgetTheme::M3eLight, "parseWidgetTheme m3eLight");
    CHECK(parseWidgetTheme("m3eDark", false) == WidgetTheme::M3eDark, "parseWidgetTheme m3eDark");
    CHECK(parseWidgetTheme(L"m3eLight", true) == WidgetTheme::M3eLight, "parseWidgetTheme wide m3eLight");
    CHECK(parseWidgetTheme(L"m3eDark", false) == WidgetTheme::M3eDark, "parseWidgetTheme wide m3eDark");
    CHECK(parseWidgetTheme("lumen", true) == WidgetTheme::SolidDark, "legacy lumen falls back to SolidDark");
    CHECK(parseWidgetTheme("acrylic", false) == WidgetTheme::SolidLight, "legacy acrylic falls back to SolidLight");
    CHECK(!isM3eWidgetTheme(WidgetTheme::SolidDark) && !isM3eWidgetTheme(WidgetTheme::SolidLight),
          "legacy themes are not M3E");
    CHECK(isM3eWidgetTheme(WidgetTheme::M3eLight) && isM3eWidgetTheme(WidgetTheme::M3eDark),
          "M3E themes flagged as M3E");
    CHECK(widgetThemeKey(WidgetTheme::M3eLight) == "m3eLight" && widgetThemeKey(WidgetTheme::M3eDark) == "m3eDark",
          "widgetThemeKey round-trip");

    // Non-regression: WidgetTheme::SolidDark / SolidLight match legacy widgetTokens(bool, ...) exactly
    const auto wSolidDark = widgetTokens(WidgetTheme::SolidDark, 1.0f, normalHc);
    const auto wSolidLight = widgetTokens(WidgetTheme::SolidLight, 1.0f, normalHc);
    CHECK(!wSolidDark.m3e && wSolidDark.outerRadius == 24.0f && wSolidDark.cardBg == wDark.cardBg &&
              wSolidDark.blue == wDark.blue,
          "SolidDark preserves legacy tokens verbatim");
    CHECK(!wSolidLight.m3e && wSolidLight.outerRadius == 24.0f && wSolidLight.cardBg == wLight.cardBg &&
              wSolidLight.blue == wLight.blue,
          "SolidLight preserves legacy tokens verbatim");

    const auto wM3eLight = widgetTokens(WidgetTheme::M3eLight, 1.0f, normalHc);
    const auto wM3eDark = widgetTokens(WidgetTheme::M3eDark, 1.0f, normalHc);
    CHECK(wM3eLight.m3e && wM3eLight.light && wM3eLight.outerRadius == 28.0f, "m3eLight flags and 28px radius");
    CHECK(wM3eLight.canvasBg == 0xf9f9ffu && wM3eLight.cardBg == 0xffffffu && wM3eLight.surfaceContainer == 0xf1f3fcu &&
              wM3eLight.primaryContainer == 0xdde1ffu && wM3eLight.accent == 0x2b59ffu,
          "m3eLight tonal palette matches Stitch spec");
    CHECK(wM3eDark.m3e && !wM3eDark.light && wM3eDark.outerRadius == 28.0f, "m3eDark flags and 28px radius");
    CHECK(wM3eDark.canvasBg == 0x121318u && wM3eDark.cardBg == 0x1b1d24u && wM3eDark.surfaceContainer == 0x252833u &&
              wM3eDark.primaryContainer == 0x283566u && wM3eDark.accent == 0x6e8bffu &&
              wM3eDark.accentSolid == 0x2b59ffu,
          "m3eDark tonal palette matches Stitch spec");

    const RgbF kM3eLightCard = unpackRgb(wM3eLight.cardBg);
    const RgbF kM3eLightSub = unpackRgb(wM3eLight.surfaceContainer);
    const RgbF kM3eLightPri = unpackRgb(wM3eLight.primaryContainer);
    CHECK_CONTRAST("14d. M3E Light textPrimary on card", unpackRgb(wM3eLight.textPrimary), kM3eLightCard, 4.5);
    CHECK_CONTRAST("14e. M3E Light textSecondary on card", unpackRgb(wM3eLight.textSecondary), kM3eLightCard, 4.5);
    CHECK_CONTRAST("14f. M3E Light textTertiary on card", unpackRgb(wM3eLight.textTertiary), kM3eLightCard, 4.5);
    CHECK_CONTRAST("14g. M3E Light accent on card", unpackRgb(wM3eLight.accent), kM3eLightCard, 4.5);
    CHECK_CONTRAST("14h. M3E Light accent on surfaceContainer", unpackRgb(wM3eLight.accent), kM3eLightSub, 4.5);
    CHECK_CONTRAST("14i. M3E Light onPrimaryContainer", unpackRgb(wM3eLight.onPrimaryContainer), kM3eLightPri, 4.5);
    CHECK_CONTRAST("14j. M3E Light onAccent on accentSolid", unpackRgb(wM3eLight.onAccent),
                   unpackRgb(wM3eLight.accentSolid), 4.5);
    CHECK_CONTRAST("14k. M3E Light trackBg on card", unpackRgb(wM3eLight.trackBg), kM3eLightCard, 3.0);

    const RgbF kM3eDarkCard = unpackRgb(wM3eDark.cardBg);
    const RgbF kM3eDarkSub = unpackRgb(wM3eDark.surfaceContainer);
    const RgbF kM3eDarkPri = unpackRgb(wM3eDark.primaryContainer);
    CHECK_CONTRAST("14l. M3E Dark textPrimary on card", unpackRgb(wM3eDark.textPrimary), kM3eDarkCard, 4.5);
    CHECK_CONTRAST("14m. M3E Dark textSecondary on card", unpackRgb(wM3eDark.textSecondary), kM3eDarkCard, 4.5);
    CHECK_CONTRAST("14n. M3E Dark textTertiary on card", unpackRgb(wM3eDark.textTertiary), kM3eDarkCard, 4.5);
    CHECK_CONTRAST("14o. M3E Dark accent on card", unpackRgb(wM3eDark.accent), kM3eDarkCard, 4.5);
    CHECK_CONTRAST("14p. M3E Dark accent on surfaceContainer", unpackRgb(wM3eDark.accent), kM3eDarkSub, 4.5);
    CHECK_CONTRAST("14q. M3E Dark onPrimaryContainer", unpackRgb(wM3eDark.onPrimaryContainer), kM3eDarkPri, 4.5);
    CHECK_CONTRAST("14r. M3E Dark onAccent on accentSolid", unpackRgb(wM3eDark.onAccent),
                   unpackRgb(wM3eDark.accentSolid), 4.5);
    CHECK_CONTRAST("14s. M3E Dark trackBg on card", unpackRgb(wM3eDark.trackBg), kM3eDarkCard, 3.0);

    // -------------------------------------------------------------------------
    // 3. Consent Dialog surface tokens (consent.cpp)
    // -------------------------------------------------------------------------
    const auto cLight = consentTokens(true, normalHc);
    const auto cDark = consentTokens(false, normalHc);
    CHECK_CONTRAST("15a. Consent light subtitle", compositeOver(cLight.muted, cLight.mutedAlpha, unpackRgb(cLight.bg)),
                   unpackRgb(cLight.bg), 4.5);
    CHECK_CONTRAST("15b. Consent dark subtitle", compositeOver(cDark.muted, cDark.mutedAlpha, unpackRgb(cDark.bg)),
                   unpackRgb(cDark.bg), 4.5);
    CHECK_CONTRAST("16a. Consent light reached-bottom status", unpackRgb(cLight.statusReady), unpackRgb(cLight.bg),
                   4.5);
    CHECK_CONTRAST("16b. Consent dark reached-bottom status", unpackRgb(cDark.statusReady), unpackRgb(cDark.bg), 4.5);
    CHECK_CONTRAST("17a. Consent Accept button normal", unpackRgb(cLight.acceptText), unpackRgb(cLight.acceptBg), 4.5);
    CHECK_CONTRAST("17b. Consent Accept button hover", unpackRgb(cLight.acceptText), unpackRgb(cLight.acceptHoverBg),
                   4.5);

    // -------------------------------------------------------------------------
    // 4. Updater surface tokens (updater_app.cpp)
    // -------------------------------------------------------------------------
    const auto upd = updaterTokens(normalHc);
    const RgbF kUpdaterBot = unpackRgb(0x232630u);
    CHECK_CONTRAST("18a. Updater progress bar unfilled track",
                   compositeOver(upd.trackUnfilled, upd.trackUnfilledAlpha, kUpdaterBot), kUpdaterBot, 3.0);
    CHECK_CONTRAST("18b. Updater muted footer text", compositeOver(upd.muted, upd.mutedAlpha, kUpdaterBot), kUpdaterBot,
                   4.5);

    // -------------------------------------------------------------------------
    // 5. Windows High Contrast overrides across all four surfaces
    // -------------------------------------------------------------------------
    HighContrastPalette hcBlack{};
    hcBlack.active = true;
    hcBlack.windowBg = 0x000000u;
    hcBlack.windowText = 0xffffffu;
    hcBlack.highlightBg = 0x1aebffu;
    hcBlack.highlightText = 0x000000u;
    hcBlack.buttonBg = 0x000000u;
    hcBlack.buttonText = 0xffffffu;
    hcBlack.disabledText = 0x3ff23fu;
    hcBlack.border = 0xffffffu;

    const auto hcIsland = islandTokens(hcBlack);
    CHECK(hcIsland.highContrast, "Island adopts High Contrast");
    CHECK(hcIsland.surfaceBg == hcBlack.windowBg && hcIsland.textPrimary == hcBlack.windowText,
          "Island maps surfaceBg/textPrimary to GetSysColor");
    CHECK(hcIsland.primaryBtnBg == hcBlack.highlightBg && hcIsland.primaryBtnText == hcBlack.highlightText,
          "Island maps primary button to highlight colors");
    CHECK(hcIsland.trackUnfilledAlpha == 1.0f && hcIsland.surfaceBorderAlpha == 1.0f,
          "Island disables translucency in High Contrast");
    CHECK(hcIsland.accentAmber == hcBlack.highlightBg && hcIsland.accentSky == hcBlack.highlightBg &&
              hcIsland.accentMint == hcBlack.highlightBg && hcIsland.accentLilac == hcBlack.highlightBg &&
              hcIsland.quotaHour == hcBlack.highlightBg && hcIsland.quotaWeek == hcBlack.highlightBg &&
              hcIsland.accentMuted == hcBlack.windowText && hcIsland.quotaFallbackText == hcBlack.windowText,
          "Island maps activity & quota accents to High Contrast system colors");
    const auto hcIslandLight = islandTokens(hcBlack, true);
    CHECK(hcIslandLight.highContrast && hcIslandLight.accentAmber == hcBlack.highlightBg &&
              hcIslandLight.quotaHour == hcBlack.highlightBg && hcIslandLight.quotaWeek == hcBlack.highlightBg,
          "Island High Contrast overrides light mode accents");

    const auto hcWidget = widgetTokens(true, 0.35f, hcBlack);
    CHECK(hcWidget.highContrast && hcWidget.cardAlpha == 1.0f, "Widget disables translucency in High Contrast");
    CHECK(hcWidget.cardBg == hcBlack.windowBg && hcWidget.textPrimary == hcBlack.windowText,
          "Widget maps cardBg/textPrimary to GetSysColor");
    CHECK(hcWidget.badgeFill == hcBlack.highlightBg && hcWidget.badgeText == hcBlack.highlightText,
          "Widget maps badge to highlight colors");
    const auto hcWidgetM3e = widgetTokens(WidgetTheme::M3eLight, 0.45f, hcBlack);
    CHECK(hcWidgetM3e.highContrast && hcWidgetM3e.m3e && hcWidgetM3e.outerRadius == 28.0f &&
              hcWidgetM3e.cardAlpha == 1.0f && hcWidgetM3e.cardBg == hcBlack.windowBg &&
              hcWidgetM3e.textPrimary == hcBlack.windowText,
          "M3E Widget adopts High Contrast while retaining 28px outer radius");

    const auto hcConsent = consentTokens(true, hcBlack);
    CHECK(hcConsent.highContrast && hcConsent.bg == hcBlack.windowBg && hcConsent.fg == hcBlack.windowText,
          "Consent maps bg/fg to GetSysColor");
    CHECK(hcConsent.acceptBg == hcBlack.highlightBg && hcConsent.acceptText == hcBlack.highlightText,
          "Consent maps Accept button to highlight colors");

    const auto hcUpdater = updaterTokens(hcBlack);
    CHECK(hcUpdater.highContrast && hcUpdater.cardBg == hcBlack.windowBg && hcUpdater.title == hcBlack.windowText,
          "Updater maps cardBg/title to GetSysColor");
    CHECK(hcUpdater.trackUnfilledAlpha == 1.0f && hcUpdater.borderAlpha == 1.0f,
          "Updater disables translucency in High Contrast");

    // Verify cachedHighContrast() and refreshHighContrastCache() stay consistent without throwing.
    const auto refreshedHc = refreshHighContrastCache();
    const auto cachedHc = cachedHighContrast();
    CHECK(refreshedHc == cachedHc, "cachedHighContrast returns the refreshed HighContrastPalette");

    if (g_failures > 0) {
        std::fprintf(stderr, "accessible_palette_test FAILED with %d error(s)\n", g_failures);
        return 1;
    }
    std::printf("accessible_palette_test PASSED (all 18 WCAG 2.2 AA pairs + High Contrast overrides verified)\n");
    return 0;
}
