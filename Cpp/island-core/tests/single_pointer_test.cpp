// Single-pointer action controls unit tests (WCAG 2.2 SC 2.5.1 & SC 2.5.7).
#include "single_pointer.h"
#include "music.h"
#include <cmath>
#include <cstdio>

using namespace island::single_pointer;

static int g_spFailures = 0;
#define SP_CHECK(cond, msg)                                                                                            \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] single_pointer Line %d: %s\n", __LINE__, msg);                                \
            ++g_spFailures;                                                                                            \
        }                                                                                                              \
    } while (0)

static bool boxesOverlap(HitBox a, island::Box b) noexcept {
    if (a.empty() || b.width <= 0.f || b.height <= 0.f) return false;
    return a.left < b.left + b.width && a.left + a.width > b.left && a.top < b.top + b.height &&
           a.top + a.height > b.top;
}

int runSinglePointerTests() {
    g_spFailures = 0;

    // 1. Expanded island action trigger hit testing and non-overlap with existing controls
    {
        const float w = 404.f;
        const auto centerBox = expandedIslandCenterActionBox(w);
        const auto musicCornerBox = expandedMusicCornerActionBox(w);

        SP_CHECK(!centerBox.empty(), "1. expanded center action box non-empty");
        SP_CHECK(hitExpandedIslandActionMenu(w, false, w * 0.5f, 10.f), "1. non-music hits center action box");
        SP_CHECK(!hitExpandedIslandActionMenu(w, false, w - 28.f, 20.f),
                 "1. non-music does not hit music corner box (preserves closeBox)");
        SP_CHECK(hitExpandedIslandActionMenu(w, true, w - 28.f, 20.f), "1. music hits corner action box");
        SP_CHECK(!hitExpandedIslandActionMenu(w, true, 50.f, 128.f), "1. music transport row does not hit action box");

        SP_CHECK(!boxesOverlap(centerBox, island::ActivityLayout::closeBox(w)), "1. center box disjoint from closeBox");
        SP_CHECK(!boxesOverlap(centerBox, island::ActivityLayout::todoNewBox(w)),
                 "1. center box disjoint from todoNewBox");
        SP_CHECK(!boxesOverlap(centerBox, island::ActivityLayout::inboxMarkAllBox(w)),
                 "1. center box disjoint from inboxMarkAllBox");
        SP_CHECK(!boxesOverlap(centerBox, island::ActivityLayout::clipboardPauseBox(w)),
                 "1. center box disjoint from clipboardPauseBox");
        SP_CHECK(!boxesOverlap(centerBox, island::MusicLayout::sessionBox(w)),
                 "1. center box disjoint from sessionBox");
        SP_CHECK(!boxesOverlap(musicCornerBox, island::MusicLayout::sessionBox(w)),
                 "1. music corner box disjoint from sessionBox");
    }

    // 2. Side-docked capsule action trigger preserves bottom satellite cycle badge
    {
        const auto noSat = sideCapsuleActionBox(0.f, 16.f, 36.f, 168.f, false);
        SP_CHECK(noSat.contains(18.f, 16.f + 168.f - 10.f), "2. no-satellite capsule hits bottom action zone");
        SP_CHECK(!noSat.contains(18.f, 16.f + 16.f), "2. top of capsule preserves normal expand click");

        const auto withSat = sideCapsuleActionBox(0.f, 16.f, 36.f, 168.f, true);
        SP_CHECK(!withSat.contains(18.f, 16.f + 168.f - 10.f),
                 "2. satellite badge area stays reserved for islandCycle");
        SP_CHECK(withSat.contains(18.f, 16.f + 168.f - 30.f), "2. action zone sits cleanly above satellite badge");
    }

    // 3. Desktop widget 24x24 menu button stays inside widget and disjoint from plugin buttons
    {
        for (const auto& [w, h] :
             std::array<std::pair<float, float>, 3>{{{164.f, 164.f}, {340.f, 164.f}, {340.f, 340.f}}}) {
            const auto btn = widgetMenuButtonBox(w, h);
            SP_CHECK(btn.width == 24.f && btn.height == 24.f, "3. widget menu button meets 24x24 minimum target size");
            SP_CHECK(btn.left >= 0.f && btn.left + btn.width <= w, "3. widget menu button within width");
            SP_CHECK(btn.top >= 0.f && btn.top + btn.height <= h, "3. widget menu button within height");
            for (unsigned count = 1; count <= 4; ++count) {
                for (unsigned idx = 0; idx < count; ++idx) {
                    const auto pluginBox = island::extensionButtonBox(w, h, idx, count);
                    SP_CHECK(!boxesOverlap(btn, pluginBox), "3. widget menu button disjoint from plugin buttons");
                }
            }
        }
    }

    // 4. Island menu capability gating (Card::notice, taskbar mode, floating, top-edge, side-dock)
    {
        const auto noticeCaps = resolveIslandMenuCapabilities(true, false, false, false, true, true);
        SP_CHECK(!noticeCaps.canHide && !noticeCaps.canMoveFloating && !noticeCaps.canMoveTopEdge &&
                     !noticeCaps.canMoveSideDock && !noticeCaps.canDockToTop && !noticeCaps.canSnapLeft &&
                     !noticeCaps.canSnapRight,
                 "4. Card::notice disables all move/dock/hide commands");

        const auto taskbarCaps = resolveIslandMenuCapabilities(false, true, false, false, true, true);
        SP_CHECK(!taskbarCaps.canHide && !taskbarCaps.canMoveFloating && !taskbarCaps.canMoveTopEdge &&
                     !taskbarCaps.canMoveSideDock && !taskbarCaps.canDockToTop && !taskbarCaps.canSnapLeft &&
                     !taskbarCaps.canSnapRight,
                 "4. taskbar mode disables all move/dock/hide commands");

        const auto topEdgeCaps = resolveIslandMenuCapabilities(false, false, false, false, false, true);
        SP_CHECK(topEdgeCaps.canHide && topEdgeCaps.canMoveTopEdge && !topEdgeCaps.canMoveFloating &&
                     !topEdgeCaps.canMoveSideDock && !topEdgeCaps.canDockToTop && topEdgeCaps.canSnapLeft &&
                     topEdgeCaps.canSnapRight,
                 "4. top-edge mode enables horizontal move and left/right snap");

        const auto floatingCaps = resolveIslandMenuCapabilities(false, false, false, false, true, true);
        SP_CHECK(floatingCaps.canHide && floatingCaps.canMoveFloating && !floatingCaps.canMoveTopEdge &&
                     !floatingCaps.canSnapLeft && !floatingCaps.canSnapRight,
                 "4. floating mode enables 4-way nudge and disables side snap");

        const auto sideLeftCaps = resolveIslandMenuCapabilities(false, false, true, false, false, true);
        SP_CHECK(sideLeftCaps.canHide && sideLeftCaps.canMoveSideDock && sideLeftCaps.canDockToTop &&
                     !sideLeftCaps.canSnapLeft && sideLeftCaps.canSnapRight,
                 "4. left side-dock enables vertical move, dock-to-top, and right snap");

        const auto sideRightCaps = resolveIslandMenuCapabilities(false, false, true, true, false, true);
        SP_CHECK(sideRightCaps.canHide && sideRightCaps.canMoveSideDock && sideRightCaps.canDockToTop &&
                     sideRightCaps.canSnapLeft && !sideRightCaps.canSnapRight,
                 "4. right side-dock enables vertical move, dock-to-top, and left snap");
    }

    // 5. Top-edge X and side-dock Y step clamping
    {
        double cx = 0.5;
        for (int i = 0; i < 20; ++i)
            cx = stepTopEdgeCenterX(cx, -kTopEdgeStepX);
        SP_CHECK(std::abs(cx - kTopEdgeMinX) < 1e-9, "5. repeated top-edge left steps clamp to 0.05");
        for (int i = 0; i < 40; ++i)
            cx = stepTopEdgeCenterX(cx, kTopEdgeStepX);
        SP_CHECK(std::abs(cx - kTopEdgeMaxX) < 1e-9, "5. repeated top-edge right steps clamp to 0.95");

        double yr = 0.45;
        for (int i = 0; i < 20; ++i)
            yr = stepSideDockYRatio(yr, -kSideDockStepY);
        SP_CHECK(std::abs(yr - 0.0) < 1e-9, "5. repeated side-dock up steps clamp to 0.0");
        for (int i = 0; i < 20; ++i)
            yr = stepSideDockYRatio(yr, kSideDockStepY);
        SP_CHECK(std::abs(yr - 1.0) < 1e-9, "5. repeated side-dock down steps clamp to 1.0");
    }

    // 6. Floating island and desktop widget work-area clamping (including negative secondary monitor coordinates & scaled DPI)
    {
        const WorkArea secondaryMonitor{-1920, 0, 0, 1040};
        const long winW = 840; // 560 * 1.5 DPI
        const long winH = 390; // 260 * 1.5 DPI
        IntPoint pos{-1000, 200};
        for (int i = 0; i < 100; ++i)
            pos = nudgeRectInWorkArea(secondaryMonitor, pos.x, pos.y, winW, winH, -48, -48);
        SP_CHECK(pos.x == secondaryMonitor.left && pos.y == secondaryMonitor.top,
                 "6. floating island clamps to negative monitor top-left");

        for (int i = 0; i < 100; ++i)
            pos = nudgeRectInWorkArea(secondaryMonitor, pos.x, pos.y, winW, winH, 48, 48);
        SP_CHECK(pos.x == secondaryMonitor.right - winW && pos.y == secondaryMonitor.bottom - winH,
                 "6. floating island clamps to negative monitor bottom-right");

        // Desktop widget nudges and corner snaps
        const WorkArea primaryMonitor{0, 0, 1920, 1040};
        const long widgetW = 205; // 164 * 1.25
        const long widgetH = 205;
        const long step = 40;
        const auto tl =
            computeWidgetMove(primaryMonitor, 500, 500, widgetW, widgetH, WidgetMoveAction::snapTopLeft, step);
        SP_CHECK(tl.x == 12 && tl.y == 12, "6. widget snap top-left");

        const auto tr =
            computeWidgetMove(primaryMonitor, 500, 500, widgetW, widgetH, WidgetMoveAction::snapTopRight, step);
        SP_CHECK(tr.x == 1920 - widgetW - 12 && tr.y == 12, "6. widget snap top-right");

        const auto bl =
            computeWidgetMove(primaryMonitor, 500, 500, widgetW, widgetH, WidgetMoveAction::snapBottomLeft, step);
        SP_CHECK(bl.x == 12 && bl.y == 1040 - widgetH - 12, "6. widget snap bottom-left");

        const auto br =
            computeWidgetMove(primaryMonitor, 500, 500, widgetW, widgetH, WidgetMoveAction::snapBottomRight, step);
        SP_CHECK(br.x == 1920 - widgetW - 12 && br.y == 1040 - widgetH - 12, "6. widget snap bottom-right");

        IntPoint wp = tl;
        for (int i = 0; i < 10; ++i)
            wp = computeWidgetMove(primaryMonitor, wp.x, wp.y, widgetW, widgetH, WidgetMoveAction::nudgeUp, step);
        SP_CHECK(wp.y == primaryMonitor.top, "6. repeated widget nudgeUp clamps to rcWork.top");

        wp = br;
        for (int i = 0; i < 10; ++i)
            wp = computeWidgetMove(primaryMonitor, wp.x, wp.y, widgetW, widgetH, WidgetMoveAction::nudgeRight, step);
        SP_CHECK(wp.x == primaryMonitor.right - widgetW,
                 "6. repeated widget nudgeRight clamps to rcWork.right - width");
    }

    return g_spFailures;
}

#ifndef DOTISLE_SINGLE_POINTER_EMBEDDED_TEST
int main() {
    const int failures = runSinglePointerTests();
    if (failures > 0) {
        std::fprintf(stderr, "FAILED: %d single-pointer checks failed.\n", failures);
        return 1;
    }
    std::printf("[PASS] All single-pointer action control checks passed.\n");
    return 0;
}
#endif
