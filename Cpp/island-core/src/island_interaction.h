#pragma once

#include "a11y_policy.h"
#include "morph.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace island::island_interaction {

// Matches Win32 INFINITE (0xFFFFFFFFu) without requiring <windows.h> in portable unit tests.
inline constexpr uint32_t kInfiniteWaitMs = 0xFFFFFFFFu;
inline constexpr double kMinRefreshHz = 60.0;
inline constexpr double kMaxRefreshHz = 120.0;
inline constexpr double kDefaultRefreshHz = 60.0;
inline constexpr int64_t kMinFrameIntervalNs = 8'333'333;  // 120Hz ceiling
inline constexpr int64_t kMaxFrameIntervalNs = 16'666'667; // 60Hz floor

enum class IslandCursorKind {
    Arrow = 0,
    Hand = 1,
};

inline constexpr IslandCursorKind resolveIslandCursor(bool interactiveTarget) noexcept {
    return interactiveTarget ? IslandCursorKind::Hand : IslandCursorKind::Arrow;
}

// Analytic spring press-compression and underdamped release-rebound state for island buttons.
struct ButtonPressSpring {
    static constexpr double kClosePressedScale = 0.89;
    static constexpr double kPillPressedScale = 0.96;
    static constexpr double kRestScale = 1.0;
    static constexpr double kPressOmega = 36.0;
    static constexpr double kPressZeta = 0.98;
    static constexpr double kReleaseOmega = 28.0;
    static constexpr double kReleaseZeta = 0.68;
    static constexpr double kPosEps = 1e-3;
    static constexpr double kVelEps = 1e-3;

    AnalyticSpringAxis scaleAxis{kRestScale, kRestScale, 0.0, 0.0, kReleaseOmega, kReleaseZeta};
    bool initialized = false;
    bool lastPressed = false;

    float sample(bool pressed, double pressedScale, double nowSec, bool motionAllowed) noexcept {
        const double target = pressed ? pressedScale : kRestScale;
        if (!motionAllowed) {
            scaleAxis.snap(target, nowSec);
            initialized = true;
            lastPressed = pressed;
            return static_cast<float>(target);
        }
        if (!initialized) {
            if (pressed) {
                scaleAxis.snap(kRestScale, nowSec);
                scaleAxis.retarget(target, nowSec, kPressOmega, kPressZeta);
            } else {
                scaleAxis.snap(kRestScale, nowSec);
            }
            initialized = true;
            lastPressed = pressed;
        } else if (std::abs(scaleAxis.to - target) > 1e-6 || lastPressed != pressed) {
            const double omega = pressed ? kPressOmega : kReleaseOmega;
            const double zeta = pressed ? kPressZeta : kReleaseZeta;
            scaleAxis.retarget(target, nowSec, omega, zeta);
            lastPressed = pressed;
        }

        const auto [pos, vel] = scaleAxis.sample(nowSec);
        (void)vel;
        if (scaleAxis.settled(nowSec, kPosEps, kVelEps)) {
            scaleAxis.snap(target, nowSec);
            return static_cast<float>(target);
        }
        return static_cast<float>(std::clamp(pos, 0.80, 1.08));
    }

    bool isActive(double nowSec) const noexcept { return initialized && !scaleAxis.settled(nowSec, kPosEps, kVelEps); }
};

// Keyed bank of button press/rebound springs shared by drawCloseButton and drawPillButton.
class ButtonSpringBank {
public:
    static constexpr uint64_t kCloseButtonKeyBase = 0x10000ull;
    static constexpr uint64_t kPillButtonKeyBase = 0x20000ull;

    void beginFrame(double nowSec, bool motionAllowed) noexcept {
        ++frameGen_;
        frameNowSec_ = nowSec;
        frameMotionAllowed_ = motionAllowed;
        anyActiveThisFrame_ = false;
        if (springs_.size() > 32) {
            pruneStale();
        }
    }

    float sampleButton(uint64_t key, bool pressed, double pressedScale) {
        auto& entry = springs_[key];
        entry.lastFrameGen = frameGen_;
        const float sc = entry.spring.sample(pressed, pressedScale, frameNowSec_, frameMotionAllowed_);
        if (entry.spring.isActive(frameNowSec_)) {
            anyActiveThisFrame_ = true;
        }
        return sc;
    }

    bool hasActiveSprings() const noexcept { return anyActiveThisFrame_; }

    void clear() noexcept {
        springs_.clear();
        anyActiveThisFrame_ = false;
    }

    size_t size() const noexcept { return springs_.size(); }

private:
    struct Entry {
        ButtonPressSpring spring{};
        uint64_t lastFrameGen = 0;
    };

    void pruneStale() noexcept {
        for (auto it = springs_.begin(); it != springs_.end();) {
            if (frameGen_ > it->second.lastFrameGen + 60 && !it->second.spring.isActive(frameNowSec_)) {
                it = springs_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::unordered_map<uint64_t, Entry> springs_;
    uint64_t frameGen_ = 0;
    double frameNowSec_ = 0.0;
    bool frameMotionAllowed_ = true;
    bool anyActiveThisFrame_ = false;
};

// Converts refresh rate in Hz to a clamped frame interval in nanoseconds [60Hz, 120Hz].
inline int64_t frameIntervalNsFromHz(double hz) noexcept {
    if (!std::isfinite(hz) || hz < 1.0) {
        return kMaxFrameIntervalNs;
    }
    const double clampedHz = std::clamp(hz, kMinRefreshHz, kMaxRefreshHz);
    const int64_t ns = static_cast<int64_t>(std::llround(1'000'000'000.0 / clampedHz));
    return std::clamp(ns, kMinFrameIntervalNs, kMaxFrameIntervalNs);
}

// Converts DwmGetCompositionTimingInfo::qpcRefreshPeriod + QueryPerformanceFrequency
// into a clamped frame interval in nanoseconds [60Hz, 120Hz]. Returns 0 if invalid.
inline int64_t frameIntervalNsFromQpcPeriod(uint64_t qpcRefreshPeriod, uint64_t qpcFrequency) noexcept {
    if (qpcRefreshPeriod == 0u || qpcFrequency == 0u) {
        return 0;
    }
    const double hz = static_cast<double>(qpcFrequency) / static_cast<double>(qpcRefreshPeriod);
    if (!std::isfinite(hz) || hz < 1.0 || hz > 1000.0) {
        return 0;
    }
    return frameIntervalNsFromHz(hz);
}

// Resolves active frame interval from DWM qpcRefreshPeriod, falling back to monitor Hz or 60Hz.
inline int64_t resolveActiveFrameIntervalNs(uint64_t dwmQpcRefreshPeriod, uint64_t qpcFrequency,
                                            uint32_t monitorRefreshHz) noexcept {
    const int64_t dwmNs = frameIntervalNsFromQpcPeriod(dwmQpcRefreshPeriod, qpcFrequency);
    if (dwmNs > 0) {
        return dwmNs;
    }
    if (monitorRefreshHz > 0u) {
        return frameIntervalNsFromHz(static_cast<double>(monitorRefreshHz));
    }
    return kMaxFrameIntervalNs;
}

struct IdleWaitInputs {
    bool hasActiveAnimation = false;
    bool hasPendingDelay = false;
    bool hasStandby1Hz = false;
    bool hasRenderRetry = false;
    int64_t nextDeadlineNs = 0; // relative nanoseconds until earliest scheduled wake
};

struct IdleWaitPlan {
    bool armWaitableTimer = false;
    int64_t timerDueNs = 0;
    uint32_t msgWaitTimeoutMs = kInfiniteWaitMs;
};

// Selects between zero-CPU INFINITE idle sleep and a precision waitable timer deadline.
inline IdleWaitPlan computeIdleWaitPlan(const IdleWaitInputs& in) noexcept {
    const bool needsTimer = in.hasActiveAnimation || in.hasPendingDelay || in.hasStandby1Hz || in.hasRenderRetry;
    if (!needsTimer) {
        return IdleWaitPlan{false, 0, kInfiniteWaitMs};
    }
    const int64_t clampedDueNs = std::max<int64_t>(100, in.nextDeadlineNs);
    return IdleWaitPlan{true, clampedDueNs, kInfiniteWaitMs};
}

} // namespace island::island_interaction
