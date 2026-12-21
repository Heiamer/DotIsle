#include "widget_interaction.h"
#include "render_recovery.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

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

void testBatch4RefreshCadenceAndDateRollover() {
    using namespace island::widget_interaction;

    // schedule and storage must refresh periodically (MinuteClock) instead of remaining Static.
    expect(widgetCadenceForKind(L"schedule", false) == WidgetCadence::MinuteClock, "schedule is MinuteClock");
    expect(widgetCadenceForKind(L"storage", false) == WidgetCadence::MinuteClock, "storage is MinuteClock");

    // Date-dependent widgets schedule a DailyMidnight wakeup so they never stay stale across midnight.
    expect(widgetCadenceForKind(L"calendar", false) == WidgetCadence::DailyMidnight, "calendar is DailyMidnight");
    expect(widgetCadenceForKind(L"miniCalendar", false) == WidgetCadence::DailyMidnight,
           "miniCalendar is DailyMidnight");
    expect(widgetCadenceForKind(L"anniversary", false) == WidgetCadence::DailyMidnight, "anniversary is DailyMidnight");
    expect(widgetCadenceForKind(L"countdown", false) == WidgetCadence::DailyMidnight, "countdown is DailyMidnight");
    expect(widgetCadenceForKind(L"yearProgress", false) == WidgetCadence::DailyMidnight,
           "yearProgress is DailyMidnight");
    expect(widgetCadenceForKind(L"habitTracker", false) == WidgetCadence::DailyMidnight,
           "habitTracker is DailyMidnight");

    // 23:59:59.250 -> 750ms until 00:00:00.000.
    const uint64_t nearMidnight = nextMidnightDeadlineMs(50000, 23, 59, 59, 250);
    expect(nearMidnight == 50000 + 750, "nextMidnightDeadlineMs computes exact remaining ms near midnight");

    // 00:00:00.000 -> full 24h (86,400,000ms).
    const uint64_t atMidnight = nextMidnightDeadlineMs(1000, 0, 0, 0, 0);
    expect(atMidnight == 1000 + 86400000ull, "nextMidnightDeadlineMs at 00:00:00 schedules next day");

    // Date key detects cross-midnight rollover.
    const uint32_t d1 = localDateKey(2026, 12, 31);
    const uint32_t d2 = localDateKey(2027, 1, 1);
    expect(d1 != d2, "localDateKey changes across midnight/year rollover");
    expect(d1 == localDateKey(2026, 12, 31), "localDateKey is stable on same date");
}

void testReducedMotionAndWaterGoalResolution() {
    using namespace island::widget_interaction;

    // reduced_motion takes precedence over legacy reducedMotion.
    expect(resolvePersistentReducedMotion(true, false), "reduced_motion=true overrides legacy reducedMotion=false");
    expect(!resolvePersistentReducedMotion(false, true), "reduced_motion=false overrides legacy reducedMotion=true");
    expect(resolvePersistentReducedMotion(std::nullopt, true), "falls back to legacy reducedMotion when absent");
    expect(!resolvePersistentReducedMotion(std::nullopt, std::nullopt), "defaults to false when both absent");

    // COUI hydration/waterGoal priority: config.goalMl > config.dailyGoalMl > plugin.dailyGoalMl > 2000, floor 250.
    expect(resolveWaterGoalMl(2600.0, 2200.0, 1800.0) == 2600, "config.goalMl takes highest priority");
    expect(resolveWaterGoalMl(-1.0, 2400.0, 1800.0) == 2400, "config.dailyGoalMl is second priority");
    expect(resolveWaterGoalMl(-1.0, -1.0, 1800.0) == 1800, "plugin dailyGoalMl is third priority");
    expect(resolveWaterGoalMl(-1.0, -1.0, -1.0) == 2000, "falls back to 2000ml default");
    expect(resolveWaterGoalMl(100.0, -1.0, -1.0) == 250, "clamps low goalMl to 250ml minimum");
    expect(resolveWaterGoalMl(std::numeric_limits<double>::quiet_NaN(), -1.0, 1750.0) == 1750,
           "NaN config.goalMl falls through to plugin dailyGoalMl");
}

void testWidgetRenderCircuitBreakerRecovery() {
    using Clock = island::RenderCircuitBreaker::Clock;
    island::RenderCircuitBreaker breaker;
    const auto t0 = Clock::now();

    for (unsigned i = 1; i < island::RenderCircuitBreaker::kDefaultThreshold; ++i) {
        const auto d =
            breaker.recordFailure(t0 + std::chrono::milliseconds(i * 10), "widget EndDraw failed", 0x8899000Cu);
        expect(!d.tripped, "breaker should not trip before threshold");
        expect(d.retryDelay.count() >= 100, "breaker should return positive exponential backoff delay");
    }

    const auto tripped = breaker.recordFailure(t0 + std::chrono::seconds(1), "widget EndDraw failed", 0x8899000Cu);
    expect(tripped.tripped && tripped.newlyTripped && breaker.isTripped(),
           "breaker must trip at threshold to halt infinite widget render failure loop");

    expect(breaker.reset(), "system display/DPI recovery reset should clear tripped breaker");
    expect(!breaker.isTripped() && breaker.failures() == 0, "breaker should be clean after reset");
}

void testSmallCouiFocusZeroPhantomHitAndDropzoneTargets() {
    using namespace island::widget_interaction;

    // Small (164x164) COUI focus/pomodoro cards render no button; never fall through to classic (42, 124, 80, 26).
    for (float y = 0.f; y < 164.f; y += 4.f) {
        for (float x = 0.f; x < 164.f; x += 4.f) {
            expect(!focusToggleActionHit(true, 164.f, x, y).has_value(),
                   "small COUI focus card must have zero phantom hit targets");
        }
    }
    expect(!focusToggleActionHit(true, 164.f, 82.f, 136.f).has_value(),
           "small COUI focus card must not hit classic (42,124,80,26) region");

    // Wide (340x164) COUI focus/pomodoro card retains its right-aligned 96x36 pill button.
    const auto wideCouiHit = focusToggleActionHit(true, 340.f, 260.f, 66.f);
    expect(wideCouiHit.has_value() && wideCouiHit->width == 96.f && wideCouiHit->height == 36.f,
           "wide COUI focus card hits 96x36 action button");
    expect(!focusToggleActionHit(true, 340.f, 180.f, 110.f).has_value(),
           "wide COUI focus card does not fall through to classic button box");

    // Classic non-COUI focus/pomodoro cards preserve their original (42,124,80,26) and (166,102,80,26) hit boxes.
    const auto smallClassicHit = focusToggleActionHit(false, 164.f, 82.f, 136.f);
    expect(smallClassicHit.has_value() && smallClassicHit->left == 42.f && smallClassicHit->top == 124.f &&
               smallClassicHit->width == 80.f && smallClassicHit->height == 26.f,
           "classic small focus card preserves (42,124,80,26) hit box");
    const auto wideClassicHit = focusToggleActionHit(false, 340.f, 200.f, 115.f);
    expect(wideClassicHit.has_value() && wideClassicHit->left == 166.f && wideClassicHit->top == 102.f &&
               wideClassicHit->width == 80.f && wideClassicHit->height == 26.f,
           "classic wide focus card preserves (166,102,80,26) hit box");

    // Dropzone mode toggle pills meet >= 24x24 DIP target sizing across small, medium, and large cards.
    const auto dzSmall = dropzoneModeToggleRect(164.f, 164.f);
    expect(dzSmall.width >= 24.f && dzSmall.height >= 24.f, "small dropzone mode toggle pill is >= 24x24 DIP");
    expect(dzSmall.top > 112.f, "small dropzone mode toggle pill does not overlap drag-all area (y <= 112)");
    expect(dropzoneModeToggleHit(164.f, 164.f, 82.f, 115.f).has_value() &&
               dropzoneModeToggleHit(164.f, 164.f, 82.f, 139.f).has_value(),
           "small dropzone mode toggle pill hits full 24 DIP vertical span");

    const auto dzMedium = dropzoneModeToggleRect(340.f, 164.f);
    expect(dzMedium.width >= 24.f && dzMedium.height >= 24.f, "medium dropzone mode toggle pill is >= 24x24 DIP");
    expect(dropzoneModeToggleHit(340.f, 164.f, 196.f, dzMedium.top).has_value() &&
               dropzoneModeToggleHit(340.f, 164.f, 196.f, dzMedium.top + 24.f).has_value(),
           "medium dropzone mode toggle pill hits full 24 DIP vertical span");

    const auto dzLarge = dropzoneModeToggleRect(340.f, 344.f);
    expect(dzLarge.width >= 24.f && dzLarge.height >= 24.f, "large dropzone mode toggle pill is >= 24x24 DIP");
}

} // namespace

int main() {
    testDragThresholdAndCursor();
    testPressSpringConvergenceAndReducedMotion();
    testSnapSpringAndReducedMotion();
    testDemandDrivenIdleSchedulerAndDwmPacing();
    testBatch4RefreshCadenceAndDateRollover();
    testReducedMotionAndWaterGoalResolution();
    testWidgetRenderCircuitBreakerRecovery();
    testSmallCouiFocusZeroPhantomHitAndDropzoneTargets();
    std::cout << "[PASS] widget_interaction_test\n";
    return 0;
}
