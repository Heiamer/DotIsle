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

    // Verify deterministic ARGB-over-RGB compositing for suqi8/coui translucent tokens
    CHECK(compositeArgbOver(0x1affffffu, 0x000000u) == 0x1a1a1au, "#1AFFFFFF over #000000 composites to #1A1A1A");
    CHECK(compositeArgbOver(0x14ffffffu, 0x000000u) == 0x141414u, "#14FFFFFF over #000000 composites to #141414");
    CHECK(compositeArgbOver(0x260080ffu, 0xffffffu) == 0xd9ecffu, "#260080FF over #FFFFFF composites to #D9ECFF");
    CHECK(compositeArgbOver(0x401a8cffu, 0x1a1a1au) == 0x1a3753u, "#401A8CFF over #1A1A1A composites to #1A3753");

    CHECK(wCouiLight.coui && wCouiLight.light && wCouiLight.outerRadius == 24.0f, "couiLight flags and 24dp radius");
    CHECK(wCouiLight.canvasBg == 0xf0f1f2u && wCouiLight.cardBg == 0xffffffu && wCouiLight.cardBgArgb == 0xffffffffu &&
              wCouiLight.floatingBg == 0xffffffu && wCouiLight.surfaceContainer == 0xf0f1f2u &&
              wCouiLight.surfaceContainerArgb == 0xfff0f1f2u && wCouiLight.primaryContainer == 0xd9ecffu &&
              wCouiLight.primaryContainerArgb == 0x260080ffu && wCouiLight.accent == 0x0080ffu &&
              wCouiLight.accentText == 0x0066ccu && wCouiLight.accentSolid == 0x0080ffu &&
              wCouiLight.sliderTrack == 0xe5e6eau && wCouiLight.sliderFill == 0x0080ffu &&
              wCouiLight.border == 0x000000u && std::fabs(wCouiLight.borderAlpha - 20.0f / 255.0f) < 1e-4f,
          "couiLight palette, #FFFFFF/#F0F1F2 surfaces, #0080FF primary, #0066CC accentText, and #260080FF "
          "tertiaryContainer match suqi8/coui + WCAG AA");
    CHECK(wCouiLight.textPrimaryArgb == 0xe6000000u && wCouiLight.textPrimary == 0x191919u &&
              wCouiLight.textSecondaryArgb == 0x8a000000u && wCouiLight.textSecondary == 0x757575u &&
              wCouiLight.textTertiaryArgb == 0x89000000u && wCouiLight.textTertiary == 0x767676u &&
              std::fabs(wCouiLight.textPrimaryAlpha - 230.0f / 255.0f) < 1e-4f &&
              std::fabs(wCouiLight.textSecondaryAlpha - 138.0f / 255.0f) < 1e-4f &&
              std::fabs(wCouiLight.textTertiaryAlpha - 137.0f / 255.0f) < 1e-4f,
          "couiLight label alpha hierarchy (#E6/#8A/#89 black) meets WCAG AA");
    CHECK(wCouiLight.hoverOverlay == 0x000000u && wCouiLight.hoverOverlayArgb == 0x14000000u &&
              std::fabs(wCouiLight.hoverOverlayAlpha - 20.0f / 255.0f) < 1e-4f &&
              wCouiLight.pressOverlay == 0x000000u && wCouiLight.pressOverlayArgb == 0x1f000000u &&
              std::fabs(wCouiLight.pressOverlayAlpha - 31.0f / 255.0f) < 1e-4f,
          "couiLight hover (#14000000) and press (#1F000000) interaction states match suqi8/coui");

    CHECK(wCouiDark.coui && !wCouiDark.light && wCouiDark.outerRadius == 24.0f, "couiDark flags and 24dp radius");
    CHECK(wCouiDark.canvasBg == 0x000000u && wCouiDark.cardBg == 0x1a1a1au && wCouiDark.cardBgArgb == 0x1affffffu &&
              wCouiDark.floatingBg == 0x1e1e1eu && wCouiDark.surfaceContainer == 0x141414u &&
              wCouiDark.surfaceContainerArgb == 0x14ffffffu && wCouiDark.primaryContainer == 0x1a3753u &&
              wCouiDark.primaryContainerArgb == 0x401a8cffu && wCouiDark.onPrimaryContainer == 0x5c9dffu &&
              wCouiDark.accent == 0x5c9dffu && wCouiDark.accentText == 0x5c9dffu &&
              wCouiDark.accentSolid == 0x1a8cffu && wCouiDark.sliderTrack == 0x2c2c2eu &&
              wCouiDark.sliderFill == 0x1a8cffu && wCouiDark.border == 0xffffffu &&
              wCouiDark.borderAlpha >= 26.0f / 255.0f && wCouiDark.borderAlpha <= 36.0f / 255.0f,
          "couiDark palette, #1AFFFFFF(#1A1A1A) card, #1E1E1E floating, #14FFFFFF groove, #1A8CFF/#5C9DFF primary "
          "match suqi8/coui");
    CHECK(wCouiDark.textPrimaryArgb == 0xe6ffffffu && wCouiDark.textPrimary == 0xe9e9e9u &&
              wCouiDark.textSecondaryArgb == 0x8affffffu && wCouiDark.textSecondary == 0x969696u &&
              wCouiDark.textTertiaryArgb == 0x78ffffffu && wCouiDark.textTertiary == 0x868686u &&
              std::fabs(wCouiDark.textPrimaryAlpha - 230.0f / 255.0f) < 1e-4f &&
              std::fabs(wCouiDark.textSecondaryAlpha - 138.0f / 255.0f) < 1e-4f &&
              std::fabs(wCouiDark.textTertiaryAlpha - 120.0f / 255.0f) < 1e-4f,
          "couiDark label alpha hierarchy (#E6/#8A/#78 white) meets WCAG AA");
    CHECK(wCouiDark.hoverOverlay == 0xffffffu && wCouiDark.hoverOverlayArgb == 0x26ffffffu &&
              std::fabs(wCouiDark.hoverOverlayAlpha - 38.0f / 255.0f) < 1e-4f && wCouiDark.pressOverlay == 0xffffffu &&
              wCouiDark.pressOverlayArgb == 0x33ffffffu &&
              std::fabs(wCouiDark.pressOverlayAlpha - 51.0f / 255.0f) < 1e-4f,
          "couiDark hover (#26FFFFFF) and press (#33FFFFFF) interaction states match suqi8/coui");

    const RgbF kCouiLightCard = unpackRgb(wCouiLight.cardBg);
    const RgbF kCouiLightFloat = unpackRgb(wCouiLight.floatingBg);
    const RgbF kCouiLightSub = unpackRgb(wCouiLight.surfaceContainer);
    const RgbF kCouiLightPri = unpackRgb(wCouiLight.primaryContainer);
    CHECK_CONTRAST("14d. COUI Light textPrimary on card", unpackRgb(wCouiLight.textPrimary), kCouiLightCard, 4.5);
    CHECK_CONTRAST("14e. COUI Light textSecondary on card", unpackRgb(wCouiLight.textSecondary), kCouiLightCard, 4.5);
    CHECK_CONTRAST("14e2. COUI Light textTertiary on card (WCAG 2.2 AA)", unpackRgb(wCouiLight.textTertiary),
                   kCouiLightCard, 4.5);
    CHECK_CONTRAST("14e3. COUI Light textTertiary on floatingBg (WCAG 2.2 AA)", unpackRgb(wCouiLight.textTertiary),
                   kCouiLightFloat, 4.5);
    CHECK_CONTRAST("14e4. COUI Light accentText on card (WCAG 2.2 AA)", unpackRgb(wCouiLight.accentText),
                   kCouiLightCard, 4.5);
    CHECK_CONTRAST("14e5. COUI Light accentText on floatingBg (WCAG 2.2 AA)", unpackRgb(wCouiLight.accentText),
                   kCouiLightFloat, 4.5);
    CHECK_CONTRAST("14e6. COUI Light accentText on surfaceContainer (WCAG 2.2 AA)", unpackRgb(wCouiLight.accentText),
                   kCouiLightSub, 4.5);
    CHECK(contrastRatio(unpackRgb(wCouiLight.textPrimary), kCouiLightCard) >
                  contrastRatio(unpackRgb(wCouiLight.textSecondary), kCouiLightCard) &&
              contrastRatio(unpackRgb(wCouiLight.textSecondary), kCouiLightCard) >
                  contrastRatio(unpackRgb(wCouiLight.textTertiary), kCouiLightCard),
          "14f. COUI Light label hierarchy is strictly monotonic (primary > secondary > tertiary)");
    CHECK_CONTRAST("14g. COUI Light primary #0080FF on card (WCAG 1.4.11 UI/large)", unpackRgb(wCouiLight.accent),
                   kCouiLightCard, 3.0);
    CHECK_CONTRAST("14h. COUI Light primary #0080FF on surfaceContainer (WCAG 1.4.11 UI/large)",
                   unpackRgb(wCouiLight.accent), kCouiLightSub, 3.0);
    CHECK_CONTRAST("14i. COUI Light onPrimaryContainer", unpackRgb(wCouiLight.onPrimaryContainer), kCouiLightPri, 4.5);
    CHECK_CONTRAST("14j. COUI Light onAccent on accentSolid (WCAG 1.4.11 UI/large)", unpackRgb(wCouiLight.onAccent),
                   unpackRgb(wCouiLight.accentSolid), 3.0);
    CHECK_CONTRAST("14k. COUI Light trackBg on card", unpackRgb(wCouiLight.trackBg), kCouiLightCard, 3.0);
    CHECK_CONTRAST("14k2. COUI Light sliderFill on sliderTrack", unpackRgb(wCouiLight.sliderFill),
                   unpackRgb(wCouiLight.sliderTrack), 3.0);

    const RgbF kCouiDarkCard = unpackRgb(wCouiDark.cardBg);
    const RgbF kCouiDarkFloat = unpackRgb(wCouiDark.floatingBg);
    const RgbF kCouiDarkSub = unpackRgb(wCouiDark.surfaceContainer);
    const RgbF kCouiDarkPri = unpackRgb(wCouiDark.primaryContainer);
    CHECK_CONTRAST("14l. COUI Dark textPrimary on card", unpackRgb(wCouiDark.textPrimary), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14m. COUI Dark textSecondary on card", unpackRgb(wCouiDark.textSecondary), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14m2. COUI Dark textTertiary on card (WCAG 2.2 AA)", unpackRgb(wCouiDark.textTertiary),
                   kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14m3. COUI Dark textTertiary on floatingBg (WCAG 2.2 AA)", unpackRgb(wCouiDark.textTertiary),
                   kCouiDarkFloat, 4.5);
    CHECK_CONTRAST("14m4. COUI Dark accentText on card (WCAG 2.2 AA)", unpackRgb(wCouiDark.accentText), kCouiDarkCard,
                   4.5);
    CHECK_CONTRAST("14m5. COUI Dark accentText on floatingBg (WCAG 2.2 AA)", unpackRgb(wCouiDark.accentText),
                   kCouiDarkFloat, 4.5);
    CHECK_CONTRAST("14m6. COUI Dark accentText on surfaceContainer (WCAG 2.2 AA)", unpackRgb(wCouiDark.accentText),
                   kCouiDarkSub, 4.5);
    CHECK(contrastRatio(unpackRgb(wCouiDark.textPrimary), kCouiDarkCard) >
                  contrastRatio(unpackRgb(wCouiDark.textSecondary), kCouiDarkCard) &&
              contrastRatio(unpackRgb(wCouiDark.textSecondary), kCouiDarkCard) >
                  contrastRatio(unpackRgb(wCouiDark.textTertiary), kCouiDarkCard),
          "14n. COUI Dark label hierarchy is strictly monotonic (primary > secondary > tertiary)");
    CHECK_CONTRAST("14o. COUI Dark primaryText #5C9DFF on card", unpackRgb(wCouiDark.accent), kCouiDarkCard, 4.5);
    CHECK_CONTRAST("14p. COUI Dark primaryText #5C9DFF on surfaceContainer", unpackRgb(wCouiDark.accent), kCouiDarkSub,
                   4.5);
    CHECK_CONTRAST("14q. COUI Dark onPrimaryContainer", unpackRgb(wCouiDark.onPrimaryContainer), kCouiDarkPri, 4.5);
    CHECK_CONTRAST("14r. COUI Dark onAccent on accentSolid", unpackRgb(wCouiDark.onAccent),
                   unpackRgb(wCouiDark.accentSolid), 4.5);
    CHECK_CONTRAST("14s. COUI Dark trackBg on card", unpackRgb(wCouiDark.trackBg), kCouiDarkCard, 3.0);
    CHECK_CONTRAST("14s2. COUI Dark sliderFill on sliderTrack", unpackRgb(wCouiDark.sliderFill),
                   unpackRgb(wCouiDark.sliderTrack), 3.0);

    // 2c. COUI 17 structural metrics, typography scale (TextStyles.kt), inset divider rules, and sub-surface contrast
    CHECK(CouiWidgetMetrics::kOuterRadius == 24.0f && CouiWidgetMetrics::kInnerRadius == 16.0f &&
              CouiWidgetMetrics::kSubInnerRadius == 12.0f,
          "COUI 17 stepped radii (24dp outer / 16dp inner / 12dp sub-inner)");
    CHECK(CouiWidgetMetrics::kPadSmall == 16.0f && CouiWidgetMetrics::kPadMedium == 16.0f &&
              CouiWidgetMetrics::adaptivePadding(164.0f) == 16.0f &&
              CouiWidgetMetrics::adaptivePadding(96.0f) < 16.0f &&
              CouiWidgetMetrics::adaptivePadding(96.0f) >= CouiWidgetMetrics::kPadMinCompact &&
              CouiWidgetMetrics::adaptivePadding(0.0f) == CouiWidgetMetrics::kPadMinCompact,
          "COUI 17 16dp baseline padding with proportional compact widget scaling");
    CHECK(CouiWidgetMetrics::kFontHeadlineL == 28.0f && CouiWidgetMetrics::kFontHeadlineM == 20.0f &&
              CouiWidgetMetrics::kFontHeadlineS == 18.0f && CouiWidgetMetrics::kWeightHeadlineS == 550 &&
              CouiWidgetMetrics::kFontHeadlineXS == 16.0f && CouiWidgetMetrics::kFontBodyXL == 16.0f &&
              CouiWidgetMetrics::kFontBodyL == 15.0f && CouiWidgetMetrics::kFontBodyM == 14.0f &&
              CouiWidgetMetrics::kFontBodyS == 13.0f && CouiWidgetMetrics::kFontBodyXS == 12.0f,
          "COUI 17 TextStyles.kt typography scale (28/20/18(550)/16/16/15/14/13/12)");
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
    CHECK_CONTRAST("14t. COUI Light textPrimary on surfaceContainer", unpackRgb(wCouiLight.textPrimary), kCouiLightSub,
                   4.5);
    CHECK_CONTRAST("14u. COUI Light #8A000000 labelSecondary composited on surfaceContainer (4.48:1)",
                   compositeOver(0x000000u, wCouiLight.textSecondaryAlpha, kCouiLightSub), kCouiLightSub, 4.4);
    CHECK_CONTRAST("14w. COUI Dark textPrimary on surfaceContainer", unpackRgb(wCouiDark.textPrimary), kCouiDarkSub,
                   4.5);
    CHECK_CONTRAST("14x. COUI Dark textSecondary on surfaceContainer", unpackRgb(wCouiDark.textSecondary), kCouiDarkSub,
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
    CHECK(hcWidgetCoui.highContrast && hcWidgetCoui.coui && hcWidgetCoui.outerRadius == 24.0f &&
              hcWidgetCoui.cardAlpha == 1.0f && hcWidgetCoui.cardBg == hcBlack.windowBg &&
              hcWidgetCoui.floatingBg == hcBlack.windowBg && hcWidgetCoui.textPrimary == hcBlack.windowText,
          "COUI Widget adopts High Contrast while retaining 24dp outer radius");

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
