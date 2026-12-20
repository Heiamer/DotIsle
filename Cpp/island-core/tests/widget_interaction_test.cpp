#include "widget_interaction.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

void testDragThresholdAndCursor() {
    using namespace island::widget_interaction;

    // Movement strictly below SM_CXDRAG / SM_CYDRAG must not trigger drag.
    expect(!exceedsDragThreshold(100, 200, 100, 200, 4, 4), "zero delta must not start drag");
    expect(!exceedsDragThreshold(100, 200, 103, 203, 4, 4), "sub-threshold jitter must not start drag");
    expect(exceedsDragThreshold(100, 200, 104, 200, 4, 4), "horizontal threshold must start drag");
    expect(exceedsDragThreshold(100, 200, 100, 196, 4, 4), "negative vertical threshold must start drag");
    expect(exceedsDragThreshold(100, 200, 101, 200, 0, 0), "degenerate 0 threshold clamps to >= 1px");

    // Cursor selection priority: dragging (SizeAll) > hovering interactive (Hand) > default (Arrow).
    expect(resolveWidgetCursor(false, false) == WidgetCursorKind::Arrow, "idle cursor is Arrow");
    expect(resolveWidgetCursor(false, true) == WidgetCursorKind::Hand, "interactive hover cursor is Hand");
    expect(resolveWidgetCursor(true, false) == WidgetCursorKind::SizeAll, "dragging cursor is SizeAll");
    expect(resolveWidgetCursor(true, true) == WidgetCursorKind::SizeAll, "dragging overrides hover cursor");
}

void testPressSpringConvergenceAndReducedMotion() {
    using namespace island::widget_interaction;

    // Motion allowed via isAppMotionAllowed(true, false, false).
    const bool motionOn = island::a11y::isAppMotionAllowed(true, false, false);
    expect(motionOn, "app motion policy should allow motion when enabled");

    WidgetPressSpring spring;
    spring.setInteraction(true, true, 0.0, motionOn);
    expect(spring.active(0.01), "press spring should be active right after press");
    const float midScale = spring.pressScale(0.04);
    expect(midScale < 1.0f && midScale >= 0.96f, "press scale should compress smoothly toward kPressedScale");
    const float pressedScale = spring.pressScale(0.5);
    expect(std::fabs(pressedScale - static_cast<float>(WidgetPressSpring::kPressedScale)) < 1e-3f,
           "press scale should converge to kPressedScale");
    expect(spring.highlight(0.5) > 0.98f, "pressed highlight should converge to 1.0");

    // Release triggers smooth rebound back to 1.0.
    spring.setInteraction(false, false, 0.5, motionOn);
    expect(spring.active(0.52), "release spring should animate back toward rest");
    expect(!spring.active(1.8), "release spring must settle within 1.3s");
    expect(std::fabs(spring.pressScale(1.8) - 1.0f) < 1e-3f, "released scale settles at 1.0");
    expect(spring.highlight(1.8) < 1e-2f, "released highlight settles at 0.0");

    // Reduced motion via isAppMotionAllowed(true, true, false) snaps immediately without animation frames.
    const bool motionOff = island::a11y::isAppMotionAllowed(true, true, false);
    expect(!motionOff, "ReduceMotionEnabled must disable app motion");

    WidgetPressSpring reduced;
    reduced.setInteraction(true, true, 10.0, motionOff);
    expect(!reduced.active(10.0), "reduced motion press must settle immediately");
    expect(std::fabs(reduced.pressScale(10.0) - static_cast<float>(WidgetPressSpring::kPressedScale)) < 1e-5f,
           "reduced motion press scale snaps immediately");
    expect(std::fabs(reduced.highlight(10.0) - 1.0f) < 1e-5f, "reduced motion press highlight snaps immediately");

    reduced.setInteraction(false, false, 10.1, motionOff);
    expect(!reduced.active(10.1), "reduced motion release must settle immediately");
    expect(std::fabs(reduced.pressScale(10.1) - 1.0f) < 1e-5f, "reduced motion release scale snaps to 1.0");
    expect(std::fabs(reduced.highlight(10.1)) < 1e-5f, "reduced motion release highlight snaps to 0.0");
}

void testSnapSpringAndReducedMotion() {
    using namespace island::widget_interaction;

    WidgetSnapSpring snap;
    snap.start(100.0, 200.0, 320, 440, 0.0, true, true);
    expect(snap.animating && snap.commitOnSettle, "motion-allowed snap should animate and retain commit flag");

    const auto mid = snap.step(0.05);
    expect(mid.stillAnimating && !mid.settledNow, "snap should still be animating at 50ms");
    expect(mid.x > 100 && mid.x < 330 && mid.y > 200 && mid.y < 450, "snap should progress toward target");

    const auto done = snap.step(1.5);
    expect(done.settledNow && !done.stillAnimating && !snap.animating, "snap should settle cleanly");
    expect(done.x == 320 && done.y == 440, "settled snap coordinates must match target exactly");

    // Reduced motion snaps immediately without animating.
    WidgetSnapSpring reducedSnap;
    reducedSnap.start(100.0, 200.0, 320, 440, 0.0, false, false);
    expect(!reducedSnap.animating, "reduced motion snap must not animate");
    const auto instant = reducedSnap.step(0.0);
    expect(instant.x == 320 && instant.y == 440 && !instant.stillAnimating, "reduced motion snap lands on target");
}

void testDemandDrivenIdleSchedulerAndDwmPacing() {
    using namespace island::widget_interaction;

    // Static widgets never schedule periodic wakeups -> INFINITE wait (0 idle CPU).
    expect(widgetCadenceForKind(L"note", false) == WidgetCadence::Static, "note is Static");
    expect(widgetCadenceForKind(L"quote", false) == WidgetCadence::Static, "quote is Static");
    expect(widgetCadenceForKind(L"photoFrame", false) == WidgetCadence::Static, "photoFrame is Static");
    expect(widgetCadenceForKind(L"music", false) == WidgetCadence::Static, "music is Static");
    expect(widgetCadenceForKind(L"focus", false) == WidgetCadence::Static, "paused focus widget is Static");
    expect(widgetCadenceForKind(L"focus", true) == WidgetCadence::SecondLive, "running focus widget is SecondLive");
    expect(widgetCadenceForKind(L"clock", false) == WidgetCadence::MinuteClock, "digital clock is MinuteClock");
    expect(widgetCadenceForKind(L"analogClock", false) == WidgetCadence::SecondLive, "analogClock is SecondLive");

    // Idle with no dirty flag, no animation, and no scheduled timer -> INFINITE.
    expect(computeWaitTimeoutMs({10000, false, false, 16, 0}) == kInfiniteWaitMs,
           "static idle loop must sleep with INFINITE timeout");

    // Dirty flag wakes immediately (0ms).
    expect(computeWaitTimeoutMs({10000, true, false, 16, 0}) == 0u, "dirty widget must return 0ms wait");

    // Active animation uses DWM frame interval clamped to [8, 17]ms (60Hz-120Hz).
    expect(frameIntervalMsFromDwmRefresh(60000, 1000) == 17u, "60Hz DWM refresh -> 17ms");
    expect(frameIntervalMsFromDwmRefresh(120000, 1000) == 8u, "120Hz DWM refresh -> 8ms");
    expect(frameIntervalMsFromDwmRefresh(240000, 1000) == 8u, "240Hz clamps to 120Hz (8ms)");
    expect(frameIntervalMsFromDwmRefresh(30000, 1000) == 17u, "30Hz clamps to 60Hz (17ms)");
    expect(frameIntervalMsFromDwmRefresh(0, 0) == kDefaultFrameIntervalMs, "invalid DWM refresh falls back to 16ms");
    expect(computeWaitTimeoutMs({10000, false, true, 8, 50000}) == 8u,
           "animating loop paces at DWM interval (8ms at 120Hz)");

    // Scheduled minute/second timer computes exact remaining duration.
    expect(computeWaitTimeoutMs({10000, false, false, 16, 25400}) == 15400u,
           "idle with future timer sleeps exact remaining ms");
    expect(computeWaitTimeoutMs({10000, false, false, 16, 9500}) == 0u, "expired timer returns 0ms");

    const uint64_t minDeadline = nextMinuteDeadlineMs(10000, 15, 250);
    expect(minDeadline == 10000 + 44750, "nextMinuteDeadlineMs aligns to next minute boundary");
    const uint64_t secDeadline = nextSecondDeadlineMs(10000, 250);
    expect(secDeadline == 10000 + 750, "nextSecondDeadlineMs aligns to next second boundary");
}

} // namespace

int main() {
    testDragThresholdAndCursor();
    testPressSpringConvergenceAndReducedMotion();
    testSnapSpringAndReducedMotion();
    testDemandDrivenIdleSchedulerAndDwmPacing();
    std::cout << "[PASS] widget_interaction_test\n";
    return 0;
}
