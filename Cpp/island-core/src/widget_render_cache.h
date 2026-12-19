#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace island {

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
