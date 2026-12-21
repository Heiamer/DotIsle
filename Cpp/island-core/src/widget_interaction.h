#pragma once

#include "a11y_policy.h"
#include "morph.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace island::widget_interaction {

// Matches Win32 INFINITE (0xFFFFFFFFu) without requiring <windows.h> in portable unit tests.
inline constexpr uint32_t kInfiniteWaitMs = 0xFFFFFFFFu;
inline constexpr uint32_t kDefaultFrameIntervalMs = 16u;
inline constexpr uint32_t kMinFrameIntervalMs = 8u;  // 120Hz ceiling
inline constexpr uint32_t kMaxFrameIntervalMs = 17u; // 60Hz floor

enum class WidgetCursorKind {
    Arrow = 0,
    Hand = 1,
    SizeAll = 2,
};

inline constexpr WidgetCursorKind resolveWidgetCursor(bool dragging, bool hoveringInteractive) noexcept {
    if (dragging) return WidgetCursorKind::SizeAll;
    if (hoveringInteractive) return WidgetCursorKind::Hand;
    return WidgetCursorKind::Arrow;
}

inline bool exceedsDragThreshold(long startX, long startY, long curX, long curY, long cxDrag, long cyDrag) noexcept {
    const long threshX = std::max<long>(1L, cxDrag);
    const long threshY = std::max<long>(1L, cyDrag);
    return std::abs(curX - startX) >= threshX || std::abs(curY - startY) >= threshY;
}

// Spring-driven hover highlight and press-rebound micro-scale state for interactive widget controls.
struct WidgetPressSpring {
    static constexpr double kPressedScale = 0.975;
    static constexpr double kRestScale = 1.0;
    static constexpr double kHoverHighlight = 0.5;
    static constexpr double kPressedHighlight = 1.0;
    static constexpr double kPressOmega = 34.0;
    static constexpr double kPressZeta = 1.0;
    static constexpr double kReleaseOmega = 28.0;
    static constexpr double kReleaseZeta = 0.78;
    static constexpr double kHoverOmega = 24.0;
    static constexpr double kHoverZeta = 1.0;

    AnalyticSpringAxis scaleAxis{kRestScale, kRestScale, 0.0, 0.0, kReleaseOmega, kReleaseZeta};
    AnalyticSpringAxis highlightAxis{0.0, 0.0, 0.0, 0.0, kHoverOmega, kHoverZeta};
    bool hovered = false;
    bool pressed = false;

    void setInteraction(bool isHovered, bool isPressed, double nowSec, bool motionAllowed) noexcept {
        hovered = isHovered;
        pressed = isPressed;
        const double targetScale = isPressed ? kPressedScale : kRestScale;
        const double targetHighlight = isPressed ? kPressedHighlight : (isHovered ? kHoverHighlight : 0.0);
        if (!motionAllowed) {
            scaleAxis.snap(targetScale, nowSec);
            highlightAxis.snap(targetHighlight, nowSec);
            return;
        }
        const double scaleW = isPressed ? kPressOmega : kReleaseOmega;
        const double scaleZ = isPressed ? kPressZeta : kReleaseZeta;
        if (std::abs(scaleAxis.to - targetScale) > 1e-6) {
            scaleAxis.retarget(targetScale, nowSec, scaleW, scaleZ);
        }
        if (std::abs(highlightAxis.to - targetHighlight) > 1e-6) {
            highlightAxis.retarget(targetHighlight, nowSec, kHoverOmega, kHoverZeta);
        }
    }

    void snapToRest(double nowSec) noexcept {
        hovered = false;
        pressed = false;
        scaleAxis.snap(kRestScale, nowSec);
        highlightAxis.snap(0.0, nowSec);
    }

    bool active(double nowSec) const noexcept {
        return !scaleAxis.settled(nowSec, 1e-3, 1e-3) || !highlightAxis.settled(nowSec, 5e-3, 5e-3);
    }

    float pressScale(double nowSec) const noexcept {
        const auto [pos, vel] = scaleAxis.sample(nowSec);
        (void)vel;
        return static_cast<float>(std::clamp(pos, 0.92, 1.04));
    }

    float highlight(double nowSec) const noexcept {
        const auto [pos, vel] = highlightAxis.sample(nowSec);
        (void)vel;
        return static_cast<float>(std::clamp(pos, 0.0, 1.0));
    }

    // Settles axes cleanly to exact targets once within tolerance.
    void settleIfDone(double nowSec) noexcept {
        if (scaleAxis.settled(nowSec, 1e-3, 1e-3)) {
            scaleAxis.snap(scaleAxis.to, nowSec);
        }
        if (highlightAxis.settled(nowSec, 5e-3, 5e-3)) {
            highlightAxis.snap(highlightAxis.to, nowSec);
        }
    }
};

// 2D analytical spring for smooth post-drag grid snap or bounce-back to dragStartWin.
struct WidgetSnapSpring {
    static constexpr double kSnapOmega = 26.0;
    static constexpr double kSnapZeta = 0.88;

    AnalyticSpringAxis xAxis{};
    AnalyticSpringAxis yAxis{};
    long targetX = 0;
    long targetY = 0;
    bool animating = false;
    bool commitOnSettle = false;

    struct StepResult {
        long x = 0;
        long y = 0;
        bool settledNow = false;
        bool stillAnimating = false;
    };

    void start(double fromX, double fromY, long toX, long toY, double nowSec, bool motionAllowed,
               bool saveOnSettle) noexcept {
        targetX = toX;
        targetY = toY;
        commitOnSettle = saveOnSettle;
        if (!motionAllowed ||
            (std::abs(fromX - static_cast<double>(toX)) < 0.5 && std::abs(fromY - static_cast<double>(toY)) < 0.5)) {
            xAxis.snap(static_cast<double>(toX), nowSec);
            yAxis.snap(static_cast<double>(toY), nowSec);
            animating = false;
            return;
        }
        xAxis.snap(fromX, nowSec);
        xAxis.retarget(static_cast<double>(toX), nowSec, kSnapOmega, kSnapZeta);
        yAxis.snap(fromY, nowSec);
        yAxis.retarget(static_cast<double>(toY), nowSec, kSnapOmega, kSnapZeta);
        animating = true;
    }

    StepResult step(double nowSec) noexcept {
        if (!animating) {
            return {targetX, targetY, false, false};
        }
        const auto [px, vx] = xAxis.sample(nowSec);
        const auto [py, vy] = yAxis.sample(nowSec);
        const bool settled = std::abs(px - static_cast<double>(targetX)) <= 0.5 && std::abs(vx) <= 5.0 &&
                             std::abs(py - static_cast<double>(targetY)) <= 0.5 && std::abs(vy) <= 5.0;
        if (settled) {
            xAxis.snap(static_cast<double>(targetX), nowSec);
            yAxis.snap(static_cast<double>(targetY), nowSec);
            animating = false;
            return {targetX, targetY, true, false};
        }
        return {std::lround(px), std::lround(py), false, true};
    }

    void cancel() noexcept {
        animating = false;
        commitOnSettle = false;
    }
};

enum class WidgetCadence {
    Static = 0,        // Zero periodic wakeups; repaints only on snapshot/input/theme change
    MinuteClock = 1,   // Wakes on minute boundary (e.g. HH:MM digital clock, schedule, storage)
    SecondLive = 2,    // Wakes every second (e.g. analogClock seconds hand, uptime, running focus timer)
    DailyMidnight = 3, // Wakes at local midnight (00:00:00) for date-dependent widgets
};

inline WidgetCadence widgetCadenceForKind(std::wstring_view kind, bool hasRunningTimer) noexcept {
    if (kind == L"analogClock" || kind == L"uptime") return WidgetCadence::SecondLive;
    if ((kind == L"focus" || kind == L"pomodoro") && hasRunningTimer) return WidgetCadence::SecondLive;
    if (kind == L"clock" || kind == L"worldClock" || kind == L"today" || kind == L"schedule" || kind == L"storage") {
        return WidgetCadence::MinuteClock;
    }
    if (kind == L"calendar" || kind == L"miniCalendar" || kind == L"anniversary" || kind == L"countdown" ||
        kind == L"yearProgress" || kind == L"habitTracker") {
        return WidgetCadence::DailyMidnight;
    }
    return WidgetCadence::Static;
}

inline uint64_t nextMinuteDeadlineMs(uint64_t nowMs, uint16_t second, uint16_t millisecond) noexcept {
    const uint64_t sec = std::min<uint64_t>(second, 59u);
    const uint64_t ms = std::min<uint64_t>(millisecond, 999u);
    const uint64_t delta = std::clamp<uint64_t>((60u - sec) * 1000u - ms, 50u, 60000u);
    return nowMs + delta;
}

inline uint64_t nextSecondDeadlineMs(uint64_t nowMs, uint16_t millisecond) noexcept {
    const uint64_t ms = std::min<uint64_t>(millisecond, 999u);
    const uint64_t delta = std::clamp<uint64_t>(1000u - ms, 50u, 1000u);
    return nowMs + delta;
}

inline uint64_t nextMidnightDeadlineMs(uint64_t nowMs, uint16_t hour, uint16_t minute, uint16_t second,
                                       uint16_t millisecond) noexcept {
    constexpr uint64_t kDayMs = 24ull * 60ull * 60ull * 1000ull;
    const uint64_t hr = std::min<uint64_t>(hour, 23u);
    const uint64_t min = std::min<uint64_t>(minute, 59u);
    const uint64_t sec = std::min<uint64_t>(second, 59u);
    const uint64_t ms = std::min<uint64_t>(millisecond, 999u);
    const uint64_t elapsedTodayMs = ((hr * 60ull + min) * 60ull + sec) * 1000ull + ms;
    const uint64_t delta = std::clamp<uint64_t>(kDayMs - elapsedTodayMs, 50ull, kDayMs);
    return nowMs + delta;
}

inline uint32_t localDateKey(uint16_t year, uint16_t month, uint16_t day) noexcept {
    return (static_cast<uint32_t>(year) << 9) | (static_cast<uint32_t>(month & 0x0Fu) << 5) |
           static_cast<uint32_t>(day & 0x1Fu);
}

inline bool resolvePersistentReducedMotion(std::optional<bool> reducedMotionSnake,
                                           std::optional<bool> legacyReducedMotionCamel) noexcept {
    if (reducedMotionSnake.has_value()) return *reducedMotionSnake;
    if (legacyReducedMotionCamel.has_value()) return *legacyReducedMotionCamel;
    return false;
}

inline int resolveWaterGoalMl(double configGoalMl, double configDailyGoalMl, double pluginDailyGoalMl,
                              double fallbackMl = 2000.0) noexcept {
    double resolved = fallbackMl;
    if (std::isfinite(configGoalMl) && configGoalMl > 0.0) {
        resolved = configGoalMl;
    } else if (std::isfinite(configDailyGoalMl) && configDailyGoalMl > 0.0) {
        resolved = configDailyGoalMl;
    } else if (std::isfinite(pluginDailyGoalMl) && pluginDailyGoalMl > 0.0) {
        resolved = pluginDailyGoalMl;
    }
    if (!std::isfinite(resolved)) resolved = 2000.0;
    return static_cast<int>(std::max(250.0, resolved));
}

inline uint32_t frameIntervalMsFromDwmRefresh(uint32_t numerator, uint32_t denominator) noexcept {
    if (numerator == 0u || denominator == 0u) return kDefaultFrameIntervalMs;
    const double hz = static_cast<double>(numerator) / static_cast<double>(denominator);
    if (!std::isfinite(hz) || hz < 1.0) return kDefaultFrameIntervalMs;
    const double clampedHz = std::clamp(hz, 60.0, 120.0);
    const long ms = std::lround(1000.0 / clampedHz);
    return static_cast<uint32_t>(std::clamp<long>(ms, kMinFrameIntervalMs, kMaxFrameIntervalMs));
}

struct WidgetScheduleInputs {
    uint64_t nowMs = 0;
    bool anyDirty = false;
    bool anyAnimating = false;
    uint32_t frameIntervalMs = kDefaultFrameIntervalMs;
    uint64_t nextTimerDeadlineMs = 0; // 0 means no periodic timer is scheduled
};

inline uint32_t computeWaitTimeoutMs(const WidgetScheduleInputs& in) noexcept {
    if (in.anyDirty) return 0u;
    if (in.anyAnimating) {
        return std::clamp(in.frameIntervalMs, kMinFrameIntervalMs, kMaxFrameIntervalMs);
    }
    if (in.nextTimerDeadlineMs == 0u) return kInfiniteWaitMs;
    if (in.nextTimerDeadlineMs <= in.nowMs) return 0u;
    const uint64_t remaining = in.nextTimerDeadlineMs - in.nowMs;
    return static_cast<uint32_t>(std::min<uint64_t>(remaining, static_cast<uint64_t>(kInfiniteWaitMs - 1u)));
}

struct WidgetHitRect {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;
    float radius = 0.f;

    bool contains(float px, float py) const noexcept {
        return width > 0.f && height > 0.f && px >= left && px < left + width && py >= top && py < top + height;
    }

    bool containsInclusive(float px, float py) const noexcept {
        return width > 0.f && height > 0.f && px >= left && px <= left + width && py >= top && py <= top + height;
    }
};

// Focus / Pomodoro start-pause button hit box.
// Small (< 260 DIP wide) COUI focus cards render only the timer and capsule progress bar (no button),
// so they must return std::nullopt instead of falling through to the classic (42, 124, 80, 26) box.
inline std::optional<WidgetHitRect> focusToggleActionHit(bool coui, float cardWidth, float px, float py) noexcept {
    if (coui) {
        if (cardWidth >= 260.f) {
            const WidgetHitRect box{cardWidth - 16.f - 96.f, 48.f, 96.f, 36.f, 18.f};
            if (box.contains(px, py)) return box;
        }
        return std::nullopt;
    }
    const WidgetHitRect box{cardWidth < 260.f ? 42.f : 166.f, cardWidth < 260.f ? 124.f : 102.f, 80.f, 26.f, 13.f};
    if (box.contains(px, py)) return box;
    return std::nullopt;
}

// Dropzone mode toggle pill hit box (>= 24 DIP tall per WCAG 2.2 SC 2.5.8, centered over the 22 DIP visual pill).
inline WidgetHitRect dropzoneModeToggleRect(float cardWidth, float cardHeight) noexcept {
    if (cardWidth < 240.f) {
        return {cardWidth * 0.5f - 34.f, 115.f, 68.f, 24.f, 12.f};
    }
    const float pillHitTop = cardHeight - 43.f;
    return {164.f, pillHitTop, 64.f, 24.f, 12.f};
}

inline std::optional<WidgetHitRect> dropzoneModeToggleHit(float cardWidth, float cardHeight, float px,
                                                          float py) noexcept {
    const WidgetHitRect box = dropzoneModeToggleRect(cardWidth, cardHeight);
    if (box.containsInclusive(px, py)) return box;
    return std::nullopt;
}

} // namespace island::widget_interaction
