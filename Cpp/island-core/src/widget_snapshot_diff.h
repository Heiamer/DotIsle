#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace island::widget_snapshot {

// Bitmask of top-level snapshot domains read by desktop widgets.
enum SnapshotDomainBit : uint32_t {
    DomainNone = 0u,
    DomainSystemMetrics = 1u << 0,
    DomainMedia = 1u << 1,
    DomainTodos = 1u << 2,
    DomainWeather = 1u << 3,
    DomainDeviceBatteries = 1u << 4,
    DomainHydrationToday = 1u << 5,
    DomainReminderPlugins = 1u << 6,
    DomainAiQuota = 1u << 7,
    DomainFocusStats = 1u << 8,
    DomainScreenTime = 1u << 9,
    DomainShelf = 1u << 10,
    DomainDesktopPlugins = 1u << 11,
    DomainTimers = 1u << 12,
    DomainClipboard = 1u << 13,
    DomainAll = (1u << 14) - 1u,
};

inline constexpr size_t kSnapshotDomainCount = 14u;

inline constexpr uint64_t kFnv1aOffsetBasis = 14695981039346656037ull;
inline constexpr uint64_t kFnv1aPrime = 1099511628211ull;

inline uint64_t fnv1a64(std::string_view bytes, uint64_t seed = kFnv1aOffsetBasis) noexcept {
    uint64_t hash = seed;
    for (unsigned char ch : bytes) {
        hash ^= static_cast<uint64_t>(ch);
        hash *= kFnv1aPrime;
    }
    return hash;
}

inline uint64_t fnv1a64Wide(std::wstring_view text, uint64_t seed = kFnv1aOffsetBasis) noexcept {
    uint64_t hash = seed;
    for (wchar_t ch : text) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        hash ^= static_cast<uint64_t>(cp & 0xFFu);
        hash *= kFnv1aPrime;
        hash ^= static_cast<uint64_t>((cp >> 8) & 0xFFu);
        hash *= kFnv1aPrime;
        if constexpr (sizeof(wchar_t) > 2) {
            hash ^= static_cast<uint64_t>((cp >> 16) & 0xFFu);
            hash *= kFnv1aPrime;
            hash ^= static_cast<uint64_t>((cp >> 24) & 0xFFu);
            hash *= kFnv1aPrime;
        }
    }
    return hash;
}

inline uint64_t hashCombine64(uint64_t seed, uint64_t value) noexcept {
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
}

struct SnapshotDomainFingerprints {
    std::array<uint64_t, kSnapshotDomainCount> domains{};

    void setDomain(size_t index, uint64_t hash) noexcept {
        if (index < kSnapshotDomainCount) {
            domains[index] = hash;
        }
    }

    uint64_t combinedForMask(uint32_t mask) const noexcept {
        if (mask == DomainNone) return 0ull;
        uint64_t acc = kFnv1aOffsetBasis;
        for (size_t i = 0; i < kSnapshotDomainCount; ++i) {
            if ((mask & (1u << i)) != 0u) {
                acc = hashCombine64(acc, domains[i] ^ (static_cast<uint64_t>(i + 1u) * 0x517cc1b727220a95ull));
            }
        }
        return acc;
    }
};

// Maps a normalized desktop widget kind to the snapshot domains its renderer reads.
// Any unrecognized or future kind defaults to DomainAll so new widgets never stay stale.
inline uint32_t subscribedDomainsForKind(std::wstring_view kind) noexcept {
    // Pure time / local-OS / config-only widgets: zero top-level snapshot domains.
    if (kind == L"clock" || kind == L"analogClock" || kind == L"worldClock" || kind == L"note" || kind == L"quote" ||
        kind == L"photoFrame" || kind == L"anniversary" || kind == L"countdown" || kind == L"schedule" ||
        kind == L"storage" || kind == L"habitTracker" || kind == L"appFolder" || kind == L"launcher" ||
        kind == L"whiteNoise" || kind == L"quickDock" || kind == L"shortcuts" || kind == L"yearProgress" ||
        kind == L"uptime") {
        return DomainNone;
    }

    if (kind == L"clipboard") {
        return DomainClipboard;
    }

    if (kind == L"system" || kind == L"systemPro" || kind == L"netSpeed" || kind == L"diskSpeed" ||
        kind == L"cpuTemp" || kind == L"volumeSlider") {
        return DomainSystemMetrics;
    }
    if (kind == L"battery") {
        return DomainSystemMetrics | DomainDeviceBatteries;
    }
    if (kind == L"wireless") {
        return DomainDeviceBatteries;
    }
    if (kind == L"music") {
        return DomainMedia;
    }
    if (kind == L"todos" || kind == L"calendar" || kind == L"miniCalendar") {
        return DomainTodos;
    }
    if (kind == L"today") {
        return DomainTodos | DomainSystemMetrics;
    }
    if (kind == L"weather" || kind == L"daylight") {
        return DomainWeather;
    }
    if (kind == L"focus" || kind == L"pomodoro") {
        return DomainTimers;
    }
    if (kind == L"hydration" || kind == L"waterGoal") {
        return DomainHydrationToday | DomainReminderPlugins;
    }
    if (kind == L"aiQuota") {
        return DomainAiQuota;
    }
    if (kind == L"focusStats") {
        return DomainFocusStats;
    }
    if (kind == L"screenTime") {
        return DomainScreenTime;
    }
    if (kind == L"activityRings") {
        return DomainTodos | DomainFocusStats | DomainHydrationToday | DomainReminderPlugins;
    }
    if (kind == L"dropzone") {
        return DomainShelf;
    }
    if (kind == L"plugin") {
        return DomainDesktopPlugins;
    }

    return DomainAll;
}

// Per-widget snapshot diff state. Compares only the domains subscribed by `kind`,
// plus per-widget config, widgetData, and revision.
struct WidgetSnapshotStamp {
    bool initialized = false;
    uint32_t subscribedMask = DomainNone;
    uint64_t domainsHash = 0ull;
    uint64_t configHash = 0ull;
    uint64_t widgetDataHash = 0ull;
    double revision = 0.0;

    bool updateAndShouldDirty(std::wstring_view kind, const SnapshotDomainFingerprints& snap, uint64_t nextConfigHash,
                              uint64_t nextWidgetDataHash, double nextRevision) noexcept {
        const uint32_t nextMask = subscribedDomainsForKind(kind);
        const uint64_t nextDomainsHash = snap.combinedForMask(nextMask);
        const bool changed = !initialized || subscribedMask != nextMask || domainsHash != nextDomainsHash ||
                             configHash != nextConfigHash || widgetDataHash != nextWidgetDataHash ||
                             revision != nextRevision;
        initialized = true;
        subscribedMask = nextMask;
        domainsHash = nextDomainsHash;
        configHash = nextConfigHash;
        widgetDataHash = nextWidgetDataHash;
        revision = nextRevision;
        return changed;
    }

    void reset() noexcept {
        initialized = false;
        subscribedMask = DomainNone;
        domainsHash = 0ull;
        configHash = 0ull;
        widgetDataHash = 0ull;
        revision = 0.0;
    }
};

// Portable cache key for DirectWrite IDWriteTextFormat objects in TextKit.
struct TextFormatCacheKey {
    int32_t sizeDeciPt = 0;
    uint16_t weight = 400;
    uint8_t align = 0;
    bool wrap = false;
    bool numericHero = false;
    bool isClock = false;
    uint64_t localeGeneration = 0;

    bool operator==(const TextFormatCacheKey&) const = default;
};

inline TextFormatCacheKey makeTextFormatCacheKey(float size, uint16_t weight, uint8_t align, bool wrap,
                                                 bool numericHero, bool isClock, uint64_t localeGeneration) noexcept {
    const float safeSize = (std::isfinite(size) && size > 0.f) ? size : 12.f;
    return TextFormatCacheKey{
        static_cast<int32_t>(std::lround(static_cast<double>(safeSize) * 10.0)),
        weight,
        align,
        wrap,
        numericHero,
        isClock,
        localeGeneration,
    };
}

struct TextFormatCacheKeyHash {
    size_t operator()(const TextFormatCacheKey& k) const noexcept {
        uint64_t h = kFnv1aOffsetBasis;
        h = hashCombine64(h, static_cast<uint64_t>(static_cast<uint32_t>(k.sizeDeciPt)));
        h = hashCombine64(h, (static_cast<uint64_t>(k.weight) << 16) | (static_cast<uint64_t>(k.align) << 8) |
                                 (k.wrap ? 1ull : 0ull) | (k.numericHero ? 2ull : 0ull) | (k.isClock ? 4ull : 0ull));
        h = hashCombine64(h, k.localeGeneration);
        return static_cast<size_t>(h);
    }
};

// Bounded single-threaded format cache for DirectWrite IDWriteTextFormat handles.
// Automatically clears when localeGeneration advances or capacity is reached.
template <typename FormatHandle, size_t MaxEntries = 256u> class BoundedTextFormatCache {
public:
    template <typename Factory> FormatHandle getOrCreate(const TextFormatCacheKey& key, Factory&& factory) {
        if (hasLocaleGen_ && key.localeGeneration != lastLocaleGen_) {
            entries_.clear();
        }
        hasLocaleGen_ = true;
        lastLocaleGen_ = key.localeGeneration;

        if (auto it = entries_.find(key); it != entries_.end()) {
            ++hits_;
            return it->second;
        }

        if (entries_.size() >= MaxEntries) {
            entries_.clear();
        }

        ++misses_;
        FormatHandle created = std::forward<Factory>(factory)();
        if (created) {
            entries_.emplace(key, created);
        }
        return created;
    }

    void clear() noexcept {
        entries_.clear();
        hasLocaleGen_ = false;
        lastLocaleGen_ = 0;
    }

    size_t size() const noexcept { return entries_.size(); }
    uint64_t hits() const noexcept { return hits_; }
    uint64_t misses() const noexcept { return misses_; }

private:
    std::unordered_map<TextFormatCacheKey, FormatHandle, TextFormatCacheKeyHash> entries_;
    bool hasLocaleGen_ = false;
    uint64_t lastLocaleGen_ = 0;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
};

} // namespace island::widget_snapshot
