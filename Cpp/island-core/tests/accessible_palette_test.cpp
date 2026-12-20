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

    // 2d. Apple HIG classic widget metrics (solidDark / solidLight): 16pt/11pt margins, concentric radii, >=11pt floor
    CHECK(AppleWidgetMetrics::kOuterRadius == 24.0f, "Apple HIG outer radius is 24pt");
    CHECK(AppleWidgetMetrics::kStandardPadding == 16.0f && AppleWidgetMetrics::kCompactPadding == 11.0f,
          "Apple HIG standard 16pt and compact 11pt margins");
    CHECK(AppleWidgetMetrics::kMinInnerRadius == 4.0f && AppleWidgetMetrics::kMinFontSize == 11.0f,
          "Apple HIG 4pt inner radius floor and 11pt minimum font size");
    CHECK(AppleWidgetMetrics::concentricRadius(11.0f) == 13.0f, "Concentric radius at 11pt compact padding is 13pt");
    CHECK(AppleWidgetMetrics::concentricRadius(16.0f) == 8.0f, "Concentric radius at 16pt standard padding is 8pt");
    CHECK(AppleWidgetMetrics::concentricRadius(22.0f) == 4.0f && AppleWidgetMetrics::concentricRadius(30.0f) == 4.0f,
          "Concentric radius clamps safely at 4pt floor");
    CHECK(AppleWidgetMetrics::clampFontSize(7.0f) == 11.0f && AppleWidgetMetrics::clampFontSize(10.5f) == 11.0f &&
              AppleWidgetMetrics::clampFontSize(15.0f) == 15.0f,
          "clampFontSize enforces >= 11pt legibility floor");
    CHECK(AppleWidgetMetrics::displayStyle("clock") == WidgetDisplayStyle::Fill &&
              AppleWidgetMetrics::displayStyle("weather") == WidgetDisplayStyle::Fill &&
              AppleWidgetMetrics::displayStyle("quickDock") == WidgetDisplayStyle::Cell &&
              AppleWidgetMetrics::displayStyle("music") == WidgetDisplayStyle::Cell &&
              AppleWidgetMetrics::displayStyle("todos") == WidgetDisplayStyle::Content &&
              AppleWidgetMetrics::displayStyle("quote") == WidgetDisplayStyle::Content,
          "Display styles (fill / cell / content) match widget semantics");
    CHECK(AppleWidgetMetrics::semanticCategory("weather") == WidgetSemanticCategory::Display &&
              AppleWidgetMetrics::semanticCategory("waterGoal") == WidgetSemanticCategory::Counter &&
              AppleWidgetMetrics::semanticCategory("habitTracker") == WidgetSemanticCategory::Counter &&
              AppleWidgetMetrics::semanticCategory("pomodoro") == WidgetSemanticCategory::Counter &&
              AppleWidgetMetrics::semanticCategory("system") == WidgetSemanticCategory::Dashboard &&
              AppleWidgetMetrics::semanticCategory("aiQuota") == WidgetSemanticCategory::Dashboard,
          "Semantic categories (Display / Counter / Dashboard) match widget roles");

    const RgbF kWidgetDarkSub = unpackRgb(wDark.surfaceContainer);
    const RgbF kWidgetLightSub = unpackRgb(wLight.surfaceContainer);
    CHECK_CONTRAST("14z1. Classic Dark textPrimary on surfaceContainer", unpackRgb(wDark.textPrimary), kWidgetDarkSub,
                   4.5);
    CHECK_CONTRAST("14z2. Classic Dark textSecondary on surfaceContainer",
                   compositeOver(wDark.textSecondary, wDark.textSecondaryAlpha, kWidgetDarkSub), kWidgetDarkSub, 4.5);
    CHECK_CONTRAST("14z3. Classic Dark textTertiary on surfaceContainer",
                   compositeOver(wDark.textTertiary, wDark.textTertiaryAlpha, kWidgetDarkSub), kWidgetDarkSub, 4.5);
    CHECK_CONTRAST("14z4. Classic Dark accent on surfaceContainer", unpackRgb(wDark.accent), kWidgetDarkSub, 4.5);
    CHECK_CONTRAST("14z5. Classic Light textPrimary on surfaceContainer", unpackRgb(wLight.textPrimary),
                   kWidgetLightSub, 4.5);
    CHECK_CONTRAST("14z6. Classic Light textSecondary on surfaceContainer", unpackRgb(wLight.textSecondary),
                   kWidgetLightSub, 4.5);
    CHECK_CONTRAST("14z7. Classic Light textTertiary on surfaceContainer", unpackRgb(wLight.textTertiary),
                   kWidgetLightSub, 4.5);
    CHECK_CONTRAST("14z8. Classic Light accent on surfaceContainer", unpackRgb(wLight.accent), kWidgetLightSub, 4.5);
    CHECK_CONTRAST("14z9. Classic Light purple on card", unpackRgb(wLight.purple), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("14z10. Classic Light orange on card", unpackRgb(wLight.orange), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("14z11. Classic Light amber on card", unpackRgb(wLight.amber), kWidgetLightBg, 4.5);
    CHECK_CONTRAST("14z12. Classic Dark purple on card", unpackRgb(wDark.purple), kWidgetDarkBg, 4.5);
    CHECK_CONTRAST("14z13. Classic Dark orange on card", unpackRgb(wDark.orange), kWidgetDarkBg, 4.5);
    CHECK_CONTRAST("14z14. Classic Dark amber on card", unpackRgb(wDark.amber), kWidgetDarkBg, 4.5);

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

    if (g_failures > 0) {
        std::fprintf(stderr, "accessible_palette_test FAILED with %d error(s)\n", g_failures);
        return 1;
    }
    std::printf("accessible_palette_test PASSED (all 18 WCAG 2.2 AA pairs + High Contrast overrides verified)\n");
    return 0;
}
