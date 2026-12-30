#include "expanded_dock_geometry_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace ed = island::expanded_dock;

namespace {

int g_failed = 0;
int g_passed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] expanded_dock_geometry_test.cpp:%d: %s\n", line, expr);
        ++g_failed;
    }
}

#define CHECK(expr) checkImpl((expr), #expr, __LINE__)

void assertSidePlacementInvariants(const ed::SideDockPlacementInput& in, const ed::SideDockPlacementResult& out) {
    const int workW = in.workArea.width();
    const int workH = in.workArea.height();
    CHECK(out.winW > 0 && out.winH > 0);
    CHECK(out.surfaceW > 0.f && out.surfaceH > 0.f);
    if (workW >= 64) {
        CHECK(out.winW <= workW);
        CHECK(out.winX >= in.workArea.left);
        CHECK(out.winX + out.winW <= in.workArea.right);
    }
    if (workH >= 64) {
        CHECK(out.winH <= workH);
        CHECK(out.winY >= in.workArea.top);
        CHECK(out.winY + out.winH <= in.workArea.bottom);
    }
    CHECK(out.clampedYRatio >= 0.0 && out.clampedYRatio <= 1.0);
    CHECK(out.capsule.width > 0.f && out.capsule.height > 0.f);
    CHECK(out.card.width > 0.f && out.card.height > 0.f);
    // Capsule and expanded card must fit completely inside effective DIP surface.
    CHECK(out.capsule.left >= -0.01f && out.capsule.right() <= out.surfaceW + 0.01f);
    CHECK(out.capsule.top >= -0.01f && out.capsule.bottom() <= out.surfaceH + 0.01f);
    CHECK(out.card.left >= -0.01f && out.card.right() <= out.surfaceW + 0.01f);
    CHECK(out.card.top >= -0.01f && out.card.bottom() <= out.surfaceH + 0.01f);
    // Right edge docks capsule on right; left edge docks capsule on left.
    if (in.rightEdge) {
        CHECK(std::abs(out.capsule.right() - out.surfaceW) <= 0.5f);
    } else {
        CHECK(std::abs(out.capsule.left) <= 0.5f);
    }
}

void testSideDockMatrixAllEdgesDpiAndCards() {
    struct ScreenCase {
        ed::RectPx work;
        double scale;
    };
    const std::vector<ScreenCase> screens = {
        {{0, 0, 1920, 1040}, 1.0},
        {{0, 0, 1920, 1040}, 1.25},
        {{0, 0, 1920, 1040}, 1.5},
        {{0, 0, 2560, 1392}, 1.5},
        {{0, 0, 3840, 2112}, 2.0},
        // Portrait monitor @ 200% DPI: 1080px < 596 * 2 (1192px)
        {{0, 0, 1080, 1880}, 2.0},
        // Short laptop screen @ 200% DPI: 720px < 460 * 2 (920px)
        {{0, 0, 1366, 720}, 2.0},
        // Extreme small screen @ 200% DPI: 800x600 (400x300 DIP) - previously caused std::clamp UB!
        {{0, 0, 800, 600}, 2.0},
        // Multi-monitor negative coordinates (secondary screen to the left of primary)
        {{-1920, 0, 0, 1040}, 1.25},
        {{-2560, -200, 0, 1200}, 1.5},
    };
    struct CardCase {
        float w;
        float h;
    };
    const std::vector<CardCase> cards = {
        {560.f, 192.f}, // Music Split
        {464.f, 208.f}, // Music LyricsOnly
        {356.f, 180.f}, // Music PlayerOnly
        {404.f, 168.f}, // Timer / Todo / Shelf / Clock
        {480.f, 248.f}, // AI Quota
    };
    const std::vector<double> ratios = {0.0, 0.25, 0.45, 0.55, 1.0};

    for (const auto& scr : screens) {
        for (bool rightEdge : {false, true}) {
            for (const auto& card : cards) {
                for (double ratio : ratios) {
                    ed::SideDockPlacementInput in{};
                    in.workArea = scr.work;
                    in.rightEdge = rightEdge;
                    in.yRatio = ratio;
                    in.capsuleHeightDp = 168.f;
                    in.cardWidthDp = card.w;
                    in.cardHeightDp = card.h;
                    in.scale = scr.scale;
                    in.capsuleWidthDp = 36.f;
                    const auto out = ed::computeSideDockPlacementCore(in);
                    assertSidePlacementInvariants(in, out);
                }
            }
        }
    }

    // Standard 1080p @ 100% preserves exact 560x192 Music Split and 480x248 AI Quota dimensions.
    {
        ed::SideDockPlacementInput in{};
        in.workArea = {0, 0, 1920, 1040};
        in.rightEdge = true;
        in.yRatio = 0.85;
        in.capsuleHeightDp = 168.f;
        in.cardWidthDp = 560.f;
        in.cardHeightDp = 192.f;
        in.scale = 1.0;
        const auto out = ed::computeSideDockPlacementCore(in);
        CHECK(out.stackUp);
        CHECK(std::abs(out.card.width - 560.f) < 0.01f);
        CHECK(std::abs(out.card.height - 192.f) < 0.01f);
        CHECK(out.winX + out.winW == 1920);
    }

    // Portrait 1080x1880 @ 200% must clamp window width <= 1080px so it never bleeds into adjacent monitor.
    {
        ed::SideDockPlacementInput in{};
        in.workArea = {0, 0, 1080, 1880};
        in.rightEdge = false;
        in.yRatio = 0.5;
        in.capsuleHeightDp = 168.f;
        in.cardWidthDp = 560.f;
        in.cardHeightDp = 192.f;
        in.scale = 2.0;
        const auto out = ed::computeSideDockPlacementCore(in);
        CHECK(out.winW == 1080);
        CHECK(out.surfaceW <= 540.01f);
        CHECK(out.card.right() <= out.surfaceW + 0.01f);
    }
    ++g_passed;
}

void testTaskbarMatrixBottomTopDpiAndNarrowScreens() {
    struct TbCase {
        ed::RectPx monitor;
        ed::RectPx taskbar;
        bool isTop;
        double scale;
    };
    const std::vector<TbCase> cases = {
        // Bottom 48dp taskbar @ 100%, 125%, 150%, 200%
        {{0, 0, 1920, 1080}, {0, 1032, 1920, 1080}, false, 1.0},
        {{0, 0, 1920, 1080}, {0, 1020, 1920, 1080}, false, 1.25},
        {{0, 0, 2560, 1440}, {0, 1368, 2560, 1440}, false, 1.5},
        {{0, 0, 3840, 2160}, {0, 2064, 3840, 2160}, false, 2.0},
        // Top taskbar
        {{0, 0, 1920, 1080}, {0, 0, 1920, 48}, true, 1.0},
        {{0, 0, 2560, 1440}, {0, 0, 2560, 72}, true, 1.5},
        // Small 32dp taskbar & tall 76dp taskbar
        {{0, 0, 1920, 1080}, {0, 1048, 1920, 1080}, false, 1.0},
        {{0, 0, 1920, 1080}, {0, 1004, 1920, 1080}, false, 1.0},
        // Narrow/short high-DPI screen (1024x640 @ 200% -> 512x320 DIP < 720x360)
        {{0, 0, 1024, 640}, {0, 560, 1024, 640}, false, 2.0},
        {{0, 0, 1024, 640}, {0, 0, 1024, 80}, true, 2.0},
        // Multi-monitor negative coordinates
        {{-2560, 0, 0, 1440}, {-2560, 1368, 0, 1440}, false, 1.5},
    };
    const std::vector<std::wstring_view> aligns = {L"Auto", L"Left", L"Right", L"Free"};
    struct CardCase {
        float w;
        float h;
    };
    const std::vector<CardCase> cards = {
        {560.f, 192.f}, // Music Split
        {464.f, 208.f}, // Music LyricsOnly
        {356.f, 180.f}, // Music PlayerOnly
        {404.f, 168.f}, // Timer / Todo
        {480.f, 248.f}, // AI Quota
    };

    for (const auto& tc : cases) {
        for (auto align : aligns) {
            for (const auto& card : cards) {
                ed::TaskbarDockInput in{};
                in.taskbar = tc.taskbar;
                in.monitor = tc.monitor;
                in.centered = true;
                in.alignMode = align;
                in.positionPct = 50.0;
                in.capsuleWidthDp = 320.0;
                in.cardWidthDp = static_cast<double>(card.w);
                in.scale = tc.scale;
                in.autoAvoidIcons = false;
                in.isTopDock = tc.isTop;

                const auto dock = ed::computeTaskbarDockPlacementCore(in);
                CHECK(dock.winW > 0 && dock.winH > 0);
                CHECK(dock.winX >= tc.monitor.left);
                CHECK(dock.winX + dock.winW <= tc.monitor.right);
                CHECK(dock.winY >= tc.monitor.top);
                CHECK(dock.winY + dock.winH <= tc.monitor.bottom);

                ed::TaskbarGeometryInput gin{};
                gin.taskbarHeightDp = dock.taskbarHeightDp;
                gin.capsuleCenterDp = dock.capsuleCenterDp;
                gin.cardCenterDp = dock.cardCenterDp;
                gin.effectiveCapsuleWidthDp = dock.effectiveCapsuleWidthDp;
                gin.spaceTier = dock.spaceTier;
                gin.surfaceWidthDp = static_cast<float>(dock.surfaceWidthDp);
                gin.surfaceHeightDp = static_cast<float>(dock.surfaceHeightDp);
                gin.isTopDock = tc.isTop;
                gin.requestedCapsuleWidthDp = 320.f;
                gin.cardWidthDp = card.w;
                gin.cardHeightDp = card.h;

                const auto geom = ed::computeTaskbarGeometryCore(gin);
                // Strictly inside effective surface
                CHECK(geom.capsule.left >= -0.01f && geom.capsule.right() <= geom.surfaceWidthDp + 0.01f);
                CHECK(geom.capsule.top >= -0.01f && geom.capsule.bottom() <= geom.surfaceHeightDp + 0.01f);
                CHECK(geom.card.left >= -0.01f && geom.card.right() <= geom.surfaceWidthDp + 0.01f);
                CHECK(geom.card.top >= -0.01f && geom.card.bottom() <= geom.surfaceHeightDp + 0.01f);
                // Card must NEVER overlap capsule in either Top or Bottom dock!
                if (tc.isTop) {
                    CHECK(geom.card.top >= geom.capsule.bottom() + 1.f);
                    CHECK(std::abs(geom.capsuleHit.top) < 0.01f);
                } else {
                    CHECK(geom.card.bottom() <= geom.capsule.top - 1.f);
                    CHECK(std::abs(geom.capsuleHit.bottom() - geom.surfaceHeightDp) < 0.5f);
                }
            }
        }
    }
    ++g_passed;
}

void testTaskbarInputRegionRefreshOnCardSizeChange() {
    const ed::BoxDip cap{200.f, 317.f, 320.f, 38.f};
    const ed::BoxDip timerCard{158.f, 134.f, 404.f, 168.f};
    const ed::BoxDip musicSplitCard{80.f, 110.f, 560.f, 192.f};
    const ed::BoxDip quotaCard{120.f, 54.f, 480.f, 248.f};

    // Unchanged state -> no redundant SetWindowRgn call
    CHECK(!ed::shouldRefreshTaskbarInputRegion(cap, cap, timerCard, timerCard, true, true, true));
    // Switching from Timer (404x168) to Music Split (560x192) while ALREADY expanded -> MUST refresh HRGN!
    CHECK(ed::shouldRefreshTaskbarInputRegion(cap, cap, timerCard, musicSplitCard, true, true, true));
    // Switching from Music Split (560x192) to AI Quota (480x248) while ALREADY expanded -> MUST refresh HRGN!
    CHECK(ed::shouldRefreshTaskbarInputRegion(cap, cap, musicSplitCard, quotaCard, true, true, true));
    // Collapsed -> Expanded or Expanded -> Collapsed -> MUST refresh HRGN!
    CHECK(ed::shouldRefreshTaskbarInputRegion(cap, cap, {}, timerCard, false, true, true));
    CHECK(ed::shouldRefreshTaskbarInputRegion(cap, cap, timerCard, {}, true, false, true));
    // Invalid cache -> MUST refresh HRGN!
    CHECK(ed::shouldRefreshTaskbarInputRegion(cap, cap, timerCard, timerCard, true, true, false));
    // When collapsed, card box change does not need refresh if capsule unchanged
    CHECK(!ed::shouldRefreshTaskbarInputRegion(cap, cap, timerCard, musicSplitCard, false, false, true));
    ++g_passed;
}

void testOutsideClickVisibleSurfaceHitTest() {
    // Sidebar Left canvas 596x460: capsule at (0, 120, 36, 168), expanded card at (10, 120, 404, 168)
    const ed::BoxDip sideCap{0.f, 120.f, 36.f, 168.f};
    const ed::BoxDip sideCard{10.f, 120.f, 404.f, 168.f};

    // Inside card -> inside
    CHECK(ed::isPointInsideDockVisibleSurface(200.f, 200.f, sideCap, sideCard, true, 6.f));
    // Inside capsule -> inside
    CHECK(ed::isPointInsideDockVisibleSurface(18.f, 200.f, sideCap, sideCard, true, 6.f));
    // Empty transparent canvas area to the right of card (x=500, y=200) -> OUTSIDE (must collapse!)
    CHECK(!ed::isPointInsideDockVisibleSurface(500.f, 200.f, sideCap, sideCard, true, 6.f));
    // Empty transparent canvas area above card (x=200, y=30) -> OUTSIDE (must collapse!)
    CHECK(!ed::isPointInsideDockVisibleSurface(200.f, 30.f, sideCap, sideCard, true, 6.f));
    // When collapsed, clicking where card used to be (x=200, y=200) -> OUTSIDE
    CHECK(!ed::isPointInsideDockVisibleSurface(200.f, 200.f, sideCap, sideCard, false, 6.f));

    // Taskbar canvas 720x360: capsule at (200, 317, 320, 43), card at (158, 134, 404, 168)
    const ed::BoxDip tbCap{200.f, 317.f, 320.f, 43.f};
    const ed::BoxDip tbCard{158.f, 134.f, 404.f, 168.f};
    CHECK(ed::isPointInsideDockVisibleSurface(300.f, 200.f, tbCap, tbCard, true, 6.f));
    CHECK(ed::isPointInsideDockVisibleSurface(300.f, 340.f, tbCap, tbCard, true, 6.f));
    // Empty transparent canvas top-left (x=40, y=40) -> OUTSIDE (must collapse!)
    CHECK(!ed::isPointInsideDockVisibleSurface(40.f, 40.f, tbCap, tbCard, true, 6.f));
    ++g_passed;
}

void testSideDockMorphContentBoxAndSessionPill() {
    const ed::BoxDip midMorph{10.f, 120.f, 240.f, 168.f};
    const ed::BoxDip fullCard{10.f, 120.f, 560.f, 192.f};
    const ed::BoxDip emptyMorph{0.f, 0.f, 0.f, 0.f};

    // During mid-morph, content box MUST use morphBox (prevents hard-clipping in paintMusic!)
    CHECK(ed::resolveSideDockMorphContentBox(midMorph, fullCard) == midMorph);
    // If morphBox is unseeded (0x0), fallback to fullCard (prevents blank paintActivity fit==0!)
    CHECK(ed::resolveSideDockMorphContentBox(emptyMorph, fullCard) == fullCard);

    // Modern music card modes (Split/LyricsOnly/PlayerOnly) must NEVER draw legacy session pill overlay
    CHECK(!ed::shouldPaintLegacySessionPill(true, false));
    CHECK(!ed::shouldPaintLegacySessionPill(true, true));
    CHECK(!ed::shouldPaintLegacySessionPill(false, false));
    ++g_passed;
}

void testModeTransitionAndHoverClickSymmetry() {
    // Same mode -> no transition
    {
        const auto d = ed::evaluateDockModeTransition(ed::DockModeKind::Side, ed::DockModeKind::Side, 2);
        CHECK(!d.modeChanged && !d.shouldCollapseTier && !d.shouldResetSecondaryState);
    }
    // Side -> Taskbar while expanded -> must collapse tier & reset secondary state
    {
        const auto d = ed::evaluateDockModeTransition(ed::DockModeKind::Side, ed::DockModeKind::Taskbar, 2);
        CHECK(d.modeChanged && d.shouldCollapseTier && d.shouldResetSecondaryState);
    }
    // Taskbar -> Top while collapsed -> modeChanged & reset secondary state, no tier collapse needed
    {
        const auto d = ed::evaluateDockModeTransition(ed::DockModeKind::Taskbar, ed::DockModeKind::Top, 0);
        CHECK(d.modeChanged && !d.shouldCollapseTier && d.shouldResetSecondaryState);
    }

    // Hover vs Click mouse-leave auto-collapse symmetry
    CHECK(!ed::shouldAutoCollapseOnMouseLeave(true, ed::ExpandTriggerKind::Click));
    CHECK(!ed::shouldAutoCollapseOnMouseLeave(false, ed::ExpandTriggerKind::Hover));
    CHECK(ed::shouldAutoCollapseOnMouseLeave(true, ed::ExpandTriggerKind::Hover));

    // Surface resize rebuild check
    CHECK(!ed::shouldRebuildSecondarySurface(596.f, 460.f, 596.2f, 459.8f));
    CHECK(ed::shouldRebuildSecondarySurface(596.f, 460.f, 540.f, 460.f));
    CHECK(ed::shouldRebuildSecondarySurface(720.f, 360.f, 720.f, 320.f));
    ++g_passed;
}

} // namespace

int main() {
    testSideDockMatrixAllEdgesDpiAndCards();
    testTaskbarMatrixBottomTopDpiAndNarrowScreens();
    testTaskbarInputRegionRefreshOnCardSizeChange();
    testOutsideClickVisibleSurfaceHitTest();
    testSideDockMorphContentBoxAndSessionPill();
    testModeTransitionAndHoverClickSymmetry();
    if (g_failed > 0) {
        std::fprintf(stderr, "expanded_dock_geometry_test: %d FAILED (%d groups passed)\n", g_failed, g_passed);
        return 1;
    }
    std::printf("expanded_dock_geometry_test: %d/%d groups PASSED\n", g_passed, g_passed);
    return 0;
}
