// DotIsle System Volume / Brightness HUD & Quick Controls unit tests (portable C++23)
#include "system_hud.h"
#include <cmath>
#include <cstdio>

using namespace island::hud;

static int g_failures = 0;
#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

namespace {

class MockVolumeBackend final : public IVolumeBackend {
public:
    int level = 40;
    bool muted = false;
    bool supported = true;
    int setLevelCalls = 0;
    int setMutedCalls = 0;

    VolumeReading read() override { return VolumeReading{level, muted, supported}; }
    bool setLevel(int next) override {
        if (!supported) return false;
        level = std::clamp(next, 0, 100);
        ++setLevelCalls;
        return true;
    }
    bool setMuted(bool next) override {
        if (!supported) return false;
        muted = next;
        ++setMutedCalls;
        return true;
    }
};

class MockBrightnessBackend final : public IBrightnessBackend {
public:
    int level = 65;
    bool supported = true;
    BrightnessBackend backend = BrightnessBackend::Mock;
    int setLevelCalls = 0;

    BrightnessReading read() override { return BrightnessReading{level, supported, backend}; }
    bool setLevel(int next) override {
        if (!supported) return false;
        level = std::clamp(next, 0, 100);
        ++setLevelCalls;
        return true;
    }
};

} // namespace

int main() {
    // 1. Config clamping & string conversions
    {
        Config cfg{};
        cfg.durationMs = 100;
        cfg.stepPercent = 99;
        cfg.clamp();
        CHECK(cfg.durationMs == kMinDurationMs, "durationMs clamps to lower bound");
        CHECK(cfg.stepPercent == kMaxStepPercent, "stepPercent clamps to upper bound");

        cfg.durationMs = 99999;
        cfg.stepPercent = 0;
        cfg.clamp();
        CHECK(cfg.durationMs == kMaxDurationMs, "durationMs clamps to upper bound");
        CHECK(cfg.stepPercent == kMinStepPercent, "stepPercent clamps to lower bound");

        CHECK(kindToString(Kind::Volume) == L"volume", "kindToString volume");
        CHECK(kindToString(Kind::Brightness) == L"brightness", "kindToString brightness");
        CHECK(kindFromString(L"volume") == Kind::Volume, "kindFromString volume");
        CHECK(kindFromString(L"Brightness") == Kind::Brightness, "kindFromString Brightness");
        CHECK(backendToString(BrightnessBackend::Wmi) == L"wmi", "backendToString wmi");
        CHECK(backendToString(BrightnessBackend::DdcCi) == L"ddc", "backendToString ddc");
    }

    // 2. Baseline seeding does not trigger startup HUD; external volume change triggers HUD
    {
        MockVolumeBackend vol;
        MockBrightnessBackend bri;
        StateMachine sm;
        sm.setBackends(&vol, &bri);
        sm.refreshBaselineFromBackends();

        CHECK(!sm.hud().visible, "baseline refresh does not show HUD");
        CHECK(sm.system().volume == 40 && sm.system().volumeSupported, "baseline volume seeded");
        CHECK(sm.system().brightness == 65 && sm.system().brightnessSupported, "baseline brightness seeded");

        // External volume key pressed -> pops up Volume HUD
        CHECK(sm.onExternalVolumeChanged(52, false, 1000), "external volume change reported");
        CHECK(sm.hud().visible && sm.hud().kind == Kind::Volume, "volume HUD becomes visible");
        CHECK(sm.hud().level == 52 && !sm.hud().muted, "volume HUD shows new level");
        CHECK(sm.hud().expiresAtMs == 1000 + static_cast<uint64_t>(kDefaultDurationMs), "HUD expiry set");

        // Same value again does not re-trigger
        CHECK(!sm.onExternalVolumeChanged(52, false, 1100), "duplicate volume value ignored");

        // Smooth interpolation when updated while visible
        CHECK(sm.onExternalVolumeChanged(80, false, 1200), "subsequent volume change accepted");
        CHECK(sm.hud().level == 80, "target level updated to 80");
        CHECK(sm.hud().displayLevel < 80.f, "displayLevel lags smoothly before tick");
        CHECK(sm.tick(1216, 0.016f), "tick advances smooth displayLevel");
        CHECK(sm.hud().displayLevel > 52.f && sm.hud().displayLevel < 80.f, "displayLevel interpolates smoothly");

        // Expires after durationMs
        CHECK(sm.tick(1200 + static_cast<uint64_t>(kDefaultDurationMs), 0.016f), "HUD expires at deadline");
        CHECK(!sm.hud().visible && sm.hud().kind == Kind::None, "HUD hidden after expiration");
    }

    // 3. Interactive drag pauses auto-dismiss, wheel step adjusts volume/brightness, mute unmutes on volume > 0
    {
        MockVolumeBackend vol;
        MockBrightnessBackend bri;
        StateMachine sm;
        sm.setBackends(&vol, &bri);
        Config cfg{};
        cfg.stepPercent = 10;
        cfg.durationMs = 1500;
        sm.setConfig(cfg);
        sm.refreshBaselineFromBackends();

        CHECK(sm.toggleMute(2000), "toggleMute succeeds");
        CHECK(vol.muted && sm.system().muted && sm.hud().muted, "system & HUD muted");

        // Adjusting volume up automatically unmutes
        CHECK(sm.adjustVolumeByStep(1, 2100), "wheel step +1 adjusts volume by 10%");
        CHECK(vol.level == 50 && !vol.muted && !sm.system().muted, "volume stepped to 50 and unmuted");

        // Self-write echo within grace window does not double-bump sequence
        const uint64_t seqBeforeEcho = sm.hud().sequence;
        CHECK(sm.onExternalVolumeChanged(51, false, 2150), "echo updates level");
        CHECK(sm.hud().sequence == seqBeforeEcho, "self-write grace suppresses duplicate HUD re-activation");

        // Interacting pauses expiration
        sm.setInteracting(true, 2200);
        sm.tick(5000, 0.016f);
        CHECK(sm.hud().visible, "HUD stays visible while user is dragging/interacting");
        sm.setInteracting(false, 5000);
        sm.tick(6500, 0.016f);
        CHECK(!sm.hud().visible, "HUD dismisses after interaction ends and duration elapses");
    }

    // 4. Brightness control & safe degradation when unsupported
    {
        MockVolumeBackend vol;
        MockBrightnessBackend unsupportedBri;
        unsupportedBri.supported = false;
        unsupportedBri.backend = BrightnessBackend::None;

        StateMachine sm;
        sm.setBackends(&vol, &unsupportedBri);
        sm.refreshBaselineFromBackends();
        CHECK(!sm.system().brightnessSupported && sm.system().brightness == -1, "unsupported brightness detected");
        CHECK(!sm.setBrightness(80, 1000), "setBrightness safely returns false when unsupported");
        CHECK(!sm.adjustBrightnessByStep(1, 1000), "adjustBrightnessByStep safely returns false when unsupported");
        CHECK(!sm.hud().visible, "no HUD popped on unsupported brightness call");

        // Supported brightness backend
        MockBrightnessBackend supportedBri;
        supportedBri.level = 50;
        supportedBri.backend = BrightnessBackend::DdcCi;
        sm.setBackends(&vol, &supportedBri);
        sm.refreshBaselineFromBackends();
        CHECK(sm.system().brightnessSupported && sm.system().brightness == 50, "supported brightness loaded");
        CHECK(sm.setBrightness(75, 2000), "setBrightness updates backend");
        CHECK(supportedBri.level == 75 && sm.hud().visible && sm.hud().kind == Kind::Brightness,
              "brightness HUD visible");
        CHECK(sm.onExternalBrightnessChanged(30, 3000, BrightnessBackend::DdcCi), "external brightness change");
        CHECK(sm.hud().level == 30 && sm.system().brightness == 30, "brightness synced to 30");
    }

    // 5. Feature toggles (VolumeHudEnabled / BrightnessHudEnabled) & DND / Mic sync
    {
        StateMachine sm;
        SystemSnapshot init{};
        init.volume = 50;
        init.volumeSupported = true;
        init.brightness = 60;
        init.brightnessSupported = true;
        sm.seedBaseline(init);

        Config cfg{};
        cfg.volumeHudEnabled = false;
        cfg.brightnessHudEnabled = false;
        sm.setConfig(cfg);

        CHECK(sm.onExternalVolumeChanged(70, false, 1000), "volume state still updates when HUD disabled");
        CHECK(!sm.hud().visible, "volume HUD suppressed when VolumeHudEnabled=false");
        CHECK(sm.onExternalBrightnessChanged(80, 1100), "brightness state still updates when HUD disabled");
        CHECK(!sm.hud().visible, "brightness HUD suppressed when BrightnessHudEnabled=false");

        CHECK(!sm.system().dnd, "DND defaults off");
        CHECK(sm.toggleDnd() && sm.system().dnd, "toggleDnd turns DND on");
        CHECK(sm.setDnd(false) && !sm.system().dnd, "setDnd turns DND off");
        CHECK(!sm.setDnd(false), "redundant setDnd returns false");
        CHECK(sm.setMicMuted(true) && sm.system().micMuted, "micMuted updates");
    }

    // 6. Geometry & slider X-to-level conversion
    {
        const Rect hudTrack = HudCapsuleMetrics::sliderTrackBox(HudCapsuleMetrics::kWidth, HudCapsuleMetrics::kHeight);
        CHECK(hudTrack.width > 100.f, "HUD slider track has reasonable width");
        CHECK(levelFromSliderX(hudTrack, hudTrack.left - 20.f) == 0, "left of track clamps to 0");
        CHECK(levelFromSliderX(hudTrack, hudTrack.left + hudTrack.width * 0.5f) == 50, "center of track maps to 50");
        CHECK(levelFromSliderX(hudTrack, hudTrack.left + hudTrack.width + 20.f) == 100, "right of track clamps to 100");

        const auto pills =
            QuickControlsMetrics::togglePills(QuickControlsMetrics::kCardWidth, QuickControlsMetrics::kCardHeight);
        CHECK(pills[0].left + pills[0].width < pills[1].left, "quick toggle pills 0 and 1 do not overlap");
        CHECK(pills[1].left + pills[1].width < pills[2].left, "quick toggle pills 1 and 2 do not overlap");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "system_hud_test FAILED with %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("system_hud_test PASSED (all checks)\n");
    return 0;
}
