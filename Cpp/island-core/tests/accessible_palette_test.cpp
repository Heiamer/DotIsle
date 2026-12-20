// WCAG 2.2 AA contrast and Windows High Contrast unit tests for DotIsle C++23 shared palette tokens.
#include "accessible_palette.h"
#include "classic_widget_layout.h"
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

    // 2b. Desktop Widgets ColorOS 17 themes (couiLight / couiDark) parsing, legacy m3e fallback, tokens & WCAG 2.2 AA
    CHECK(parseWidgetTheme("solidDark", false) == WidgetTheme::SolidDark, "parseWidgetTheme solidDark");
    CHECK(parseWidgetTheme("solidLight", true) == WidgetTheme::SolidLight, "parseWidgetTheme solidLight");
    CHECK(parseWidgetTheme("couiLight", true) == WidgetTheme::CouiLight, "parseWidgetTheme couiLight");
    CHECK(parseWidgetTheme("couiDark", false) == WidgetTheme::CouiDark, "parseWidgetTheme couiDark");
    CHECK(parseWidgetTheme(L"couiLight", true) == WidgetTheme::CouiLight, "parseWidgetTheme wide couiLight");
    CHECK(parseWidgetTheme(L"couiDark", false) == WidgetTheme::CouiDark, "parseWidgetTheme wide couiDark");
    // Backward compatibility: legacy m3eLight / m3eDark map seamlessly to CouiLight / CouiDark
    CHECK(parseWidgetTheme("m3eLight", true) == WidgetTheme::CouiLight, "legacy m3eLight maps to CouiLight");
    CHECK(parseWidgetTheme("m3eDark", false) == WidgetTheme::CouiDark, "legacy m3eDark maps to CouiDark");
    CHECK(parseWidgetTheme(L"m3eLight", true) == WidgetTheme::CouiLight, "legacy wide m3eLight maps to CouiLight");
    CHECK(parseWidgetTheme(L"m3eDark", false) == WidgetTheme::CouiDark, "legacy wide m3eDark maps to CouiDark");
    CHECK(parseWidgetTheme("lumen", true) == WidgetTheme::SolidDark, "legacy lumen falls back to SolidDark");
    CHECK(parseWidgetTheme("acrylic", false) == WidgetTheme::SolidLight, "legacy acrylic falls back to SolidLight");
    CHECK(!isCouiWidgetTheme(WidgetTheme::SolidDark) && !isCouiWidgetTheme(WidgetTheme::SolidLight),
          "legacy themes are not COUI");
    CHECK(isCouiWidgetTheme(WidgetTheme::CouiLight) && isCouiWidgetTheme(WidgetTheme::CouiDark),
          "COUI themes flagged as COUI");
    CHECK(widgetThemeKey(WidgetTheme::CouiLight) == "couiLight" && widgetThemeKey(WidgetTheme::CouiDark) == "couiDark",
          "widgetThemeKey round-trip");

    // Non-regression: WidgetTheme::SolidDark / SolidLight match legacy widgetTokens(bool, ...) exactly
    const auto wSolidDark = widgetTokens(WidgetTheme::SolidDark, 1.0f, normalHc);
    const auto wSolidLight = widgetTokens(WidgetTheme::SolidLight, 1.0f, normalHc);
    CHECK(!wSolidDark.coui && wSolidDark.outerRadius == 24.0f && wSolidDark.cardBg == wDark.cardBg &&
              wSolidDark.blue == wDark.blue,
          "SolidDark preserves legacy tokens verbatim");
    CHECK(!wSolidLight.coui && wSolidLight.outerRadius == 24.0f && wSolidLight.cardBg == wLight.cardBg &&
              wSolidLight.blue == wLight.blue,
          "SolidLight preserves legacy tokens verbatim");

    const auto wCouiLight = widgetTokens(WidgetTheme::CouiLight, 1.0f, normalHc);
    const auto wCouiDark = widgetTokens(WidgetTheme::CouiDark, 1.0f, normalHc);
    CHECK(wCouiLight.coui && wCouiLight.light && wCouiLight.outerRadius == 20.0f, "couiLight flags and 20px radius");
    CHECK(wCouiLight.canvasBg == 0xf0f1f3u && wCouiLight.cardBg == 0xffffffu &&
              wCouiLight.surfaceContainer == 0xf0f1f3u && wCouiLight.primaryContainer == 0xeaf3ffu &&
              wCouiLight.accent == 0x0066dbu && wCouiLight.sliderTrack == 0xe5e6eau &&
              wCouiLight.sliderFill == 0x007affu && wCouiLight.border == 0x000000u &&
              std::fabs(wCouiLight.borderAlpha - 20.0f / 255.0f) < 1e-4f,
          "couiLight palette, 1px #14000000 border, and COUI 17 capsule slider match spec");
    CHECK(wCouiDark.coui && !wCouiDark.light && wCouiDark.outerRadius == 20.0f, "couiDark flags and 20px radius");
    CHECK(wCouiDark.canvasBg == 0x000000u && wCouiDark.cardBg == 0x1c1c1eu && wCouiDark.surfaceContainer == 0x242426u &&
              wCouiDark.primaryContainer == 0x091a2eu && wCouiDark.accent == 0x1a8cffu &&
              wCouiDark.accentSolid == 0x0a84ffu && wCouiDark.sliderTrack == 0x2c2c2eu &&
              wCouiDark.sliderFill == 0x1a8cffu && wCouiDark.border == 0xffffffu &&
              wCouiDark.borderAlpha >= 30.0f / 255.0f && wCouiDark.borderAlpha <= 36.0f / 255.0f,
          "couiDark AMOLED palette, subtle #1E-#24FFFFFF border, and COUI 17 capsule slider match spec");

    const RgbF kCouiLightCard = unpackRgb(wCouiLight.cardBg);
    const RgbF kCouiLightSub = unpackRgb(wCouiLight.surfaceContainer);
    const RgbF kCouiLightPri = unpackRgb(wCouiLight.primaryContainer);
    CHECK_CONTRAST("14d. COUI Light textPrimary on card", unpackRgb(wCouiLight.textPrimary), kCouiLightCard, 4.5);
    CHECK_CONTRAST("14e. COUI Light textSecondary on card", unpackRgb(wCouiLight.textSecondary), kCouiLightCard, 4.5);
    CHECK_CONTRAST("14f. COUI Light textTertiary on card", unpackRgb(wCouiLight.textTertiary), kCouiLightCard, 4.5);
    CHECK_CONTRAST("14g. COUI Light accent on card", unpackRgb(wCouiLight.accent), kCouiLightCard, 4.5);
    CHECK_CONTRAST("14h. COUI Light accent on surfaceContainer", unpackRgb(wCouiLight.accent), kCouiLightSub, 4.5);
    CHECK_CONTRAST("14i. COUI Light onPrimaryContainer", unpackRgb(wCouiLight.onPrimaryContainer), kCouiLightPri, 4.5);
    CHECK_CONTRAST("14j. COUI Light onAccent on accentSolid", unpackRgb(wCouiLight.onAccent),
                   unpackRgb(wCouiLight.accentSolid), 4.5);
    CHECK_CONTRAST("14k. COUI Light trackBg on card", unpackRgb(wCouiLight.trackBg), kCouiLightCard, 3.0);
    CHECK_CONTRAST("14k2. COUI Light sliderFill on sliderTrack", unpackRgb(wCouiLight.sliderFill),
                   unpackRgb(wCouiLight.sliderTrack), 3.0);

    const RgbF kCouiDarkCard = unpackRgb(wCouiDark.cardBg);
    const RgbF kCouiDarkSub = unpackRgb(wCouiDark.surfaceContainer);
    const RgbF kCouiDarkPri = unpackRgb(wCouiDark.primaryContainer);
    CHECK_CONTRAST("14l. COUI Dark textPrimary on card", unpackRgb(wCouiDark.textPrimary), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14m. COUI Dark textSecondary on card", unpackRgb(wCouiDark.textSecondary), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14n. COUI Dark textTertiary on card", unpackRgb(wCouiDark.textTertiary), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14o. COUI Dark accent on card", unpackRgb(wCouiDark.accent), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14p. COUI Dark accent on surfaceContainer", unpackRgb(wCouiDark.accent), kCouiDarkSub, 4.5);
    CHECK_CONTRAST("14q. COUI Dark onPrimaryContainer", unpackRgb(wCouiDark.onPrimaryContainer), kCouiDarkPri, 4.5);
    CHECK_CONTRAST("14r. COUI Dark onAccent on accentSolid", unpackRgb(wCouiDark.onAccent),
                   unpackRgb(wCouiDark.accentSolid), 4.5);
    CHECK_CONTRAST("14s. COUI Dark trackBg on card", unpackRgb(wCouiDark.trackBg), kCouiDarkCard, 3.0);
    CHECK_CONTRAST("14s2. COUI Dark sliderFill on sliderTrack", unpackRgb(wCouiDark.sliderFill),
                   unpackRgb(wCouiDark.sliderTrack), 3.0);

    // 2c. COUI 17 structural metrics, inset divider rules, and sub-surface WCAG 2.2 AA contrast
    CHECK(CouiWidgetMetrics::kOuterRadius == 20.0f && CouiWidgetMetrics::kInnerRadius == 14.0f,
          "COUI concentric radii (20px outer / 14px inner)");
    CHECK(CouiWidgetMetrics::kDividerInset == 16.0f && CouiWidgetMetrics::kDividerThickness == 1.0f,
          "COUI list divider 16px inset and 1px thickness");
    CHECK(CouiWidgetMetrics::kProgressHeight == 18.0f, "COUI 17 18px thick capsule progress bar");
    CHECK(!CouiWidgetMetrics::shouldDrawListDivider(0, 4), "COUI divider never drawn before first row");
    CHECK(CouiWidgetMetrics::shouldDrawListDivider(1, 4) && CouiWidgetMetrics::shouldDrawListDivider(3, 4),
          "COUI divider drawn between interior rows");
    CHECK(!CouiWidgetMetrics::shouldDrawListDivider(4, 4) && !CouiWidgetMetrics::shouldDrawListDivider(0, 1),
          "COUI divider never drawn after last row or in single-row list");
    const auto spanOk = CouiWidgetMetrics::listDividerSpan(16.0f, 324.0f);
    CHECK(spanOk.valid() && spanOk.x0 == 32.0f && spanOk.x1 == 308.0f, "COUI divider span insets 16px on both edges");
    const auto spanNarrow = CouiWidgetMetrics::listDividerSpan(0.0f, 28.0f);
    CHECK(!spanNarrow.valid(), "COUI divider span safely suppresses when container <= 32px");
    const auto statCols = CouiWidgetMetrics::wideStatRowColumns(180.0f, 324.0f);
    CHECK(statCols.valid(), "COUI wide stat row columns are valid on 4x2 card");
    CHECK(statCols.labelLeft == 196.0f && statCols.labelRight == 240.0f && statCols.valueLeft == 248.0f &&
              statCols.valueRight == 308.0f,
          "COUI wide stat row columns align cleanly with 16px inset and 8px gap");
    CHECK(statCols.gap() >= CouiWidgetMetrics::kStatRowColumnGap && statCols.labelRight < statCols.valueLeft,
          "COUI wide stat row label and value columns never overlap");
    const auto statColsNarrow = CouiWidgetMetrics::wideStatRowColumns(0.0f, 36.0f);
    CHECK(!statColsNarrow.valid(), "COUI wide stat row columns safely suppress on degenerate container");
    CHECK(wCouiLight.divider == 0x000000u && std::fabs(wCouiLight.dividerAlpha - 20.0f / 255.0f) < 1e-4f,
          "couiLight divider uses #14000000");
    CHECK(wCouiDark.divider == 0xffffffu && std::fabs(wCouiDark.dividerAlpha - 36.0f / 255.0f) < 1e-4f,
          "couiDark divider uses #24FFFFFF");
    CHECK(wCouiDark.textTertiary == 0x8c8c8cu, "couiDark restrained subtitle uses #8C8C8C");
    CHECK_CONTRAST("14t. COUI Light textPrimary on surfaceContainer", unpackRgb(wCouiLight.textPrimary), kCouiLightSub,
                   4.5);
    CHECK_CONTRAST("14u. COUI Light textSecondary on surfaceContainer", unpackRgb(wCouiLight.textSecondary),
                   kCouiLightSub, 4.5);
    CHECK_CONTRAST("14v. COUI Light textTertiary on surfaceContainer", unpackRgb(wCouiLight.textTertiary),
                   kCouiLightSub, 4.5);
    CHECK_CONTRAST("14w. COUI Dark textPrimary on surfaceContainer", unpackRgb(wCouiDark.textPrimary), kCouiDarkSub,
                   4.5);
    CHECK_CONTRAST("14x. COUI Dark textSecondary on surfaceContainer", unpackRgb(wCouiDark.textSecondary), kCouiDarkSub,
                   4.5);
    CHECK_CONTRAST("14y. COUI Dark textTertiary on surfaceContainer", unpackRgb(wCouiDark.textTertiary), kCouiDarkSub,
                   4.5);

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
    const auto hcWidgetCoui = widgetTokens(WidgetTheme::CouiLight, 0.45f, hcBlack);
    CHECK(hcWidgetCoui.highContrast && hcWidgetCoui.coui && hcWidgetCoui.outerRadius == 20.0f &&
              hcWidgetCoui.cardAlpha == 1.0f && hcWidgetCoui.cardBg == hcBlack.windowBg &&
              hcWidgetCoui.textPrimary == hcBlack.windowText,
          "COUI Widget adopts High Contrast while retaining 20px outer radius");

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

    // -------------------------------------------------------------------------
    // 6. Classic Desktop Widgets (solidLight / solidDark) Surdeddd/agent-widgets
    //    & macOS WidgetKit structural metrics, WCAG 2.2 AA, and hit-zone geometry
    // -------------------------------------------------------------------------
    using namespace island::classic_widget;
    const RgbF kSolidLightSub = unpackRgb(wSolidLight.surfaceContainer);
    const RgbF kSolidDarkSub = unpackRgb(wSolidDark.surfaceContainer);
    CHECK(wSolidLight.cardBg == 0xffffffu && wSolidLight.surfaceContainer == 0xf2f4f7u,
          "solidLight matte cardBg and surfaceContainer tokens");
    CHECK(wSolidDark.cardBg == 0x1c1d21u && wSolidDark.surfaceContainer == 0x24262cu,
          "solidDark obsidian matte cardBg and surfaceContainer tokens");
    CHECK_CONTRAST("19a. solidLight textPrimary on surfaceContainer", unpackRgb(wSolidLight.textPrimary),
                   kSolidLightSub, 4.5);
    CHECK_CONTRAST("19b. solidLight textSecondary on surfaceContainer", unpackRgb(wSolidLight.textSecondary),
                   kSolidLightSub, 4.5);
    CHECK_CONTRAST("19c. solidLight textTertiary on surfaceContainer", unpackRgb(wSolidLight.textTertiary),
                   kSolidLightSub, 4.5);
    CHECK_CONTRAST("19d. solidDark textPrimary on surfaceContainer", unpackRgb(wSolidDark.textPrimary), kSolidDarkSub,
                   4.5);
    CHECK_CONTRAST("19e. solidDark textSecondary on surfaceContainer",
                   compositeOver(wSolidDark.textSecondary, wSolidDark.textSecondaryAlpha, kSolidDarkSub), kSolidDarkSub,
                   4.5);
    CHECK_CONTRAST("19f. solidDark textTertiary on surfaceContainer",
                   compositeOver(wSolidDark.textTertiary, wSolidDark.textTertiaryAlpha, kSolidDarkSub), kSolidDarkSub,
                   4.5);

    // ClassicWidgetMetrics structural invariants
    CHECK(ClassicWidgetMetrics::kOuterRadius == 24.0f, "Classic outer radius is 24px");
    CHECK(ClassicWidgetMetrics::kMinFontPt >= 11.0f, "Classic minimum font floor >= 11pt");
    CHECK(ClassicWidgetMetrics::clampFontPt(9.0f) == 11.0f && ClassicWidgetMetrics::clampFontPt(14.0f) == 14.0f,
          "Classic clampFontPt enforces 11pt floor");
    CHECK(ClassicWidgetMetrics::innerRadius(24.0f, 14.0f) == 10.0f &&
              ClassicWidgetMetrics::innerRadius(24.0f, 16.0f) == 8.0f &&
              ClassicWidgetMetrics::innerRadius(24.0f, 18.0f) == 6.0f &&
              ClassicWidgetMetrics::innerRadius(24.0f, 22.0f) == 4.0f,
          "Classic concentric innerRadius = max(4, outer - inset)");
    CHECK(ClassicWidgetMetrics::kMaxVoidSmall <= 0.40f && ClassicWidgetMetrics::kMaxVoidMedium <= 0.30f &&
              ClassicWidgetMetrics::kMaxVoidLarge <= 0.25f,
          "Classic UNDERFILLED void ceilings (40% / 30% / 25%)");
    CHECK(ClassicWidgetMetrics::cardPadding(164.0f, 164.0f) == 14.0f &&
              ClassicWidgetMetrics::cardPadding(340.0f, 164.0f) == 16.0f &&
              ClassicWidgetMetrics::cardPadding(340.0f, 340.0f) == 18.0f,
          "Classic card padding scales by size family (14 / 16 / 18)");

    // 2x2 Small single-line pill fit check (Pomodoro / Focus / Hydration / Habit / Dropzone in zh-CN & en-US)
    const RectF smallFocusNoTimer = focusToggleRect(164.0f, 164.0f, false);
    const RectF smallFocusActive = focusToggleRect(164.0f, 164.0f, true);
    const RectF smallFocusReset = focusResetRect(164.0f, 164.0f, true);
    CHECK(smallFocusNoTimer.insideBounds(164.0f, 164.0f), "2x2 focus toggle (idle) inside bounds");
    CHECK(smallFocusActive.insideBounds(164.0f, 164.0f) && smallFocusReset.insideBounds(164.0f, 164.0f),
          "2x2 focus toggle + reset (active) inside bounds");
    CHECK(!smallFocusActive.overlaps(smallFocusReset), "2x2 focus toggle and reset never overlap");
    CHECK(ClassicWidgetMetrics::singleLinePillFits(2, 0, 11.5f, smallFocusActive.width),
          "2x2 focus active pill fits zh-CN '暂停' on 1 line");
    CHECK(ClassicWidgetMetrics::singleLinePillFits(0, 6, 11.5f, smallFocusActive.width),
          "2x2 focus active pill fits en-US 'Resume' on 1 line");
    CHECK(ClassicWidgetMetrics::singleLinePillFits(4, 0, 11.5f, smallFocusNoTimer.width),
          "2x2 focus idle pill fits zh-CN '开始专注' on 1 line");
    CHECK(ClassicWidgetMetrics::singleLinePillFits(0, 11, 11.5f, smallFocusNoTimer.width),
          "2x2 focus idle pill fits en-US 'Start Focus' on 1 line");

    // 4x2 Medium focus toggle + reset
    const RectF medFocusActive = focusToggleRect(340.0f, 164.0f, true);
    const RectF medFocusReset = focusResetRect(340.0f, 164.0f, true);
    CHECK(medFocusActive.insideBounds(340.0f, 164.0f) && medFocusReset.insideBounds(340.0f, 164.0f),
          "4x2 focus toggle + reset inside bounds");
    CHECK(!medFocusActive.overlaps(medFocusReset), "4x2 focus toggle and reset never overlap");

    // Music transport buttons across 2x2, 4x2, 4x4
    CHECK(musicControlRect(164.0f, 164.0f, 1).insideBounds(164.0f, 164.0f) &&
              !musicControlRect(164.0f, 164.0f, 0).valid(),
          "2x2 music exposes centered play/pause button only");
    for (const auto& [mw, mh] : {std::pair{340.0f, 164.0f}, std::pair{340.0f, 340.0f}}) {
        const RectF m0 = musicControlRect(mw, mh, 0);
        const RectF m1 = musicControlRect(mw, mh, 1);
        const RectF m2 = musicControlRect(mw, mh, 2);
        CHECK(m0.insideBounds(mw, mh) && m1.insideBounds(mw, mh) && m2.insideBounds(mw, mh),
              "music transport buttons inside bounds");
        CHECK(!m0.overlaps(m1) && !m1.overlaps(m2) && !m0.overlaps(m2), "music transport buttons never overlap");
    }

    // WhiteNoise, WaterGoal, Hydration, HabitTracker, Launcher interactive targets
    for (const auto& [cw, ch] : {std::pair{164.0f, 164.0f}, std::pair{340.0f, 164.0f}}) {
        CHECK(whiteNoiseToggleRect(cw, ch).insideBounds(cw, ch), "whiteNoise toggle inside bounds");
        CHECK(waterActionRect(cw, ch).insideBounds(cw, ch), "hydration action inside bounds");
        CHECK(waterGoalActionRect(cw, ch).insideBounds(cw, ch), "waterGoal action inside bounds");
        CHECK(habitCheckInRect(cw, ch).insideBounds(cw, ch), "habitTracker check-in inside bounds");
        CHECK(launcherActionRect(cw, ch).insideBounds(cw, ch), "launcher action inside bounds");
        // QuickDock / Shortcuts 4 tiles non-overlapping and inside bounds
        RectF tiles[4];
        for (int i = 0; i < 4; ++i) {
            tiles[i] = quickTileRect(cw, ch, i);
            CHECK(tiles[i].insideBounds(cw, ch), "quickTile inside bounds");
            for (int j = 0; j < i; ++j)
                CHECK(!tiles[i].overlaps(tiles[j]), "quickTiles never overlap");
        }
        // Dropzone hit areas
        const RectF dzMode = dropzoneModePillRect(cw, ch);
        const RectF dzStage = dropzoneStageAreaRect(cw, ch);
        CHECK(dzMode.insideBounds(cw, ch) && dzStage.insideBounds(cw, ch), "dropzone mode & stage inside bounds");
        CHECK(!dzMode.overlaps(dzStage), "dropzone mode pill does not overlap stage area");
        if (cw >= 240.0f) {
            const RectF r0 = dropzoneRowRect(cw, ch, 0);
            const RectF r1 = dropzoneRowRect(cw, ch, 1);
            CHECK(r0.insideBounds(cw, ch) && r1.insideBounds(cw, ch), "4x2 dropzone rows inside bounds");
            CHECK(!r0.overlaps(r1) && !r0.overlaps(dzStage) && !r1.overlaps(dzMode),
                  "4x2 dropzone rows never overlap stage or mode pill");
        }
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "accessible_palette_test FAILED with %d error(s)\n", g_failures);
        return 1;
    }
    std::printf("accessible_palette_test PASSED (all 18 WCAG 2.2 AA pairs + High Contrast overrides verified)\n");
    return 0;
}
