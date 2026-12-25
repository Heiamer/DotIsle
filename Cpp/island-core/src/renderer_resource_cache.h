#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <utility>

namespace island::render_cache {

inline std::uint32_t floatBitsNormalized(float v) noexcept {
    // 统一 -0.0f 与 +0.0f，避免同值浮点产生不同缓存键
    if (v == 0.0f) return 0u;
    return std::bit_cast<std::uint32_t>(v);
}

inline std::uint64_t fnv1aMix(std::uint64_t h, std::uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ULL;
    return h;
}

inline constexpr std::uint64_t kFnv1aOffset = 14695981039346656037ULL;

/// Direct2D 渐变停靠点键（精确位编码，保证 100% 像素级输出完全一致）。
struct GradientStopKey {
    std::uint32_t posBits = 0;
    std::uint32_t rBits = 0;
    std::uint32_t gBits = 0;
    std::uint32_t bBits = 0;
    std::uint32_t aBits = 0;

    bool operator==(const GradientStopKey&) const noexcept = default;
};

inline GradientStopKey makeGradientStopKey(float pos, float r, float g, float b, float a) noexcept {
    return GradientStopKey{
        floatBitsNormalized(pos),
        floatBitsNormalized(r),
        floatBitsNormalized(g),
        floatBitsNormalized(b),
        floatBitsNormalized(a),
    };
}

inline constexpr std::size_t kMaxCachedGradientStops = 6;

/// Direct2D 线性/径向渐变画刷缓存键（按停靠点集合哈希；起止点/圆心半径在命中后通过 SetStartPoint/SetCenter 原地更新）。
struct GradientBrushCacheKey {
    std::uint8_t stopCount = 0;
    std::array<GradientStopKey, kMaxCachedGradientStops> stops{};

    bool operator==(const GradientBrushCacheKey& other) const noexcept {
        if (stopCount != other.stopCount) return false;
        for (std::size_t i = 0; i < stopCount; ++i) {
            if (!(stops[i] == other.stops[i])) return false;
        }
        return true;
    }
};

struct GradientBrushCacheKeyHash {
    std::size_t operator()(const GradientBrushCacheKey& k) const noexcept {
        std::uint64_t h = fnv1aMix(kFnv1aOffset, k.stopCount);
        for (std::size_t i = 0; i < k.stopCount; ++i) {
            h = fnv1aMix(h, k.stops[i].posBits);
            h = fnv1aMix(h, k.stops[i].rBits);
            h = fnv1aMix(h, k.stops[i].gBits);
            h = fnv1aMix(h, k.stops[i].bBits);
            h = fnv1aMix(h, k.stops[i].aBits);
        }
        return static_cast<std::size_t>(h);
    }
};

/// 环形进度弧路径几何缓存键（cx, cy, radius, pct 精确编码）。
struct ArcGeometryCacheKey {
    std::uint32_t cxBits = 0;
    std::uint32_t cyBits = 0;
    std::uint32_t radiusBits = 0;
    std::uint32_t pctBits = 0;

    bool operator==(const ArcGeometryCacheKey&) const noexcept = default;
};

struct ArcGeometryCacheKeyHash {
    std::size_t operator()(const ArcGeometryCacheKey& k) const noexcept {
        std::uint64_t h = kFnv1aOffset;
        h = fnv1aMix(h, k.cxBits);
        h = fnv1aMix(h, k.cyBits);
        h = fnv1aMix(h, k.radiusBits);
        h = fnv1aMix(h, k.pctBits);
        return static_cast<std::size_t>(h);
    }
};

inline ArcGeometryCacheKey makeArcGeometryCacheKey(float cx, float cy, float radius, float pct) noexcept {
    return ArcGeometryCacheKey{
        floatBitsNormalized(cx),
        floatBitsNormalized(cy),
        floatBitsNormalized(radius),
        floatBitsNormalized(pct),
    };
}

/// 超椭圆（Squircle）路径几何缓存键（量化到 0.05px，与原 createSquircleGeometry 精度一致）。
struct SquircleCacheKey {
    std::int32_t lQ = 0;
    std::int32_t tQ = 0;
    std::int32_t rQ = 0;
    std::int32_t bQ = 0;
    std::int32_t radQ = 0;

    bool operator==(const SquircleCacheKey&) const noexcept = default;
};

struct SquircleCacheKeyHash {
    std::size_t operator()(const SquircleCacheKey& k) const noexcept {
        std::uint64_t h = kFnv1aOffset;
        h = fnv1aMix(h, static_cast<std::uint32_t>(k.lQ));
        h = fnv1aMix(h, static_cast<std::uint32_t>(k.tQ));
        h = fnv1aMix(h, static_cast<std::uint32_t>(k.rQ));
        h = fnv1aMix(h, static_cast<std::uint32_t>(k.bQ));
        h = fnv1aMix(h, static_cast<std::uint32_t>(k.radQ));
        return static_cast<std::size_t>(h);
    }
};

inline SquircleCacheKey makeSquircleCacheKey(float l, float t, float r, float b, float radius) noexcept {
    auto quant = [](float v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::lround(v * 20.0f));
    };
    return SquircleCacheKey{quant(l), quant(t), quant(r), quant(b), quant(radius)};
}

/// 圆角矩形裁剪几何缓存键（精确浮点位编码）。
struct RoundedRectGeoCacheKey {
    std::uint32_t lBits = 0;
    std::uint32_t tBits = 0;
    std::uint32_t rBits = 0;
    std::uint32_t bBits = 0;
    std::uint32_t rxBits = 0;
    std::uint32_t ryBits = 0;

    bool operator==(const RoundedRectGeoCacheKey&) const noexcept = default;
};

struct RoundedRectGeoCacheKeyHash {
    std::size_t operator()(const RoundedRectGeoCacheKey& k) const noexcept {
        std::uint64_t h = kFnv1aOffset;
        h = fnv1aMix(h, k.lBits);
        h = fnv1aMix(h, k.tBits);
        h = fnv1aMix(h, k.rBits);
        h = fnv1aMix(h, k.bBits);
        h = fnv1aMix(h, k.rxBits);
        h = fnv1aMix(h, k.ryBits);
        return static_cast<std::size_t>(h);
    }
};

inline RoundedRectGeoCacheKey makeRoundedRectGeoCacheKey(
    float l, float t, float r, float b, float rx, float ry) noexcept {
    return RoundedRectGeoCacheKey{
        floatBitsNormalized(l),
        floatBitsNormalized(t),
        floatBitsNormalized(r),
        floatBitsNormalized(b),
        floatBitsNormalized(rx),
        floatBitsNormalized(ry),
    };
}

/// 自定义虚线描边样式缓存键（如封面进度环 dash0/dash1）。
struct DashStrokeStyleCacheKey {
    std::uint32_t dash0Bits = 0;
    std::uint32_t dash1Bits = 0;
    std::uint32_t capStyle = 0;

    bool operator==(const DashStrokeStyleCacheKey&) const noexcept = default;
};

struct DashStrokeStyleCacheKeyHash {
    std::size_t operator()(const DashStrokeStyleCacheKey& k) const noexcept {
        std::uint64_t h = kFnv1aOffset;
        h = fnv1aMix(h, k.dash0Bits);
        h = fnv1aMix(h, k.dash1Bits);
        h = fnv1aMix(h, k.capStyle);
        return static_cast<std::size_t>(h);
    }
};

inline DashStrokeStyleCacheKey makeDashStrokeStyleCacheKey(
    float dash0, float dash1, std::uint32_t capStyle = 2u) noexcept {
    return DashStrokeStyleCacheKey{
        floatBitsNormalized(dash0),
        floatBitsNormalized(dash1),
        capStyle,
    };
}

/// 按设备/渲染目标生命周期管理的 Direct2D 有界 LRU 资源缓存。
/// 支持命中率统计、容量上限 LRU 淘汰以及设备丢失/DPI 变更时的 epoch 全量清空。
template <typename Key, typename Value, typename Hash = std::hash<Key>, typename Equal = std::equal_to<Key>>
class DeviceResourceLruCache {
public:
    explicit DeviceResourceLruCache(std::size_t maxEntries = 32) noexcept
        : maxEntries_(maxEntries == 0 ? 1 : maxEntries) {}

    Value* find(const Key& key) noexcept {
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return nullptr;
        }
        entries_.splice(entries_.begin(), entries_, it->second);
        ++hits_;
        return &it->second->value;
    }

    Value& put(const Key& key, Value value) {
        if (auto it = index_.find(key); it != index_.end()) {
            it->second->value = std::move(value);
            entries_.splice(entries_.begin(), entries_, it->second);
            return it->second->value;
        }
        entries_.push_front(Entry{key, std::move(value)});
        index_.emplace(entries_.front().key, entries_.begin());
        while (entries_.size() > maxEntries_) {
            const auto& victim = entries_.back();
            index_.erase(victim.key);
            entries_.pop_back();
            ++evictions_;
        }
        return entries_.front().value;
    }

    void onDeviceReset(std::uint64_t newDeviceEpoch) noexcept {
        if (newDeviceEpoch != deviceEpoch_) {
            clear();
            deviceEpoch_ = newDeviceEpoch;
        }
    }

    void clear() noexcept {
        index_.clear();
        entries_.clear();
    }

    std::size_t size() const noexcept { return entries_.size(); }
    std::size_t capacity() const noexcept { return maxEntries_; }
    std::uint64_t deviceEpoch() const noexcept { return deviceEpoch_; }
    std::uint64_t hits() const noexcept { return hits_; }
    std::uint64_t misses() const noexcept { return misses_; }
    std::uint64_t evictions() const noexcept { return evictions_; }

    double hitRate() const noexcept {
        const std::uint64_t total = hits_ + misses_;
        return total == 0 ? 0.0 : static_cast<double>(hits_) / static_cast<double>(total);
    }

private:
    struct Entry {
        Key key;
        Value value;
    };

    std::size_t maxEntries_;
    std::uint64_t deviceEpoch_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
    std::list<Entry> entries_;
    std::unordered_map<Key, typename std::list<Entry>::iterator, Hash, Equal> index_;
};

/// 系统强调色（DwmGetColorizationColor）缓存核心：
/// - 正常帧直接返回缓存值，零 DWM 同步查询；
/// - 收到 WM_DWMCOLORIZATIONCOLORCHANGED 时立即更新；
/// - 超过低频刷新间隔（默认 30s）或被显式失效后允许重新查询一次。
class SystemAccentCache {
public:
    explicit SystemAccentCache(std::uint64_t refreshIntervalMs = 30'000ULL) noexcept
        : refreshIntervalMs_(refreshIntervalMs == 0 ? 1000ULL : refreshIntervalMs) {}

    bool needsRefresh(std::uint64_t nowMs) const noexcept {
        if (!valid_ || invalidated_) return true;
        if (nowMs < lastQueryMs_) return true;
        return (nowMs - lastQueryMs_) >= refreshIntervalMs_;
    }

    std::uint32_t valueOr(std::uint32_t fallbackRgb) const noexcept {
        return valid_ ? cachedRgb_ : (fallbackRgb & 0xffffffu);
    }

    bool hasValue() const noexcept { return valid_; }

    void updateFromQuery(std::uint32_t rgb, std::uint64_t nowMs) noexcept {
        cachedRgb_ = rgb & 0xffffffu;
        lastQueryMs_ = nowMs;
        valid_ = true;
        invalidated_ = false;
        ++queryUpdates_;
    }

    void onDwmColorizationChanged(std::uint32_t newRgb, std::uint64_t nowMs) noexcept {
        cachedRgb_ = newRgb & 0xffffffu;
        lastQueryMs_ = nowMs;
        valid_ = true;
        invalidated_ = false;
        ++eventUpdates_;
    }

    void invalidate() noexcept {
        invalidated_ = true;
    }

    void reset() noexcept {
        valid_ = false;
        invalidated_ = true;
        cachedRgb_ = 0;
        lastQueryMs_ = 0;
    }

    template <typename QueryFn>
    std::uint32_t resolve(std::uint64_t nowMs, std::uint32_t fallbackRgb, QueryFn&& queryDwm) noexcept {
        if (!needsRefresh(nowMs)) {
            ++cacheHits_;
            return cachedRgb_;
        }
        std::uint32_t queried = 0;
        if (queryDwm(queried)) {
            updateFromQuery(queried, nowMs);
            return cachedRgb_;
        }
        // DWM 查询失败时记录时间避免同毫秒忙等，返回现有缓存或回退色
        lastQueryMs_ = nowMs;
        invalidated_ = false;
        return valueOr(fallbackRgb);
    }

    std::uint64_t cacheHits() const noexcept { return cacheHits_; }
    std::uint64_t queryUpdates() const noexcept { return queryUpdates_; }
    std::uint64_t eventUpdates() const noexcept { return eventUpdates_; }

private:
    std::uint64_t refreshIntervalMs_;
    std::uint64_t lastQueryMs_ = 0;
    std::uint32_t cachedRgb_ = 0;
    bool valid_ = false;
    bool invalidated_ = true;
    std::uint64_t cacheHits_ = 0;
    std::uint64_t queryUpdates_ = 0;
    std::uint64_t eventUpdates_ = 0;
};

} // namespace island::render_cache
