#include "island_interaction.h"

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

void testCursorResolution() {
    using namespace island::island_interaction;
    expect(resolveIslandCursor(true) == IslandCursorKind::Hand, "interactive target must resolve to Hand cursor");
    expect(resolveIslandCursor(false) == IslandCursorKind::Arrow, "blank client area must resolve to Arrow cursor");
}

void testButtonPressCompressionAndRebound() {
    using namespace island::island_interaction;

    // App motion policy must remain allowed even if Windows SPI_GETCLIENTAREAANIMATION is false.
    island::a11y::setSystemClientAreaAnimationForTest(false);
    const bool motionOn = island::a11y::isAppMotionAllowed(true, false, false);
    expect(motionOn, "isAppMotionAllowed must ignore SPI_GETCLIENTAREAANIMATION");

    ButtonSpringBank bank;
    const uint64_t closeKey = ButtonSpringBank::kCloseButtonKeyBase + 1;
    const uint64_t pillKey = ButtonSpringBank::kPillButtonKeyBase + 42;

    // Initial rest state should be settled at 1.0.
    bank.beginFrame(0.0, motionOn);
    const float closeRest = bank.sampleButton(closeKey, false, ButtonPressSpring::kClosePressedScale);
    const float pillRest = bank.sampleButton(pillKey, false, ButtonPressSpring::kPillPressedScale);
    expect(std::fabs(closeRest - 1.0f) < 1e-5f, "close button starts at rest scale 1.0");
    expect(std::fabs(pillRest - 1.0f) < 1e-5f, "pill button starts at rest scale 1.0");
    expect(!bank.hasActiveSprings(), "rest springs must not keep frame loop active");

    // Press close button: smoothly compresses toward 0.89 without snapping instantly; pill stays at 1.0.
    bank.beginFrame(0.01, motionOn);
    const float closeDownStart = bank.sampleButton(closeKey, true, ButtonPressSpring::kClosePressedScale);
    const float pillStillRest = bank.sampleButton(pillKey, false, ButtonPressSpring::kPillPressedScale);
    expect(std::fabs(closeDownStart - 1.0f) < 1e-3f, "press starts smoothly from 1.0 without instant snap");
    expect(std::fabs(pillStillRest - 1.0f) < 1e-5f, "independent pill slot unaffected by close press");
    expect(bank.hasActiveSprings(), "press transition must keep frame loop active");

    bank.beginFrame(0.04, motionOn);
    const float closeMid = bank.sampleButton(closeKey, true, ButtonPressSpring::kClosePressedScale);
    expect(closeMid < 0.99f && closeMid > 0.89f, "close button compresses smoothly toward 0.89");
    expect(bank.hasActiveSprings(), "compressing button keeps frame loop active");

    bank.beginFrame(0.50, motionOn);
    const float closeHeld = bank.sampleButton(closeKey, true, ButtonPressSpring::kClosePressedScale);
    expect(std::fabs(closeHeld - 0.89f) < 1e-3f, "close button converges to 0.89 while held");

    // Release close button: underdamped spring rebounds smoothly past 1.0 and settles back to 1.0.
    bank.beginFrame(0.51, motionOn);
    (void)bank.sampleButton(closeKey, false, ButtonPressSpring::kClosePressedScale);
    expect(bank.hasActiveSprings(), "release rebound must keep frame loop active");

    bool sawOvershoot = false;
    for (int i = 1; i <= 40; ++i) {
        const double t = 0.51 + i * 0.01;
        bank.beginFrame(t, motionOn);
        const float sc = bank.sampleButton(closeKey, false, ButtonPressSpring::kClosePressedScale);
        if (sc > 1.001f) {
            sawOvershoot = true;
        }
        expect(sc >= 0.85f && sc <= 1.05f, "rebound scale stays within bounded envelope");
    }
    expect(sawOvershoot, "underdamped release should produce gentle rebound overshoot past 1.0");

    bank.beginFrame(1.80, motionOn);
    const float closeSettled = bank.sampleButton(closeKey, false, ButtonPressSpring::kClosePressedScale);
    expect(std::fabs(closeSettled - 1.0f) < 1e-3f, "released close button settles at 1.0");
    expect(!bank.hasActiveSprings(), "settled rebound must release frame loop activity");

    // Press and release pill button (0.96 -> 1.0).
    bank.beginFrame(2.00, motionOn);
    (void)bank.sampleButton(pillKey, true, ButtonPressSpring::kPillPressedScale);
    bank.beginFrame(2.04, motionOn);
    const float pillMid = bank.sampleButton(pillKey, true, ButtonPressSpring::kPillPressedScale);
    expect(pillMid < 0.995f && pillMid > 0.96f, "pill button compresses smoothly toward 0.96");
    bank.beginFrame(2.50, motionOn);
    const float pillHeld = bank.sampleButton(pillKey, true, ButtonPressSpring::kPillPressedScale);
    expect(std::fabs(pillHeld - 0.96f) < 1e-3f, "pill button converges to 0.96 while held");
    bank.beginFrame(2.51, motionOn);
    (void)bank.sampleButton(pillKey, false, ButtonPressSpring::kPillPressedScale);
    expect(bank.hasActiveSprings(), "pill release rebound keeps frame loop active");
    bank.beginFrame(3.80, motionOn);
    const float pillSettled = bank.sampleButton(pillKey, false, ButtonPressSpring::kPillPressedScale);
    expect(std::fabs(pillSettled - 1.0f) < 1e-3f, "released pill button settles cleanly at 1.0");
    expect(!bank.hasActiveSprings(), "settled pill spring releases frame loop activity");
}

void testReducedMotionSnap() {
    using namespace island::island_interaction;

    const bool reducedBySetting = island::a11y::isAppMotionAllowed(true, true, false);
    const bool reducedByPersistent = island::a11y::isAppMotionAllowed(true, false, true);
    const bool disabledByToggle = island::a11y::isAppMotionAllowed(false, false, false);
    expect(!reducedBySetting && !reducedByPersistent && !disabledByToggle,
           "reduced motion or disabled animation must return false from isAppMotionAllowed");

    ButtonSpringBank bank;
    const uint64_t closeKey = ButtonSpringBank::kCloseButtonKeyBase + 0;
    const uint64_t pillKey = ButtonSpringBank::kPillButtonKeyBase + 10;

    bank.beginFrame(5.0, reducedBySetting);
    const float closeSnap = bank.sampleButton(closeKey, true, ButtonPressSpring::kClosePressedScale);
    const float pillSnap = bank.sampleButton(pillKey, true, ButtonPressSpring::kPillPressedScale);
    expect(std::fabs(closeSnap - 0.89f) < 1e-5f, "reduced motion snaps close button immediately to 0.89");
    expect(std::fabs(pillSnap - 0.96f) < 1e-5f, "reduced motion snaps pill button immediately to 0.96");
    expect(!bank.hasActiveSprings(), "reduced motion press must not keep frame loop active");

    bank.beginFrame(5.05, reducedByPersistent);
    const float closeRel = bank.sampleButton(closeKey, false, ButtonPressSpring::kClosePressedScale);
    const float pillRel = bank.sampleButton(pillKey, false, ButtonPressSpring::kPillPressedScale);
    expect(std::fabs(closeRel - 1.0f) < 1e-5f, "reduced motion snaps close button immediately back to 1.0");
    expect(std::fabs(pillRel - 1.0f) < 1e-5f, "reduced motion snaps pill button immediately back to 1.0");
    expect(!bank.hasActiveSprings(), "reduced motion release must not keep frame loop active");
}

void testDwmRefreshClampingAndFallback() {
    using namespace island::island_interaction;

    constexpr uint64_t kQpcFreq = 10'000'000ull; // 10 MHz standard Windows QPC frequency

    // 60Hz DWM -> 16.666667ms
    const int64_t ns60 = resolveActiveFrameIntervalNs(166'667ull, kQpcFreq, 60u);
    expect(std::llabs(ns60 - kMaxFrameIntervalNs) <= 100, "60Hz DWM period resolves to ~16.67ms");

    // 90Hz DWM -> ~11.111111ms
    const int64_t ns90 = resolveActiveFrameIntervalNs(111'111ull, kQpcFreq, 60u);
    expect(ns90 > 11'000'000 && ns90 < 11'250'000, "90Hz DWM period resolves to ~11.11ms");

    // 120Hz DWM -> 8.333333ms
    const int64_t ns120 = resolveActiveFrameIntervalNs(83'333ull, kQpcFreq, 60u);
    expect(std::llabs(ns120 - kMinFrameIntervalNs) <= 100, "120Hz DWM period resolves to ~8.33ms");

    // 240Hz DWM clamps to 120Hz ceiling
    const int64_t ns240 = resolveActiveFrameIntervalNs(41'667ull, kQpcFreq, 240u);
    expect(ns240 == kMinFrameIntervalNs, "240Hz DWM period clamps to 120Hz ceiling");

    // 30Hz DWM clamps to 60Hz floor
    const int64_t ns30 = resolveActiveFrameIntervalNs(333'333ull, kQpcFreq, 30u);
    expect(ns30 == kMaxFrameIntervalNs, "30Hz DWM period clamps to 60Hz floor");

    // DWM failure (qpcRefreshPeriod == 0) falls back to monitor Hz clamped to [60Hz, 120Hz]
    expect(resolveActiveFrameIntervalNs(0ull, kQpcFreq, 120u) == kMinFrameIntervalNs,
           "DWM failure falls back to 120Hz monitor refresh");
    expect(resolveActiveFrameIntervalNs(0ull, kQpcFreq, 144u) == kMinFrameIntervalNs,
           "DWM failure with 144Hz monitor clamps to 120Hz");
    expect(resolveActiveFrameIntervalNs(0ull, kQpcFreq, 48u) == kMaxFrameIntervalNs,
           "DWM failure with 48Hz monitor clamps to 60Hz");

    // Both DWM and monitor unavailable -> safe 60Hz fallback
    expect(resolveActiveFrameIntervalNs(0ull, 0ull, 0u) == kMaxFrameIntervalNs,
           "unavailable DWM and monitor refresh falls back to 60Hz");
}

void testIdleWaitSelection() {
    using namespace island::island_interaction;

    // Completely idle: no waitable timer armed, INFINITE MsgWait timeout (zero 5Hz wakeups).
    const auto idlePlan = computeIdleWaitPlan(IdleWaitInputs{
        .hasActiveAnimation = false,
        .hasPendingDelay = false,
        .hasStandby1Hz = false,
        .hasRenderRetry = false,
        .nextDeadlineNs = 0,
    });
    expect(!idlePlan.armWaitableTimer, "idle loop must not arm waitable timer");
    expect(idlePlan.timerDueNs == 0, "idle loop timerDueNs must be 0");
    expect(idlePlan.msgWaitTimeoutMs == kInfiniteWaitMs, "idle loop must wait with INFINITE timeout");

    // Active animation: arm waitable timer for exact DWM frame interval, MsgWait uses INFINITE.
    const auto animPlan = computeIdleWaitPlan(IdleWaitInputs{
        .hasActiveAnimation = true,
        .hasPendingDelay = false,
        .hasStandby1Hz = false,
        .hasRenderRetry = false,
        .nextDeadlineNs = kMinFrameIntervalNs,
    });
    expect(animPlan.armWaitableTimer, "active animation must arm waitable timer");
    expect(animPlan.timerDueNs == kMinFrameIntervalNs, "active animation due time matches DWM interval");
    expect(animPlan.msgWaitTimeoutMs == kInfiniteWaitMs, "timed wait delegates wake to waitable timer");

    // Pending hover/edge delay: arm waitable timer for delay deadline.
    const auto delayPlan = computeIdleWaitPlan(IdleWaitInputs{
        .hasActiveAnimation = false,
        .hasPendingDelay = true,
        .hasStandby1Hz = false,
        .hasRenderRetry = false,
        .nextDeadlineNs = 160'000'000,
    });
    expect(delayPlan.armWaitableTimer, "pending hover/edge delay must arm waitable timer");
    expect(delayPlan.timerDueNs == 160'000'000, "pending delay due time preserved");

    // 1Hz standby clock/load update: arm waitable timer.
    const auto standbyPlan = computeIdleWaitPlan(IdleWaitInputs{
        .hasActiveAnimation = false,
        .hasPendingDelay = false,
        .hasStandby1Hz = true,
        .hasRenderRetry = false,
        .nextDeadlineNs = 1'000'000'000,
    });
    expect(standbyPlan.armWaitableTimer, "1Hz standby update must arm waitable timer");
    expect(standbyPlan.timerDueNs == 1'000'000'000, "1Hz standby due time preserved");

    // Overdue deadline clamps to positive minimum (100ns = 1 Win32 100ns tick).
    const auto overduePlan = computeIdleWaitPlan(IdleWaitInputs{
        .hasActiveAnimation = false,
        .hasPendingDelay = false,
        .hasStandby1Hz = false,
        .hasRenderRetry = true,
        .nextDeadlineNs = -5000,
    });
    expect(overduePlan.armWaitableTimer, "render retry must arm waitable timer");
    expect(overduePlan.timerDueNs == 100, "overdue deadline clamps to 100ns minimum");
}

void testRowActionButtonSprings() {
    using namespace island::island_interaction;

    island::a11y::setSystemClientAreaAnimationForTest(false);
    const bool motionOn = island::a11y::isAppMotionAllowed(true, false, false);
    expect(motionOn, "row action springs remain allowed when app motion is enabled");

    auto makeRowKey = [](uint64_t cardTag, int visibleRow, uint64_t actionSlot) noexcept {
        return 0x30000ull | ((cardTag & 0xFFull) << 8) | ((static_cast<uint64_t>(visibleRow) & 0xFull) << 4) |
               (actionSlot & 0xFull);
    };

    const uint64_t aiApproveKey = makeRowKey(1, 0, 0);
    const uint64_t aiRejectKey = makeRowKey(1, 0, 1);
    const uint64_t imFocusKey = makeRowKey(2, 1, 0);
    const uint64_t shelfRemoveKey = makeRowKey(3, 2, 0);
    const uint64_t clipPinKey = makeRowKey(4, 0, 0);
    const uint64_t clipDelKey = makeRowKey(4, 0, 1);
    const uint64_t inboxDismissKey = makeRowKey(5, 0, 0);

    // Keys must be distinct from close/pill key bases and from each other.
    expect(aiApproveKey != aiRejectKey && aiApproveKey != imFocusKey && shelfRemoveKey != clipPinKey &&
               clipPinKey != clipDelKey && inboxDismissKey != shelfRemoveKey,
           "row button spring keys must be unique per card, visible row, and action");

    struct RowSpringCase {
        uint64_t key;
        double pressedScale;
    };
    const RowSpringCase cases[] = {
        {aiApproveKey, ButtonPressSpring::kPillPressedScale},
        {imFocusKey, ButtonPressSpring::kPillPressedScale},
        {shelfRemoveKey, ButtonPressSpring::kClosePressedScale},
        {clipPinKey, ButtonPressSpring::kClosePressedScale},
        {clipDelKey, ButtonPressSpring::kClosePressedScale},
        {inboxDismissKey, ButtonPressSpring::kClosePressedScale},
    };

    ButtonSpringBank bank;
    double t = 0.0;
    for (const auto& c : cases) {
        bank.beginFrame(t, motionOn);
        const float rest = bank.sampleButton(c.key, false, c.pressedScale);
        expect(std::fabs(rest - 1.0f) < 1e-5f, "row action button starts at rest scale 1.0");

        t += 0.01;
        bank.beginFrame(t, motionOn);
        (void)bank.sampleButton(c.key, true, c.pressedScale);
        expect(bank.hasActiveSprings(), "row action press activates ButtonSpringBank");

        t += 0.04;
        bank.beginFrame(t, motionOn);
        const float mid = bank.sampleButton(c.key, true, c.pressedScale);
        expect(mid < 0.995f && mid > static_cast<float>(c.pressedScale) - 0.01f,
               "row action button compresses smoothly on pointer down");

        t += 0.45;
        bank.beginFrame(t, motionOn);
        const float held = bank.sampleButton(c.key, true, c.pressedScale);
        expect(std::fabs(held - static_cast<float>(c.pressedScale)) < 2e-3f,
               "row action button converges to pressedScale while held");

        // Release -> underdamped rebound past 1.0 and settle back to 1.0.
        t += 0.01;
        bank.beginFrame(t, motionOn);
        (void)bank.sampleButton(c.key, false, c.pressedScale);
        expect(bank.hasActiveSprings(), "row action release activates rebound spring");

        bool sawOvershoot = false;
        for (int i = 1; i <= 40; ++i) {
            t += 0.01;
            bank.beginFrame(t, motionOn);
            const float sc = bank.sampleButton(c.key, false, c.pressedScale);
            if (sc > 1.0005f) sawOvershoot = true;
            expect(sc >= 0.85f && sc <= 1.05f, "row action rebound stays bounded");
        }
        expect(sawOvershoot, "row action release rebounds with gentle overshoot past 1.0");

        t += 1.20;
        bank.beginFrame(t, motionOn);
        const float settled = bank.sampleButton(c.key, false, c.pressedScale);
        expect(std::fabs(settled - 1.0f) < 1e-3f, "row action button settles cleanly at 1.0");
    }
}

} // namespace

int main() {
    testCursorResolution();
    testButtonPressCompressionAndRebound();
    testReducedMotionSnap();
    testRowActionButtonSprings();
    testDwmRefreshClampingAndFallback();
    testIdleWaitSelection();
    std::cout << "[PASS] island_interaction_test\n";
    return 0;
}
