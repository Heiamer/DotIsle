#include "startup_signature.h"

#include "a11y_policy.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <set>
#include <vector>

using namespace island::startup;

static int g_failures = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

static bool near(double a, double b, double eps = 1e-4) {
    return std::abs(a - b) <= eps;
}

int main() {
    // 1. 4-beat timeline phases, boundaries, morph easing, and clean fade-out
    {
        const auto t0 = evaluateTimeline(0.0);
        CHECK(t0.phase == Phase::Decode, "t=0.0 is Decode");
        CHECK(near(t0.lockStep, 0.0), "t=0.0 lockStep=0");
        CHECK(near(t0.morph, 0.0), "t=0.0 morph=0");
        CHECK(near(t0.globalAlpha, 1.0), "t=0.0 globalAlpha=1");
        CHECK(near(t0.glyphAlpha, 1.0), "t=0.0 glyphAlpha=1");
        CHECK(near(t0.vectorAlpha, 0.0), "t=0.0 vectorAlpha=0");
        CHECK(!t0.finished, "t=0.0 not finished");

        const auto tDecodeMid = evaluateTimeline(0.20);
        CHECK(tDecodeMid.phase == Phase::Decode, "t=0.20 is Decode");
        CHECK(near(tDecodeMid.lockStep, 0.5), "t=0.20 lockStep=0.5");
        CHECK(near(tDecodeMid.morph, 0.0), "t=0.20 morph=0");

        const auto tHoldStart = evaluateTimeline(0.40);
        CHECK(tHoldStart.phase == Phase::GlyphHold, "t=0.40 enters GlyphHold");
        CHECK(near(tHoldStart.lockStep, 1.0), "t=0.40 lockStep=1");
        CHECK(near(tHoldStart.morph, 0.0), "t=0.40 morph=0");
        CHECK(near(tHoldStart.glyphAlpha, 1.0), "t=0.40 glyphAlpha=1");
        CHECK(near(tHoldStart.vectorAlpha, 0.0), "t=0.40 vectorAlpha=0");

        const auto tHoldMid = evaluateTimeline(0.46);
        CHECK(tHoldMid.phase == Phase::GlyphHold, "t=0.46 stays in GlyphHold");
        CHECK(near(tHoldMid.glyphAlpha, 1.0), "t=0.46 glyphAlpha=1");

        const auto tMorphStart = evaluateTimeline(0.53);
        CHECK(tMorphStart.phase == Phase::Morph, "t=0.53 enters Morph");
        CHECK(near(tMorphStart.morph, 0.0), "t=0.53 morph=0");

        const auto tMorphMid = evaluateTimeline(0.635);
        CHECK(tMorphMid.phase == Phase::Morph, "t=0.635 is Morph midpoint");
        CHECK(near(tMorphMid.morph, 0.5, 1e-3), "t=0.635 easeInOutCubic(0.5)=0.5");
        CHECK(near(tMorphMid.glyphAlpha, 0.5, 1e-3), "t=0.635 glyphAlpha=0.5");
        CHECK(near(tMorphMid.vectorAlpha, 0.5, 1e-3), "t=0.635 vectorAlpha=0.5");

        const auto tVecHold = evaluateTimeline(0.74);
        CHECK(tVecHold.phase == Phase::VectorHold, "t=0.74 enters VectorHold");
        CHECK(near(tVecHold.morph, 1.0), "t=0.74 morph=1");
        CHECK(near(tVecHold.glyphAlpha, 0.0), "t=0.74 glyphAlpha=0");
        CHECK(near(tVecHold.vectorAlpha, 1.0), "t=0.74 vectorAlpha=1");

        const auto tFadeMid = evaluateTimeline(0.92);
        CHECK(tFadeMid.phase == Phase::FadeOut, "t=0.92 is FadeOut");
        CHECK(near(tFadeMid.exitStep, 0.5, 1e-3), "t=0.92 exitStep=0.5");
        CHECK(near(tFadeMid.globalAlpha, 0.5, 1e-3), "t=0.92 globalAlpha=0.5");
        CHECK(near(tFadeMid.vectorAlpha, 0.5, 1e-3), "t=0.92 vectorAlpha=0.5");

        const auto tEnd = evaluateTimeline(1.0);
        CHECK(tEnd.phase == Phase::Finished, "t=1.0 is Finished");
        CHECK(near(tEnd.globalAlpha, 0.0), "t=1.0 globalAlpha=0");
        CHECK(near(tEnd.vectorAlpha, 0.0), "t=1.0 vectorAlpha=0");
        CHECK(tEnd.finished, "t=1.0 finished=true");

        const auto tOver = evaluateTimeline(1.5);
        CHECK(tOver.finished && near(tOver.t, 1.0), "t>1 clamps cleanly to 1.0");

        const auto tNan = evaluateTimeline(std::numeric_limits<double>::quiet_NaN());
        CHECK(near(tNan.t, 0.0) && !tNan.finished, "NaN clamps to 0.0");
    }

    // 2. Deterministic hashCell(c, r) in [0, 1) and reproducible
    {
        std::set<int> buckets;
        for (int r = 0; r < 20; ++r) {
            for (int c = 0; c < 30; ++c) {
                const double h1 = hashCell(c, r);
                const double h2 = hashCell(c, r);
                CHECK(h1 == h2, "hashCell is deterministic");
                CHECK(h1 >= 0.0 && h1 < 1.0, "hashCell lies in [0, 1)");
                buckets.insert(static_cast<int>(h1 * 10.0));
            }
        }
        CHECK(buckets.size() == 10, "hashCell distributes across all 10 deciles");
    }

    // 3. computeTargetRect 1:1 alignment, exact aspect ratio, and centering
    {
        const float aspect = kWordmarkViewBox.w / kWordmarkViewBox.h;

        // Prototype stage 780x440: drawW = min(780*0.62, 460) = 460
        const TargetRect rStage = computeTargetRect(780.0f, 440.0f);
        CHECK(near(rStage.w, 460.0, 1e-3), "780x440 drawW matches 460 DIP");
        CHECK(near(rStage.w / rStage.h, aspect, 1e-3), "780x440 preserves exact SVG viewBox aspect");
        CHECK(near(rStage.x + rStage.w * 0.5f, 390.0, 1e-3), "780x440 horizontally centered");
        CHECK(near(rStage.y + rStage.h * 0.5f, 220.0, 1e-3), "780x440 vertically centered");
        // Verify viewBox origin maps to (rStage.x, rStage.y)
        CHECK(near(kWordmarkViewBox.x * rStage.scale + rStage.tx, rStage.x, 1e-3), "viewBox.x aligns to rect.x");
        CHECK(near(kWordmarkViewBox.y * rStage.scale + rStage.ty, rStage.y, 1e-3), "viewBox.y aligns to rect.y");

        // Fullscreen 1920x1080
        const TargetRect rFull = computeTargetRect(1920.0f, 1080.0f);
        CHECK(rFull.w <= 1920.0f * 0.62f + 1e-3f, "1920x1080 drawW <= 62% width");
        CHECK(rFull.h <= 1080.0f * 0.66f + 1e-3f, "1920x1080 drawH <= 66% height");
        CHECK(near(rFull.w / rFull.h, aspect, 1e-3), "1920x1080 preserves aspect ratio");
        CHECK(near(rFull.x + rFull.w * 0.5f, 960.0, 1e-3), "1920x1080 horizontally centered");
        CHECK(near(rFull.y + rFull.h * 0.5f, 540.0, 1e-3), "1920x1080 vertically centered");

        // Short ultrawide viewport clamps by height <= 0.66 * h
        const TargetRect rShort = computeTargetRect(1200.0f, 200.0f);
        CHECK(rShort.h <= 200.0f * 0.66f + 1e-3f, "short viewport clamps drawH <= 66% height");
        CHECK(near(rShort.w / rShort.h, aspect, 1e-3), "short viewport preserves aspect ratio");
    }

    // 4. Verbatim 7-path Rossela SVG parsing + 5-point supersampled mask verification
    {
        const auto& rawPaths = wordmarkSvgPaths();
        CHECK(rawPaths.size() == 7, "exact 7 Rossela SVG paths embedded");

        const auto parsed = parseWordmarkGeometry();
        CHECK(parsed.size() == 7, "all 7 Rossela paths parsed");
        for (size_t i = 0; i < parsed.size(); ++i) {
            CHECK(!parsed[i].subpaths.empty(), "each Rossela path has at least 1 subpath");
            CHECK(!parsed[i].subpaths[0].segments.empty(), "each subpath has curve/line segments");
            CHECK(parsed[i].subpaths[0].closed, "each Rossela outline subpath is closed");
        }
        // Letter 'i' (index 3) has 2 closed subpaths (stem + dot)
        CHECK(parsed[3].subpaths.size() == 2, "letter 'i' path has 2 subpaths (stem and dot)");

        const int w = 780;
        const int h = 440;
        const TargetRect target = computeTargetRect(static_cast<float>(w), static_cast<float>(h));
        const GridMetrics grid = computeGridMetrics(static_cast<float>(w), static_cast<float>(h));
        CHECK(grid.cell == 6.0f, "780x440 uses 6 DIP cell size");

        const auto alphaMask = rasterizeWordmarkMask(w, h, target);
        CHECK(alphaMask.size() == static_cast<size_t>(w) * static_cast<size_t>(h), "mask buffer dimensions match");

        const auto cells = buildCellGridFromAlphaMask(grid, alphaMask.data(), w, h);
        CHECK(cells.size() == static_cast<size_t>(grid.cols * grid.rows), "cell grid count matches cols*rows");

        int insideCount = 0;
        int insideInTargetRect = 0;
        int outsideTargetRectInside = 0;
        for (const auto& cell : cells) {
            if (cell.inside) {
                ++insideCount;
                const bool inBox = cell.cx >= target.x - grid.cell && cell.cx <= target.x + target.w + grid.cell &&
                                   cell.cy >= target.y - grid.cell && cell.cy <= target.y + target.h + grid.cell;
                if (inBox)
                    ++insideInTargetRect;
                else
                    ++outsideTargetRectInside;
            }
        }
        const double hitRate = static_cast<double>(insideCount) / static_cast<double>(cells.size());
        CHECK(insideCount > 200, "Rossela wordmark hits substantial number of cells (>200)");
        CHECK(hitRate > 0.03 && hitRate < 0.35, "Rossela wordmark hit rate is within realistic cursive stroke bounds");
        CHECK(outsideTargetRectInside == 0, "all inside cells stay strictly within targetRect bounds (1:1 alignment)");
        CHECK(insideInTargetRect == insideCount, "100% of inside cells lie inside targetRect");

        // Verify glyph-hold phase has zero scrambling and deterministic locked rendering
        const TimelineState hold = evaluateTimeline(0.46);
        int blockLocked = 0;
        int glyphLocked = 0;
        for (const auto& cell : cells) {
            const CellRenderOp opBlock = evaluateCell(cell, hold, LockStyle::Block);
            const CellRenderOp opGlyph = evaluateCell(cell, hold, LockStyle::Glyph);
            if (cell.inside) {
                CHECK(opBlock.drawBlock && opBlock.color == CellColorSlot::Logo, "Block mode draws Logo solid square");
                CHECK(!opGlyph.drawBlock && opGlyph.color == CellColorSlot::Logo, "Glyph mode draws Logo monochrome");
                CHECK(opGlyph.glyphIdx == 4 || opGlyph.glyphIdx == 5 || opGlyph.glyphIdx == 8,
                      "Glyph mode only uses '#', 'D', '■'");
                ++blockLocked;
                ++glyphLocked;
            } else {
                CHECK(!opBlock.drawBlock && opBlock.color == CellColorSlot::BgGlyph, "Outside cell uses BgGlyph");
            }
        }
        CHECK(blockLocked == insideCount && glyphLocked == insideCount, "All inside cells locked in GlyphHold");

        // Verify 5-point supersampling threshold (> 0.32): 1/5 (0.20) is false, 2/5 (0.40) is true
        std::vector<uint8_t> synth(20 * 20, 0u);
        synth[10 * 20 + 10] = 255u; // center only -> 1/5 = 0.20 <= 0.32
        CHECK(!sampleMask5PointAlpha(synth.data(), 20, 20, 10.0f, 10.0f, 6.0f), "1/5 point (0.20) is outside");
        synth[8 * 20 + 8] = 255u; // center + top-left -> 2/5 = 0.40 > 0.32
        CHECK(sampleMask5PointAlpha(synth.data(), 20, 20, 10.0f, 10.0f, 6.0f), "2/5 points (0.40) is inside");
    }

    // 5. Color tokens & theme resolution (Dark / Light / Accent + 3 AccentPresets)
    {
        const auto dark = resolvePalette(ThemeMode::Auto, AccentPreset::ElectricBlue, true);
        CHECK(dark.resolvedTheme == ThemeMode::Dark, "Auto + systemDark=true resolves to Dark");
        CHECK(near(dark.bg.r, 0x11 / 255.0, 1e-3) && near(dark.bg.g, 0x12 / 255.0, 1e-3) &&
                  near(dark.bg.b, 0x14 / 255.0, 1e-3),
              "Dark bg is #111214");
        CHECK(near(dark.logo.r, 0xF7 / 255.0, 1e-3) && near(dark.logo.b, 0xF8 / 255.0, 1e-3), "Dark logo is #F7F7F8");
        CHECK(near(dark.bgGlyph.a, 0.22, 1e-3), "Dark bgGlyph alpha is 0.22");
        CHECK(near(dark.accent.b, 1.0, 1e-3) && near(dark.accent.r, 0.0, 1e-3), "ElectricBlue accent is #0066FF");

        const auto light = resolvePalette(ThemeMode::Auto, AccentPreset::ElectricBlue, false);
        CHECK(light.resolvedTheme == ThemeMode::Light, "Auto + systemDark=false resolves to Light");
        CHECK(near(light.bg.r, 0xF4 / 255.0, 1e-3) && near(light.bg.b, 0xF7 / 255.0, 1e-3), "Light bg is #F4F5F7");
        CHECK(near(light.logo.r, 0x19 / 255.0, 1e-3), "Light logo is #191919");
        CHECK(near(light.bgGlyph.a, 0.20, 1e-3), "Light bgGlyph alpha is 0.20");

        const auto accentOrange = resolvePalette(ThemeMode::Accent, AccentPreset::SignalOrange, true);
        CHECK(accentOrange.resolvedTheme == ThemeMode::Accent, "Accent mode preserved");
        CHECK(accentOrange.bg == accentOrange.accent, "Accent mode bg equals accent color");
        CHECK(near(accentOrange.logo.r, 1.0) && near(accentOrange.logo.g, 1.0) && near(accentOrange.logo.b, 1.0),
              "Accent mode logo is #FFFFFF");
        CHECK(near(accentOrange.bgGlyph.a, 0.48, 1e-3), "SignalOrange bgGlyph alpha is 0.48");

        const auto accentGreen = resolvePalette(ThemeMode::Accent, AccentPreset::MossGreen, false);
        CHECK(near(accentGreen.bg.g, 0xA3 / 255.0, 1e-3), "MossGreen accent is #16A34A");
        CHECK(near(accentGreen.bgGlyph.a, 0.48, 1e-3), "MossGreen bgGlyph alpha is 0.48");
    }

    // 6. Settings JSON parsing (defaults, backward compatibility, overrides)
    {
        const auto emptyCfg = parseStartupConfigJson("");
        CHECK(emptyCfg.enabled, "empty JSON defaults enabled=true");
        CHECK(emptyCfg.themeMode == ThemeMode::Auto, "empty JSON defaults themeMode=Auto");
        CHECK(emptyCfg.lockStyle == LockStyle::Block, "empty JSON defaults lockStyle=Block");
        CHECK(emptyCfg.accentPreset == AccentPreset::ElectricBlue, "empty JSON defaults ElectricBlue");

        const auto legacyCfg = parseStartupConfigJson(R"({"SettingsTheme":"Light","StartupSignatureEnabled":false})");
        CHECK(!legacyCfg.enabled, "legacy StartupSignatureEnabled=false respected");
        CHECK(legacyCfg.themeMode == ThemeMode::Light, "SettingsTheme=Light inherited when no override");

        const auto fullCfg = parseStartupConfigJson(
            R"({"StartupAnimationEnabled":true,"StartupSignatureTheme":"Accent","StartupSignatureStyle":"Glyph","StartupSignatureAccent":"Orange","Animation":true,"ReduceMotionEnabled":false})");
        CHECK(fullCfg.enabled, "StartupAnimationEnabled=true parsed");
        CHECK(fullCfg.themeMode == ThemeMode::Accent, "StartupSignatureTheme=Accent parsed");
        CHECK(fullCfg.lockStyle == LockStyle::Glyph, "StartupSignatureStyle=Glyph parsed");
        CHECK(fullCfg.accentPreset == AccentPreset::SignalOrange, "StartupSignatureAccent=Orange parsed");
    }

    // 7. Motion policy uses a11y::isAppMotionAllowed (not killed by SPI_GETCLIENTAREAANIMATION)
    {
        island::a11y::setSystemClientAreaAnimationForTest(false);
        StartupSignatureConfig cfg{};
        CHECK(isStartupMotionAllowed(cfg), "app motion remains allowed even when SPI_GETCLIENTAREAANIMATION is false");

        cfg.reduceMotionEnabled = true;
        CHECK(!isStartupMotionAllowed(cfg), "ReduceMotionEnabled=true disables startup motion");

        cfg.reduceMotionEnabled = false;
        cfg.animationEnabled = false;
        CHECK(!isStartupMotionAllowed(cfg), "Animation=false disables startup motion");

        cfg.animationEnabled = true;
        cfg.persistentReducedMotion = true;
        CHECK(!isStartupMotionAllowed(cfg), "persistent.reduced_motion=true disables startup motion");
        island::a11y::setSystemClientAreaAnimationForTest(true);
    }

    // 8. Lifecycle state machine: launch guards, single-trigger, completion, skip & destroy
    {
        StartupSignatureConfig cfg{};
        LaunchContext normal{};

        // Bypass checks
        {
            StartupSignatureController c;
            LaunchContext warm = normal;
            warm.warmLaunch = true;
            CHECK(!c.shouldTrigger(warm, cfg), "--warm never triggers startup signature");

            LaunchContext testPipe = normal;
            testPipe.isTestPipe = true;
            CHECK(!c.shouldTrigger(testPipe, cfg), "test pipe never triggers startup signature");

            LaunchContext standalone = normal;
            standalone.standalone = true;
            CHECK(!c.shouldTrigger(standalone, cfg), "standalone POC never triggers startup signature");

            LaunchContext envSkip = normal;
            envSkip.skipEnvSet = true;
            CHECK(!c.shouldTrigger(envSkip, cfg), "DOTISLE_SKIP_STARTUP=1 bypasses startup signature");
        }

        // Normal play -> complete -> destroy -> no re-trigger
        {
            StartupSignatureController c;
            CHECK(c.start(1000, normal, cfg), "normal launch starts playback");
            CHECK(c.active(), "controller active while playing");
            CHECK(!c.shouldDestroy(), "not marked for destroy at start");

            const auto mid = c.tick(1700); // +700ms -> t = 0.50 (GlyphHold)
            CHECK(mid.phase == Phase::GlyphHold, "+700ms is GlyphHold");
            CHECK(c.active(), "still active at +700ms");

            const auto end = c.tick(2400); // +1400ms -> t = 1.0 (Finished)
            CHECK(end.finished, "+1400ms finishes animation");
            CHECK(!c.active(), "no longer active upon completion");
            CHECK(c.shouldDestroy(), "requests immediate destroy upon completion");

            c.markDestroyed();
            CHECK(c.state() == LifecycleState::Destroyed, "state transitions to Destroyed");
            CHECK(!c.shouldDestroy(), "shouldDestroy false after markDestroyed");
            CHECK(!c.start(5000, normal, cfg), "never re-triggers in the same process");
        }

        // Immediate user skip (Esc / click) -> destroy
        {
            StartupSignatureController c;
            CHECK(c.start(2000, normal, cfg), "starts playback");
            c.tick(2300);
            c.skip();
            CHECK(c.state() == LifecycleState::Skipped, "skip() transitions to Skipped");
            CHECK(!c.active(), "inactive after skip");
            CHECK(c.shouldDestroy(), "shouldDestroy true after skip");
            c.markDestroyed();
            CHECK(c.state() == LifecycleState::Destroyed, "Destroyed after skip cleanup");
        }

        // Clock rollback guard prevents stalled overlay
        {
            StartupSignatureController c;
            CHECK(c.start(5000, normal, cfg), "starts playback at t=5000");
            const auto rolledBack = c.tick(4500);
            CHECK(rolledBack.finished, "clock rollback immediately finishes playback safely");
            CHECK(!c.active(), "inactive after clock rollback");
            CHECK(c.shouldDestroy(), "shouldDestroy true after clock rollback");
        }
    }

    // 9. Compact non-fullscreen floating overlay geometry & high-DPI scaling
    {
        // 1920x1040 work area at 96 DPI (100%)
        const MonitorBoundsPx work1080{0, 0, 1920, 1040};
        const OverlayRectPx r1080 = computeCompactOverlayRect(work1080, 96u);
        CHECK(r1080.width == 420 && r1080.height == 148, "1080p@100% uses 420x148 px compact overlay");
        CHECK(r1080.width < 1920 && r1080.height < 1040, "1080p@100% overlay is strictly non-fullscreen");
        CHECK(r1080.left == (1920 - 420) / 2, "1080p@100% horizontally centered");
        CHECK(r1080.top == 56, "1080p@100% anchored near top Dynamic Island region");

        // 3840x2100 work area at 192 DPI (200%)
        const MonitorBoundsPx work4k{0, 0, 3840, 2100};
        const OverlayRectPx r4k = computeCompactOverlayRect(work4k, 192u);
        CHECK(r4k.width == 840 && r4k.height == 296, "4K@200% scales compact overlay to 840x296 px");
        CHECK(r4k.width <= 3840 / 2 && r4k.height <= 2100 / 4, "4K@200% stays strictly compact");
        CHECK(r4k.top == 112, "4K@200% top margin scales with DPI");

        // Small 800x600 work area caps to <= 50% width and <= 25% height
        const MonitorBoundsPx workSmall{0, 0, 800, 600};
        const OverlayRectPx rSmall = computeCompactOverlayRect(workSmall, 96u);
        CHECK(rSmall.width <= 400 && rSmall.height <= 150, "small monitor caps overlay to compact fraction");
        CHECK(rSmall.left >= workSmall.left && rSmall.left + rSmall.width <= workSmall.right,
              "small monitor stays inside horizontal work area");
        CHECK(rSmall.top >= workSmall.top && rSmall.top + rSmall.height <= workSmall.bottom,
              "small monitor stays inside vertical work area");

        // Multi-monitor negative coordinates preserved
        const MonitorBoundsPx workLeft{-1920, -200, 0, 840};
        const OverlayRectPx rLeft = computeCompactOverlayRect(workLeft, 144u);
        CHECK(rLeft.left >= workLeft.left && rLeft.left + rLeft.width <= workLeft.right,
              "negative-offset monitor stays inside horizontal work area");
        CHECK(rLeft.top >= workLeft.top && rLeft.top + rLeft.height <= workLeft.bottom,
              "negative-offset monitor stays inside vertical work area");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "startup_signature_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("startup_signature_test: ALL PASSED\n");
    return 0;
}
