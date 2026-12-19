#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace island {

/// UI-thread cache for enumerated monitors, invalidated on WM_DISPLAYCHANGE,
/// WM_DPICHANGED, and WM_SETTINGCHANGE (SPI_SETWORKAREA).
template <typename DisplayT>
class DisplayCache {
public:
    template <typename FetchFn>
    const std::vector<DisplayT>& get(FetchFn&& fetch) {
        if (dirty_) {
            displays_ = fetch();
            dirty_ = false;
            ++generation_;
        }
        return displays_;
    }

    void invalidate() noexcept {
        dirty_ = true;
        ++generation_;
    }

    bool isDirty() const noexcept { return dirty_; }
    uint64_t generation() const noexcept { return generation_; }

private:
    std::vector<DisplayT> displays_;
    bool dirty_ = true;
    uint64_t generation_ = 0;
};

/// UI-thread cache for taskbar system registry flags (SystemUsesLightTheme, TaskbarAl),
/// invalidated on WM_SETTINGCHANGE and TaskbarCreated.
class TaskbarSystemCache {
public:
    template <typename FetchFn>
    bool lightTheme(FetchFn&& fetch) {
        if (!lightTheme_.has_value()) {
            lightTheme_ = static_cast<bool>(fetch());
        }
        return *lightTheme_;
    }

    template <typename FetchFn>
    bool centered(FetchFn&& fetch) {
        if (!centered_.has_value()) {
            centered_ = static_cast<bool>(fetch());
        }
        return *centered_;
    }

    void invalidate() noexcept {
        lightTheme_.reset();
        centered_.reset();
    }

    bool hasLightTheme() const noexcept { return lightTheme_.has_value(); }
    bool hasCentered() const noexcept { return centered_.has_value(); }

private:
    std::optional<bool> lightTheme_;
    std::optional<bool> centered_;
};

/// Throttles taskbar window probing and suppression checks to the 200 ms shell
/// probe cadence (or explicit cache invalidation / monitor change).
template <typename MonitorHandle, typename ProbeT>
class TaskbarProbeThrottle {
public:
    template <typename ProbeFn, typename SuppressFn>
    bool refreshIfNeeded(bool shellProbeTick, MonitorHandle monitor, ProbeFn&& probeFn, SuppressFn&& suppressFn) {
        if (!shellProbeTick && valid_ && monitor == monitor_) {
            return false;
        }
        auto nextProbe = probeFn(monitor);
        const bool nextSuppressed = static_cast<bool>(suppressFn(monitor, nextProbe));
        const bool changed = !valid_ || monitor != monitor_ || nextSuppressed != suppressed_ || nextProbe != probe_;
        monitor_ = monitor;
        probe_ = std::move(nextProbe);
        suppressed_ = nextSuppressed;
        valid_ = true;
        return changed;
    }

    bool shouldRunProbe(bool shellProbeTick, MonitorHandle monitor) const noexcept {
        return shellProbeTick || !valid_ || monitor != monitor_;
    }

    const std::optional<ProbeT>& probe() const noexcept { return probe_; }
    bool suppressed() const noexcept { return suppressed_; }
    bool isValid() const noexcept { return valid_; }

    void invalidate() noexcept {
        valid_ = false;
    }

    void reset() noexcept {
        valid_ = false;
        monitor_ = MonitorHandle{};
        probe_.reset();
        suppressed_ = false;
    }

private:
    bool valid_ = false;
    MonitorHandle monitor_{};
    std::optional<ProbeT> probe_;
    bool suppressed_ = false;
};

/// Caches window bounds, DPI, and visibility to skip redundant SetWindowPos calls.
struct WindowPlacementCache {
    bool valid = false;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    uint32_t dpi = 0;
    bool visible = false;

    bool needsUpdate(int nx, int ny, int nw, int nh, uint32_t ndpi, bool currentlyVisible) const noexcept {
        return !valid || !currentlyVisible || !visible || x != nx || y != ny || w != nw || h != nh || dpi != ndpi;
    }

    void record(int nx, int ny, int nw, int nh, uint32_t ndpi, bool isVisible) noexcept {
        valid = true;
        x = nx;
        y = ny;
        w = nw;
        h = nh;
        dpi = ndpi;
        visible = isVisible;
    }

    void reset() noexcept {
        valid = false;
        visible = false;
    }
};

/// Shared dirty-state and frame-pacing gate matching the top island loop pattern.
struct FrameGate {
    template <typename TimePoint>
    static bool shouldRender(bool visibleAndActive, bool dirty, bool animate, TimePoint now, TimePoint next) noexcept {
        return !visibleAndActive || dirty || (animate && now >= next);
    }

    template <typename TimePoint, typename Duration>
    static TimePoint advanceDeadline(TimePoint now, TimePoint currentNext, Duration interval, bool rendered) noexcept {
        if (rendered || now >= currentNext) {
            return now + interval;
        }
        return currentNext;
    }
};

/// Tracks settled state and target values for SideDock's 7 springs so settled
/// springs are skipped when no layout or state target changed.
struct SideDockSpringGate {
    bool hasTarget = false;
    bool settled = false;
    float tx = 0.f;
    float ty = 0.f;
    float tw = 0.f;
    float th = 0.f;
    double tr = 0.0;
    double tExpand = 0.0;
    double tHide = 0.0;

    bool needsStep(float x, float y, float w, float h, double r, double expand, double hide,
                   bool seeded, bool forceSnap) const noexcept {
        if (!seeded || forceSnap || !hasTarget || !settled) {
            return true;
        }
        return tx != x || ty != y || tw != w || th != h || tr != r || tExpand != expand || tHide != hide;
    }

    void recordResult(float x, float y, float w, float h, double r, double expand, double hide,
                      bool stillMoving) noexcept {
        hasTarget = true;
        tx = x;
        ty = y;
        tw = w;
        th = h;
        tr = r;
        tExpand = expand;
        tHide = hide;
        settled = !stillMoving;
    }

    void reset() noexcept {
        hasTarget = false;
        settled = false;
    }

    bool isMoving() const noexcept {
        return hasTarget && !settled;
    }
};

} // namespace island
