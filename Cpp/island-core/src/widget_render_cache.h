#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace island {

inline constexpr uint32_t kDefaultMonitorDpi = 96u;
inline constexpr uint32_t kMinValidMonitorDpi = 48u;
inline constexpr uint32_t kMaxValidMonitorDpi = 960u;
inline constexpr float kMinEffectiveWidgetScale = 0.5f;
inline constexpr float kMaxEffectiveWidgetScale = 4.0f;

// Converts a Win32 monitor DPI value (e.g. 96, 144, 192) into a scale multiplier.
// Falls back to 1.0f (96 DPI) when the query returns 0 or an out-of-range value.
inline float monitorDpiScaleFromDpi(uint32_t dpi) noexcept {
    const uint32_t safeDpi = (dpi >= kMinValidMonitorDpi && dpi <= kMaxValidMonitorDpi) ? dpi : kDefaultMonitorDpi;
    return static_cast<float>(safeDpi) / static_cast<float>(kDefaultMonitorDpi);
}

// Computes effective desktop widget pixel scale = userScale * monitorDpiScale,
// with safe fallbacks for non-finite/non-positive inputs and a bounded upper limit
// so extreme monitor DPI and 200% user zoom cannot overflow WIC bitmap dimensions.
inline float computeEffectiveWidgetScale(float userScale, float monitorDpiScale) noexcept {
    const float safeUser = (std::isfinite(userScale) && userScale > 0.f) ? userScale : 1.0f;
    const float safeDpi = (std::isfinite(monitorDpiScale) && monitorDpiScale > 0.f) ? monitorDpiScale : 1.0f;
    const float product = safeUser * safeDpi;
    if (!std::isfinite(product) || product <= 0.f) return 1.0f;
    return std::clamp(product, kMinEffectiveWidgetScale, kMaxEffectiveWidgetScale);
}

inline float computeEffectiveWidgetScaleFromDpi(float userScale, uint32_t monitorDpi) noexcept {
    return computeEffectiveWidgetScale(userScale, monitorDpiScaleFromDpi(monitorDpi));
}

// Portable cache key for per-widget WIC/D2D offscreen render targets and dependent resources.
struct WidgetRenderCacheKey {
    uint32_t dipW = 0;
    uint32_t dipH = 0;
    uint32_t pxW = 0;
    uint32_t pxH = 0;
    uint32_t dpiScaleMilli = 0;
    uint32_t factor = 0;
    uintptr_t wicIdentity = 0;
    uintptr_t d2dIdentity = 0;

    bool valid() const noexcept {
        return dipW > 0 && dipH > 0 && pxW > 0 && pxH > 0 && dpiScaleMilli > 0 && factor > 0 && wicIdentity != 0 &&
               d2dIdentity != 0;
    }

    bool operator==(const WidgetRenderCacheKey&) const = default;
};

inline WidgetRenderCacheKey makeWidgetRenderCacheKey(uint32_t dipW, uint32_t dipH, float dpiScale, uint32_t factor,
                                                     const void* wicFactory, const void* d2dFactory) noexcept {
    WidgetRenderCacheKey key{};
    if (dipW == 0 || dipH == 0 || !(dpiScale > 0.f) || factor == 0 || !wicFactory || !d2dFactory) {
        return key;
    }
    const long roundedW = std::lround(static_cast<double>(dipW) * static_cast<double>(dpiScale));
    const long roundedH = std::lround(static_cast<double>(dipH) * static_cast<double>(dpiScale));
    const long scaledMilli = std::lround(static_cast<double>(dpiScale) * 1000.0);
    key.dipW = dipW;
    key.dipH = dipH;
    key.pxW = static_cast<uint32_t>(std::max<long>(1L, roundedW));
    key.pxH = static_cast<uint32_t>(std::max<long>(1L, roundedH));
    key.dpiScaleMilli = static_cast<uint32_t>(std::max<long>(1L, scaledMilli));
    key.factor = factor;
    key.wicIdentity = reinterpret_cast<uintptr_t>(wicFactory);
    key.d2dIdentity = reinterpret_cast<uintptr_t>(d2dFactory);
    return key;
}

// Generic per-widget render cache controller.
// Resources must provide `bool ready(const WidgetRenderCacheKey&) const noexcept` and `void reset() noexcept`.
template <typename Resources> class WidgetRenderCacheState {
public:
    WidgetRenderCacheState() = default;
    ~WidgetRenderCacheState() { invalidate(); }

    WidgetRenderCacheState(const WidgetRenderCacheState&) = delete;
    WidgetRenderCacheState& operator=(const WidgetRenderCacheState&) = delete;
    WidgetRenderCacheState(WidgetRenderCacheState&&) = delete;
    WidgetRenderCacheState& operator=(WidgetRenderCacheState&&) = delete;

    const WidgetRenderCacheKey& key() const noexcept { return key_; }
    Resources& resources() noexcept { return resources_; }
    const Resources& resources() const noexcept { return resources_; }

    bool matches(const WidgetRenderCacheKey& expected) const noexcept {
        return expected.valid() && key_ == expected && resources_.ready(expected);
    }

    // Reuses cached resources when `expected` matches; otherwise resets and invokes `builder(resources_, expected)`.
    // On any build failure, resets immediately so no partially initialized state is retained.
    template <typename Builder> bool ensure(const WidgetRenderCacheKey& expected, Builder&& builder) {
        if (!expected.valid()) {
            invalidate();
            return false;
        }
        if (matches(expected)) {
            ++hits_;
            return true;
        }
        invalidate();
        ++rebuilds_;
        if (!std::forward<Builder>(builder)(resources_, expected) || !resources_.ready(expected)) {
            invalidate();
            return false;
        }
        key_ = expected;
        return true;
    }

    void invalidate() noexcept {
        resources_.reset();
        key_ = {};
    }

    uint64_t hits() const noexcept { return hits_; }
    uint64_t rebuilds() const noexcept { return rebuilds_; }

private:
    WidgetRenderCacheKey key_{};
    Resources resources_{};
    uint64_t hits_ = 0;
    uint64_t rebuilds_ = 0;
};

} // namespace island
