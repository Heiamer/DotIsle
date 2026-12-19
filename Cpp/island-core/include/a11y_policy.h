#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace island::a11y {

// Static shader timings that keep crystal.hlsl aura energy at 0 and skip ripple waves
// without modifying the SHA-256-locked crystal.hlsl shader source.
inline constexpr float kCrystalStaticAge = 8.0f;
inline constexpr float kCrystalStaticRippleAge = 2.0f;

struct MotionInputs {
    bool animationEnabled = true;
    bool reduceMotionEnabled = false;
    bool persistentReducedMotion = false;
    bool systemClientAreaAnimation = true;
};

struct CrystalTiming {
    float age = kCrystalStaticAge;
    float rippleAge = kCrystalStaticRippleAge;
};

struct TimingConfig {
    bool autoDismiss = true;
    double multiplier = 1.0;

    static constexpr double kMinMultiplier = 1.0;
    static constexpr double kMaxMultiplier = 10.0;
};

struct ParsedSettings {
    bool animationEnabled = true;
    bool reduceMotionEnabled = false;
    TimingConfig timing{};
};

// Combines Animation, ReduceMotionEnabled, persistent reducedMotion, and Windows
// SPI_GETCLIENTAREAANIMATION into a single authoritative motionAllowed flag.
bool isMotionAllowed(const MotionInputs& inputs) noexcept;

// DotIsle app-level motion policy: only disables animations when the user explicitly
// turns off Animation or enables ReduceMotionEnabled / persistent.reduced_motion in
// DotIsle settings, never silently killed by Windows SPI_GETCLIENTAREAANIMATION.
bool isAppMotionAllowed(bool animationEnabled, bool reduceMotionEnabled, bool persistentReducedMotion) noexcept;

// Queries Windows SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION).
// Returns true on non-Windows platforms or if the OS query fails.
bool querySystemClientAreaAnimation() noexcept;

// Returns the cached SPI_GETCLIENTAREAANIMATION state.
bool systemClientAreaAnimation() noexcept;

// Re-queries SPI_GETCLIENTAREAANIMATION and updates the cached state.
// Returns true if the cached value changed.
bool refreshSystemClientAreaAnimation() noexcept;

// Overrides the cached system animation state (intended for deterministic unit tests).
void setSystemClientAreaAnimationForTest(bool enabled) noexcept;

// Clamps crystal shader age and rippleAge to static values when motion is disallowed.
CrystalTiming clampCrystalTiming(float age, float rippleAge, bool motionAllowed) noexcept;

// Clamps the user timing multiplier into [1.0, 10.0], treating NaN/Inf as 1.0.
double clampTimingMultiplier(double multiplier) noexcept;

// Computes the effective dismissal duration in milliseconds, or std::nullopt when
// auto-dismissal is disabled (WCAG 2.2 SC 2.2.1 Techniques G198 and G180).
std::optional<uint64_t> scaledDurationMs(uint64_t baseDurationMs, const TimingConfig& config) noexcept;

// Updater failure cards must remain open until explicitly dismissed by the user.
bool updaterShouldAutoDismissFailure() noexcept;

// Lightweight JSON reader for DotIsle settings.json (no WinRT dependency so it can be
// used directly by DotIsle.Updater as well as unit tests).
ParsedSettings parseSettingsJson(std::string_view json) noexcept;

// Shared pausable alert countdown timer implementing WCAG 2.2 SC 2.2.1 (G4, G180, G198).
class AlertTimer {
public:
    void start(uint64_t nowMs, uint64_t baseDurationMs, const TimingConfig& config, bool paused = false) noexcept;
    void cancel() noexcept;

    void setPaused(uint64_t nowMs, bool paused) noexcept;
    void updateConfig(uint64_t nowMs, const TimingConfig& config) noexcept;

    bool active() const noexcept { return active_; }
    bool paused() const noexcept { return paused_; }
    bool autoDismissEnabled() const noexcept { return autoDismiss_; }
    uint64_t baseDurationMs() const noexcept { return baseDurationMs_; }

    uint64_t remainingMs(uint64_t nowMs) const noexcept;
    bool expired(uint64_t nowMs) const noexcept;

    // Updates pause state at nowMs; if expired, cancels the timer and returns true.
    bool tick(uint64_t nowMs, bool paused) noexcept;

private:
    void advance(uint64_t nowMs) noexcept;

    bool active_ = false;
    bool autoDismiss_ = true;
    bool paused_ = false;
    double multiplier_ = 1.0;
    uint64_t baseDurationMs_ = 0;
    uint64_t remainingMs_ = 0;
    uint64_t lastUpdatedMs_ = 0;
};

} // namespace island::a11y
