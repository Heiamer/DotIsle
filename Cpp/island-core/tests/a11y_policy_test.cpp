#include "a11y_policy.h"
#include "music.h"

#include <cmath>
#include <cstdio>
#include <limits>

using namespace island::a11y;

static int g_failures = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

int main() {
    // 1. Motion policy truth table (Animation, ReduceMotionEnabled, persistentReducedMotion, SPI_GETCLIENTAREAANIMATION)
    {
        CHECK(isMotionAllowed({true, false, false, true}), "motion allowed when all enabled and reduce-motion off");
        CHECK(!isMotionAllowed({false, false, false, true}), "motion disallowed when Animation is false");
        CHECK(!isMotionAllowed({true, true, false, true}), "motion disallowed when ReduceMotionEnabled is true");
        CHECK(!isMotionAllowed({true, false, true, true}), "motion disallowed when persistentReducedMotion is true");
        CHECK(!isMotionAllowed({true, false, false, false}),
              "motion disallowed when SPI_GETCLIENTAREAANIMATION is false");
        CHECK(!isMotionAllowed({false, true, true, false}), "motion disallowed when all disable flags active");
    }

    // 2. Runtime system animation state override and refresh
    {
        setSystemClientAreaAnimationForTest(false);
        CHECK(!systemClientAreaAnimation(), "cached systemClientAreaAnimation reflects false");
        CHECK(!isMotionAllowed({true, false, false, systemClientAreaAnimation()}),
              "motionAllowed false when cached OS setting false");
        setSystemClientAreaAnimationForTest(true);
        CHECK(systemClientAreaAnimation(), "cached systemClientAreaAnimation reflects true");
        CHECK(isMotionAllowed({true, false, false, systemClientAreaAnimation()}),
              "motionAllowed true when cached OS setting true");
    }

    // 3. Crystal shader timing clamp (keeps crystal.hlsl energy==0 and skips rippleAge<0.820)
    {
        const auto allowed = clampCrystalTiming(1.25f, 0.35f, true);
        CHECK(std::abs(allowed.age - 1.25f) < 1e-5f, "crystal age preserved when motion allowed");
        CHECK(std::abs(allowed.rippleAge - 0.35f) < 1e-5f, "crystal rippleAge preserved when motion allowed");

        const auto clamped = clampCrystalTiming(1.25f, 0.35f, false);
        CHECK(clamped.age >= 8.0f, "crystal age clamped >= 8.0 when motion disallowed");
        CHECK(clamped.rippleAge >= 0.820f, "crystal rippleAge clamped >= 0.820 when motion disallowed");
    }

    // 4. Timing multiplier clamping and scaledDurationMs (WCAG 2.2 SC 2.2.1 G180 & G198)
    {
        CHECK(clampTimingMultiplier(0.5) == 1.0, "multiplier below 1.0 clamps to 1.0");
        CHECK(clampTimingMultiplier(1.0) == 1.0, "multiplier 1.0 preserved");
        CHECK(clampTimingMultiplier(5.5) == 5.5, "multiplier 5.5 preserved");
        CHECK(clampTimingMultiplier(10.0) == 10.0, "multiplier 10.0 preserved");
        CHECK(clampTimingMultiplier(25.0) == 10.0, "multiplier above 10.0 clamps to 10.0");
        CHECK(clampTimingMultiplier(std::numeric_limits<double>::quiet_NaN()) == 1.0, "NaN multiplier clamps to 1.0");
        CHECK(clampTimingMultiplier(std::numeric_limits<double>::infinity()) == 1.0, "Inf multiplier clamps to 1.0");

        const auto d1 = scaledDurationMs(1600, TimingConfig{true, 1.0});
        CHECK(d1.has_value() && *d1 == 1600, "1x BottomHint duration stays 1600ms");

        const auto d10 = scaledDurationMs(8000, TimingConfig{true, 10.0});
        CHECK(d10.has_value() && *d10 == 80000, "10x OTP/todo duration scales to 80000ms");

        const auto dOff = scaledDurationMs(3000, TimingConfig{false, 10.0});
        CHECK(!dOff.has_value(), "autoDismiss=false returns nullopt");
    }

    // 5. AlertTimer: 1x default expiry
    {
        AlertTimer timer;
        timer.start(1000, 2500, TimingConfig{true, 1.0}, false);
        CHECK(timer.active(), "timer active after start");
        CHECK(timer.remainingMs(1000) == 2500, "full remainingMs at start");
        CHECK(!timer.expired(3499), "not expired 1ms before deadline");
        CHECK(timer.expired(3500), "expired at exact deadline");
        CHECK(timer.tick(3500, false), "tick returns true on expiry");
        CHECK(!timer.active(), "timer inactive after expiry");
    }

    // 6. AlertTimer: 10x multiplier expiry for all 9 alert base durations
    {
        const uint64_t baseDurations[] = {1600, 2500, 2600, 3000, 5000, 6500, 8000};
        for (uint64_t base : baseDurations) {
            AlertTimer timer;
            timer.start(5000, base, TimingConfig{true, 10.0}, false);
            CHECK(!timer.expired(5000 + base * 10 - 1), "10x timer not expired early");
            CHECK(timer.expired(5000 + base * 10), "10x timer expires at 10x base duration");
        }
    }

    // 7. AlertTimer: auto-dismiss disabled never expires (WCAG 2.2 SC 2.2.1 G198)
    {
        AlertTimer timer;
        timer.start(1000, 1600, TimingConfig{false, 1.0}, false);
        CHECK(timer.active(), "timer active when autoDismiss=false");
        CHECK(!timer.autoDismissEnabled(), "autoDismissEnabled reports false");
        CHECK(!timer.expired(1000 + 3600000), "never expires even after 1 hour");
        CHECK(!timer.tick(1000 + 3600000, false), "tick returns false when autoDismiss=false");
        CHECK(timer.active(), "still active until explicitly cancelled");
        timer.cancel();
        CHECK(!timer.active(), "cancel deactivates timer");
    }

    // 8. AlertTimer: hover/focus pause freezes countdown and resumes cleanly (WCAG 2.2 SC 2.2.1 G4)
    {
        AlertTimer timer;
        timer.start(1000, 3000, TimingConfig{true, 1.0}, false);
        // 1000ms elapses -> 2000ms remaining, then pointer hovers
        timer.setPaused(2000, true);
        CHECK(timer.paused(), "timer reports paused");
        CHECK(timer.remainingMs(2000) == 2000, "2000ms remaining at pause");
        // Stay hovered for 30 seconds -> must not expire and remaining stays 2000ms
        CHECK(!timer.expired(32000), "does not expire while hovered");
        CHECK(!timer.tick(32000, true), "tick does not expire while hovered");
        CHECK(timer.remainingMs(32000) == 2000, "remainingMs frozen while paused");
        // Pointer leaves at 32000ms -> resumes with 2000ms remaining (expires at 34000ms)
        timer.setPaused(32000, false);
        CHECK(!timer.paused(), "timer reports unpaused after leave");
        CHECK(!timer.expired(33999), "not expired 1ms before resumed deadline");
        CHECK(timer.expired(34000), "expires cleanly 2000ms after unpause");
        CHECK(timer.tick(34000, false), "tick expires cleanly after unpause");
    }

    // 9. AlertTimer: live updateConfig (disabling auto-dismiss or scaling multiplier mid-flight)
    {
        AlertTimer timer;
        timer.start(1000, 3000, TimingConfig{true, 1.0}, false);
        // At t=2000 (2000ms left at 1x), user increases multiplier to 5x -> 10000ms left
        timer.updateConfig(2000, TimingConfig{true, 5.0});
        CHECK(timer.remainingMs(2000) == 10000, "remaining time rescales proportionally to 5x");
        CHECK(!timer.expired(11999), "not expired before rescaled deadline");
        CHECK(timer.expired(12000), "expires at rescaled deadline");

        // User turns off auto-dismiss mid-flight
        timer.updateConfig(5000, TimingConfig{false, 5.0});
        CHECK(!timer.expired(999999), "mid-flight autoDismiss=false prevents expiry");
    }

    // 10. Updater failure policy never auto-dismisses
    { CHECK(!updaterShouldAutoDismissFailure(), "updater failure cards must not auto-dismiss"); }

    // 11. Lightweight settings.json parser for DotIsle.Updater
    {
        const auto s1 = parseSettingsJson(R"({
            "Animation": false,
            "ReduceMotionEnabled": true,
            "AlertAutoDismissEnabled": false,
            "AlertTimingMultiplier": 8.5
        })");
        CHECK(!s1.animationEnabled, "parses Animation=false");
        CHECK(s1.reduceMotionEnabled, "parses ReduceMotionEnabled=true");
        CHECK(!s1.timing.autoDismiss, "parses AlertAutoDismissEnabled=false");
        CHECK(std::abs(s1.timing.multiplier - 8.5) < 1e-6, "parses AlertTimingMultiplier=8.5");

        const auto s2 = parseSettingsJson(R"({"AlertTimingMultiplier": 42})");
        CHECK(s2.animationEnabled, "default Animation=true when omitted");
        CHECK(!s2.reduceMotionEnabled, "default ReduceMotionEnabled=false when omitted");
        CHECK(s2.timing.autoDismiss, "default AlertAutoDismissEnabled=true when omitted");
        CHECK(s2.timing.multiplier == 10.0, "clamps parsed multiplier > 10 to 10.0");

        const auto s3 = parseSettingsJson("");
        CHECK(s3.animationEnabled && !s3.reduceMotionEnabled && s3.timing.autoDismiss && s3.timing.multiplier == 1.0,
              "empty JSON yields safe backwards-compatible defaults");
    }

    // 12. App-level motion policy (independent of Windows SPI_GETCLIENTAREAANIMATION)
    {
        setSystemClientAreaAnimationForTest(false);
        CHECK(!systemClientAreaAnimation(),
              "OS SPI_GETCLIENTAREAANIMATION simulated as false (Best Performance / RDP)");
        CHECK(isAppMotionAllowed(true, false, false),
              "app motion stays enabled when SPI_GETCLIENTAREAANIMATION is false");
        CHECK(!isAppMotionAllowed(false, false, false), "app motion disabled when Animation=false");
        CHECK(!isAppMotionAllowed(true, true, false), "app motion disabled when ReduceMotionEnabled=true");
        CHECK(!isAppMotionAllowed(true, false, true), "app motion disabled when persistent.reduced_motion=true");
        setSystemClientAreaAnimationForTest(true);
        CHECK(isAppMotionAllowed(true, false, false),
              "app motion enabled when user enables animation and reduce-motion is off");
    }

    // 13. WCAG 2.2 SC 2.5.8 Target Size (Minimum >= 24x24 DIP) & zero overlap for expanded card controls
    {
        auto overlaps = [](const island::Box& a, const island::Box& b) {
            return a.left < b.left + b.width - 0.01f && a.left + a.width > b.left + 0.01f &&
                   a.top < b.top + b.height - 0.01f && a.top + a.height > b.top + 0.01f;
        };
        const float w = island::ActivityLayout::width;
        const float h = island::ActivityLayout::height;
        const auto closeHit = island::ActivityLayout::closeHitBox(w);
        const auto inboxMarkHit = island::ActivityLayout::inboxMarkAllHitBox(w);
        const auto inboxFooterHit = island::ActivityLayout::inboxFooterHitBox(w, h);
        const auto inboxDismissHit = island::ActivityLayout::inboxRowDismissHitBox(w, 0);
        const auto clipPauseHit = island::ActivityLayout::clipboardPauseHitBox(w);
        const auto clipClearHit = island::ActivityLayout::clipboardClearHitBox(w);
        const auto clipPinHit = island::ActivityLayout::clipboardPinHitBox(w, 0);
        const auto clipDelHit = island::ActivityLayout::clipboardDeleteHitBox(w, 0);
        const auto aiAppr = island::ActivityLayout::aiSessionRowGeometry(w, 0, true, true);
        const auto aiNorm = island::ActivityLayout::aiSessionRowGeometry(w, 0, false, true);
        const auto imRow = island::ActivityLayout::imRowGeometry(w, 0, true);
        const auto shelfChip = island::ActivityLayout::shelfChipBox(w, h, 0, 4);
        const auto shelfRemHit = island::ActivityLayout::shelfChipRemoveHitBox(shelfChip);

        const island::Box targets[] = {
            inboxMarkHit,       inboxFooterHit,       inboxDismissHit,   aiAppr.approveHitBox, aiAppr.rejectHitBox,
            aiAppr.focusHitBox, aiNorm.dismissHitBox, imRow.focusHitBox, imRow.readHitBox,     clipPauseHit,
            clipClearHit,       clipPinHit,           clipDelHit,        shelfRemHit};
        for (const auto& t : targets) {
            CHECK(t.width >= island::kMinHitTargetDip - 0.01f && t.height >= island::kMinHitTargetDip - 0.01f,
                  "expanded card control hit box must meet WCAG 2.2 SC 2.5.8 >= 24x24 DIP");
        }
        CHECK(!overlaps(inboxMarkHit, closeHit), "inboxMarkAllHitBox must not overlap closeHitBox");
        CHECK(!overlaps(clipPauseHit, clipClearHit), "clipboardPauseHitBox must not overlap clipboardClearHitBox");
        CHECK(!overlaps(clipClearHit, closeHit), "clipboardClearHitBox must not overlap closeHitBox");
        CHECK(!overlaps(clipPinHit, clipDelHit), "clipboardPinHitBox must not overlap clipboardDeleteHitBox");
        CHECK(!overlaps(aiAppr.approveHitBox, aiAppr.rejectHitBox),
              "AI Session approveHitBox must not overlap rejectHitBox");
        CHECK(!overlaps(aiAppr.rejectHitBox, aiAppr.focusHitBox),
              "AI Session rejectHitBox must not overlap focusHitBox");
        CHECK(!overlaps(aiNorm.focusHitBox, aiNorm.dismissHitBox),
              "AI Session focusHitBox must not overlap dismissHitBox");
        CHECK(!overlaps(imRow.focusHitBox, imRow.readHitBox), "IM focusHitBox must not overlap readHitBox");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "a11y_policy_test FAILED with %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("a11y_policy_test PASSED (all 13 suites)\n");
    return 0;
}
