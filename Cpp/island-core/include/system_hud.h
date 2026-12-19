#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace island::hud {

inline constexpr int kDefaultDurationMs = 2200;
inline constexpr int kMinDurationMs = 800;
inline constexpr int kMaxDurationMs = 8000;

inline constexpr int kDefaultStepPercent = 5;
inline constexpr int kMinStepPercent = 1;
inline constexpr int kMaxStepPercent = 20;

enum class Kind { None, Volume, Brightness };

enum class BrightnessBackend { None, Wmi, DdcCi, Mock };

struct Config {
    bool volumeHudEnabled = true;
    bool brightnessHudEnabled = true;
    bool quickControlsEnabled = true;
    int durationMs = kDefaultDurationMs;
    int stepPercent = kDefaultStepPercent;

    void clamp() {
        durationMs = std::clamp(durationMs, kMinDurationMs, kMaxDurationMs);
        stepPercent = std::clamp(stepPercent, kMinStepPercent, kMaxStepPercent);
    }

    bool operator==(const Config&) const = default;
};

struct VolumeReading {
    int level = -1; // 0..100, -1 if unavailable
    bool muted = false;
    bool supported = false;

    bool operator==(const VolumeReading&) const = default;
};

struct BrightnessReading {
    int level = -1; // 0..100, -1 if unavailable
    bool supported = false;
    BrightnessBackend backend = BrightnessBackend::None;

    bool operator==(const BrightnessReading&) const = default;
};

struct SystemSnapshot {
    int volume = -1;
    bool muted = false;
    bool volumeSupported = false;

    int brightness = -1;
    bool brightnessSupported = false;
    BrightnessBackend brightnessBackend = BrightnessBackend::None;

    bool dnd = false;
    bool micMuted = false;

    bool operator==(const SystemSnapshot&) const = default;
};

struct HudViewState {
    Kind kind = Kind::None;
    bool visible = false;
    int level = 0;            // Target 0..100
    float displayLevel = 0.f; // Smoothly interpolated 0..100
    bool muted = false;
    bool interacting = false;
    uint64_t shownAtMs = 0;
    uint64_t expiresAtMs = 0;
    uint64_t sequence = 0;

    bool operator==(const HudViewState&) const = default;
};

class IVolumeBackend {
public:
    virtual ~IVolumeBackend() = default;
    virtual VolumeReading read() = 0;
    virtual bool setLevel(int level) = 0;
    virtual bool setMuted(bool muted) = 0;
};

class IBrightnessBackend {
public:
    virtual ~IBrightnessBackend() = default;
    virtual BrightnessReading read() = 0;
    virtual bool setLevel(int level) = 0;
};

std::wstring kindToString(Kind kind);
Kind kindFromString(std::wstring_view text);
std::wstring backendToString(BrightnessBackend backend);

// Pure state machine decoupling HUD presentation, smoothing, auto-dismiss,
// self-write echo suppression, and quick-control bidirectional state sync from UI/OS APIs.
class StateMachine {
public:
    StateMachine() = default;

    void setBackends(IVolumeBackend* volumeBackend, IBrightnessBackend* brightnessBackend) noexcept {
        volumeBackend_ = volumeBackend;
        brightnessBackend_ = brightnessBackend;
    }

    void setConfig(Config cfg);
    const Config& config() const noexcept { return config_; }
    const SystemSnapshot& system() const noexcept { return system_; }
    const HudViewState& hud() const noexcept { return hud_; }
    uint64_t revision() const noexcept { return revision_; }

    // Seeds initial hardware/system values without popping up a HUD on startup.
    void seedBaseline(const SystemSnapshot& initial);

    // Synchronizes from attached backends (if present) without popping up a HUD.
    void refreshBaselineFromBackends();

    // External OS/hardware notifications (e.g., Core Audio callback or WMI/DDC poll).
    // Returns true if state or HUD visibility changed.
    bool onExternalVolumeChanged(int level, bool muted, uint64_t nowMs);
    bool onExternalBrightnessChanged(int level, uint64_t nowMs, BrightnessBackend backend = BrightnessBackend::None);

    // User-driven controls (island HUD slider/wheel, quick-controls card, or IPC).
    bool setVolume(int level, uint64_t nowMs, bool triggerHud = true);
    bool adjustVolumeByStep(int wheelSteps, uint64_t nowMs, bool triggerHud = true);
    bool setMuted(bool muted, uint64_t nowMs, bool triggerHud = true);
    bool toggleMute(uint64_t nowMs, bool triggerHud = true);

    bool setBrightness(int level, uint64_t nowMs, bool triggerHud = true);
    bool adjustBrightnessByStep(int wheelSteps, uint64_t nowMs, bool triggerHud = true);

    bool setDnd(bool enabled);
    bool toggleDnd();
    bool setMicMuted(bool muted);

    // Explicitly show a preview HUD (e.g., from Control Center or test command).
    bool showPreview(Kind kind, int level, bool muted, uint64_t nowMs);

    // Called when pointer enters/presses or leaves/releases an interactive HUD control.
    void setInteracting(bool active, uint64_t nowMs);

    // Advances smooth display interpolation and checks HUD expiration.
    // Returns true if HUD visibility or displayLevel changed noticeably.
    bool tick(uint64_t nowMs, float dtSeconds, bool paused = false);

    // Immediately hides the HUD.
    bool dismiss();

private:
    static constexpr uint64_t kSelfWriteGraceMs = 180;

    void activateHud(Kind kind, int level, bool muted, uint64_t nowMs);

    Config config_{};
    SystemSnapshot system_{};
    HudViewState hud_{};
    IVolumeBackend* volumeBackend_ = nullptr;
    IBrightnessBackend* brightnessBackend_ = nullptr;
    bool seeded_ = false;
    uint64_t lastSelfVolumeWriteMs_ = 0;
    uint64_t lastSelfBrightnessWriteMs_ = 0;
    uint64_t revision_ = 1;
};

// Portable geometry primitives for decoupled HUD & Quick Controls hit-testing and rendering.
struct Rect {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;

    bool contains(float x, float y) const noexcept {
        return width > 0.f && height > 0.f && x >= left && x < left + width && y >= top && y < top + height;
    }
};

struct HudCapsuleMetrics {
    static constexpr float kWidth = 300.f;
    static constexpr float kHeight = 48.f;
    static constexpr float kRadius = 24.f;

    static Rect iconBox(float, float h) noexcept { return {10.f, (h - 32.f) * 0.5f, 32.f, 32.f}; }
    static Rect valueBox(float w, float h) noexcept { return {w - 58.f, 0.f, 48.f, h}; }
    static Rect sliderTrackBox(float w, float h) noexcept {
        const float left = 50.f;
        const float right = std::max(left + 40.f, w - 64.f);
        return {left, (h - 8.f) * 0.5f, right - left, 8.f};
    }
    static Rect sliderHitBox(float w, float h) noexcept {
        const Rect track = sliderTrackBox(w, h);
        return {track.left - 6.f, 4.f, track.width + 12.f, std::max(24.f, h - 8.f)};
    }
};

struct QuickControlsMetrics {
    static constexpr float kCardWidth = 404.f;
    static constexpr float kCardHeight = 168.f;

    static Rect volumeIconBox() noexcept { return {16.f, 44.f, 28.f, 28.f}; }
    static Rect volumeTrackBox(float w) noexcept {
        const float left = 52.f;
        const float right = std::max(left + 60.f, w - 62.f);
        return {left, 54.f, right - left, 8.f};
    }
    static Rect volumeHitBox(float w) noexcept {
        const Rect t = volumeTrackBox(w);
        return {t.left - 6.f, 44.f, t.width + 12.f, 28.f};
    }

    static Rect brightnessIconBox() noexcept { return {16.f, 80.f, 28.f, 28.f}; }
    static Rect brightnessTrackBox(float w) noexcept {
        const float left = 52.f;
        const float right = std::max(left + 60.f, w - 62.f);
        return {left, 90.f, right - left, 8.f};
    }
    static Rect brightnessHitBox(float w) noexcept {
        const Rect t = brightnessTrackBox(w);
        return {t.left - 6.f, 80.f, t.width + 12.f, 28.f};
    }

    // Bottom 3 quick toggle pills: Mute / DND / Mic Mute
    static std::array<Rect, 3> togglePills(float w, float h) noexcept {
        const float gap = 8.f;
        const float y = h - 46.f;
        const float pillH = 32.f;
        const float pillW = std::max(60.f, (w - 36.f - gap * 2.f) / 3.f);
        const float x0 = 18.f;
        const float x1 = x0 + pillW + gap;
        const float x2 = x1 + pillW + gap;
        return {{{x0, y, pillW, pillH}, {x1, y, pillW, pillH}, {x2, y, std::max(60.f, w - 18.f - x2), pillH}}};
    }
};

// Converts a pointer X coordinate over a slider track into a clamped percentage [0, 100].
int levelFromSliderX(const Rect& track, float x) noexcept;

} // namespace island::hud
