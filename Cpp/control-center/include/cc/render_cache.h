#pragma once

#include "cc/icons.h"
#include "cc/layout.h"
#include "cc/theme.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace dotisle::cc {

inline constexpr std::uint64_t fnv1aHash64(std::string_view text) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char ch : text) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    return hash;
}

inline constexpr std::size_t combineHash(std::size_t seed, std::uint64_t value) noexcept {
    const std::size_t v = static_cast<std::size_t>(value ^ (value >> 32));
    return seed ^ (v + 0x9e3779b9U + (seed << 6) + (seed >> 2));
}

inline std::uint32_t packRgba8(const Color& color) noexcept {
    const auto toByte = [](float channel) noexcept -> std::uint32_t {
        const float clamped = std::clamp(channel, 0.0f, 1.0f);
        return static_cast<std::uint32_t>(std::lround(clamped * 255.0f)) & 0xFFu;
    };
    return (toByte(color.r) << 24) | (toByte(color.g) << 16) | (toByte(color.b) << 8) | toByte(color.a);
}

struct TextFormatKey {
    std::int32_t fontSizeTenths = 0;
    std::uint16_t fontWeight = 400;
    std::uint8_t textAlignment = 0;
    std::uint8_t wordWrapping = 0;
    std::uint8_t paragraphAlignment = 0;
    std::uint64_t fontFamilyHash = 0;
    std::uint64_t localeHash = 0;

    bool operator==(const TextFormatKey&) const noexcept = default;
};

struct TextFormatKeyHash {
    std::size_t operator()(const TextFormatKey& k) const noexcept {
        std::size_t h = 0;
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.fontSizeTenths)));
        h = combineHash(h, k.fontWeight);
        h = combineHash(h, static_cast<std::uint64_t>(k.textAlignment) |
                               (static_cast<std::uint64_t>(k.wordWrapping) << 8) |
                               (static_cast<std::uint64_t>(k.paragraphAlignment) << 16));
        h = combineHash(h, k.fontFamilyHash);
        h = combineHash(h, k.localeHash);
        return h;
    }
};

inline TextFormatKey makeTextFormatKey(float fontSize, std::uint16_t fontWeight, std::uint8_t textAlignment,
                                       std::uint8_t wordWrapping, std::uint8_t paragraphAlignment,
                                       std::string_view fontFamily, std::string_view locale) noexcept {
    return TextFormatKey{
        .fontSizeTenths = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(fontSize * 10.0f))),
        .fontWeight = fontWeight,
        .textAlignment = textAlignment,
        .wordWrapping = wordWrapping,
        .paragraphAlignment = paragraphAlignment,
        .fontFamilyHash = fnv1aHash64(fontFamily),
        .localeHash = fnv1aHash64(locale),
    };
}

// Viewport visibility helper with conservative padding for focus rings, strokes, and press/popup scale effects.
inline bool isItemVisibleInViewport(const Rect& itemRect, const Rect& viewportRect, float offsetX = 0.0f,
                                    float offsetY = 0.0f, float margin = 12.0f) noexcept {
    if (viewportRect.w <= 0.0f || viewportRect.h <= 0.0f) {
        return true;
    }
    const float pad = std::max(0.0f, margin);
    const float left = itemRect.x + offsetX;
    const float right = itemRect.right() + offsetX;
    const float top = itemRect.y + offsetY;
    const float bottom = itemRect.bottom() + offsetY;
    return right >= (viewportRect.x - pad) && left <= (viewportRect.right() + pad) &&
           bottom >= (viewportRect.y - pad) && top <= (viewportRect.bottom() + pad);
}

struct TextLayoutKey {
    std::string text;
    TextFormatKey format{};
    std::int32_t maxWidthQuarterPx = 4;
    std::int32_t maxHeightQuarterPx = 4;
    bool tabularNumerals = false;

    bool operator==(const TextLayoutKey&) const noexcept = default;
};

struct TextLayoutKeyHash {
    std::size_t operator()(const TextLayoutKey& k) const noexcept {
        std::size_t h = 0;
        h = combineHash(h, fnv1aHash64(k.text));
        h = combineHash(h, static_cast<std::uint64_t>(TextFormatKeyHash{}(k.format)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.maxWidthQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.maxHeightQuarterPx)));
        h = combineHash(h, k.tabularNumerals ? 1ULL : 0ULL);
        return h;
    }
};

inline TextLayoutKey makeTextLayoutKey(std::string_view text, const TextFormatKey& format, float maxWidth,
                                       float maxHeight, bool tabularNumerals = false) {
    return TextLayoutKey{
        .text = std::string(text),
        .format = format,
        .maxWidthQuarterPx =
            std::max<std::int32_t>(4, static_cast<std::int32_t>(std::lround(std::max(1.0f, maxWidth) * 4.0f))),
        .maxHeightQuarterPx =
            std::max<std::int32_t>(4, static_cast<std::int32_t>(std::lround(std::max(1.0f, maxHeight) * 4.0f))),
        .tabularNumerals = tabularNumerals,
    };
}

struct SquircleKey {
    std::int32_t widthQuarterPx = 1;
    std::int32_t heightQuarterPx = 1;
    std::int32_t radiusQuarterPx = 0;

    bool operator==(const SquircleKey&) const noexcept = default;
};

struct SquircleKeyHash {
    std::size_t operator()(const SquircleKey& k) const noexcept {
        std::size_t h = 0;
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.widthQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.heightQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.radiusQuarterPx)));
        return h;
    }
};

inline SquircleKey makeSquircleKey(float width, float height, float cornerRadius) noexcept {
    return SquircleKey{
        .widthQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(width * 4.0f))),
        .heightQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(height * 4.0f))),
        .radiusQuarterPx = std::max<std::int32_t>(0, static_cast<std::int32_t>(std::lround(cornerRadius * 4.0f))),
    };
}

struct AsymmetricRectKey {
    std::int32_t widthQuarterPx = 1;
    std::int32_t heightQuarterPx = 1;
    std::int32_t tlQuarterPx = 0;
    std::int32_t trQuarterPx = 0;
    std::int32_t brQuarterPx = 0;
    std::int32_t blQuarterPx = 0;

    bool operator==(const AsymmetricRectKey&) const noexcept = default;
};

struct AsymmetricRectKeyHash {
    std::size_t operator()(const AsymmetricRectKey& k) const noexcept {
        std::size_t h = 0;
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.widthQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.heightQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.tlQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.trQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.brQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.blQuarterPx)));
        return h;
    }
};

inline AsymmetricRectKey makeAsymmetricRectKey(float width, float height, float tl, float tr, float br,
                                               float bl) noexcept {
    const float maxR = std::max(0.0f, std::min(width, height) * 0.5f);
    auto quantR = [maxR](float r) noexcept -> std::int32_t {
        return std::max<std::int32_t>(0, static_cast<std::int32_t>(std::lround(std::clamp(r, 0.0f, maxR) * 4.0f)));
    };
    return AsymmetricRectKey{
        .widthQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(width * 4.0f))),
        .heightQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(height * 4.0f))),
        .tlQuarterPx = quantR(tl),
        .trQuarterPx = quantR(tr),
        .brQuarterPx = quantR(br),
        .blQuarterPx = quantR(bl),
    };
}

struct ArcGaugeKey {
    std::int32_t radiusQuarterPx = 1;
    std::int32_t sweepTenthsDeg = 0;

    bool operator==(const ArcGaugeKey&) const noexcept = default;
};

struct ArcGaugeKeyHash {
    std::size_t operator()(const ArcGaugeKey& k) const noexcept {
        std::size_t h = 0;
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.radiusQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.sweepTenthsDeg)));
        return h;
    }
};

inline ArcGaugeKey makeArcGaugeKey(float radius, float sweepDeg) noexcept {
    const float clampedSweep = std::clamp(sweepDeg, 0.0f, 360.0f);
    return ArcGaugeKey{
        .radiusQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(radius * 4.0f))),
        .sweepTenthsDeg = std::max<std::int32_t>(0, static_cast<std::int32_t>(std::lround(clampedSweep * 10.0f))),
    };
}

struct IconGeometryKey {
    std::uint16_t iconId = 0;

    bool operator==(const IconGeometryKey&) const noexcept = default;
};

struct IconGeometryKeyHash {
    std::size_t operator()(const IconGeometryKey& k) const noexcept { return std::hash<std::uint16_t>{}(k.iconId); }
};

inline IconGeometryKey makeIconGeometryKey(IconId id) noexcept {
    return IconGeometryKey{.iconId = static_cast<std::uint16_t>(id)};
}

struct GradientBrushKey {
    std::uint32_t startRgba = 0;
    std::uint32_t endRgba = 0;
    std::int32_t widthQuarterPx = 1;
    std::int32_t heightQuarterPx = 1;

    bool operator==(const GradientBrushKey&) const noexcept = default;
};

struct GradientBrushKeyHash {
    std::size_t operator()(const GradientBrushKey& k) const noexcept {
        std::size_t h = 0;
        h = combineHash(h, k.startRgba);
        h = combineHash(h, k.endRgba);
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.widthQuarterPx)));
        h = combineHash(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.heightQuarterPx)));
        return h;
    }
};

inline GradientBrushKey makeGradientBrushKey(const Gradient& grad, float width, float height) noexcept {
    return GradientBrushKey{
        .startRgba = packRgba8(grad.start),
        .endRgba = packRgba8(grad.end),
        .widthQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(width * 4.0f))),
        .heightQuarterPx = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(height * 4.0f))),
    };
}

// Bounded O(1) LRU cache suitable for Direct2D / DirectWrite resource handles and cross-platform tests.
template <class Key, class Value, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
class BoundedLruCache {
public:
    explicit BoundedLruCache(std::size_t capacity = 64) noexcept : capacity_(capacity) {}

    [[nodiscard]] Value* find(const Key& key) {
        if (capacity_ == 0) {
            ++misses_;
            return nullptr;
        }
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return nullptr;
        }
        ++hits_;
        entries_.splice(entries_.begin(), entries_, it->second);
        return &it->second->second;
    }

    Value* put(const Key& key, Value value) {
        if (capacity_ == 0) {
            return nullptr;
        }
        if (auto it = index_.find(key); it != index_.end()) {
            it->second->second = std::move(value);
            entries_.splice(entries_.begin(), entries_, it->second);
            return &it->second->second;
        }
        if (entries_.size() >= capacity_) {
            const Key& evictedKey = entries_.back().first;
            index_.erase(evictedKey);
            entries_.pop_back();
            ++evictions_;
        }
        entries_.emplace_front(key, std::move(value));
        index_.emplace(entries_.front().first, entries_.begin());
        return &entries_.front().second;
    }

    template <class Factory> [[nodiscard]] Value* getOrCreate(const Key& key, Factory&& factory) {
        if (auto* existing = find(key)) {
            return existing;
        }
        std::optional<Value> created = std::forward<Factory>(factory)();
        if (!created.has_value()) {
            return nullptr;
        }
        return put(key, std::move(*created));
    }

    void clear() noexcept {
        index_.clear();
        entries_.clear();
    }

    void resetStats() noexcept {
        hits_ = 0;
        misses_ = 0;
        evictions_ = 0;
    }

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    [[nodiscard]] std::uint64_t hits() const noexcept { return hits_; }
    [[nodiscard]] std::uint64_t misses() const noexcept { return misses_; }
    [[nodiscard]] std::uint64_t evictions() const noexcept { return evictions_; }

private:
    using EntryList = std::list<std::pair<Key, Value>>;
    using EntryIter = typename EntryList::iterator;

    std::size_t capacity_ = 64;
    EntryList entries_{};
    std::unordered_map<Key, EntryIter, Hash, KeyEqual> index_{};
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
};

} // namespace dotisle::cc
