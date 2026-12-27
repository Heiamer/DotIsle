#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace island::file_shelf_core {

inline constexpr unsigned kMinTtlHours = 0;   // 0 = disabled (never expire)
inline constexpr unsigned kMaxTtlHours = 720; // 30 days
inline constexpr unsigned kDefaultTtlHours = 0;

inline unsigned clampTtlHours(double raw) noexcept {
    if (!std::isfinite(raw)) return kDefaultTtlHours;
    return static_cast<unsigned>(std::clamp(
        std::round(raw),
        static_cast<double>(kMinTtlHours),
        static_cast<double>(kMaxTtlHours)));
}

// Strict real-timestamp TTL check. Never fabricates timestamps:
// - pinned == true is always protected from expiration;
// - ttlHours == 0 disables expiration;
// - addedAtEpoch <= 0 or nowEpoch <= 0 is never treated as expired.
inline bool isItemExpired(int64_t addedAtEpoch, int64_t nowEpoch, unsigned ttlHours, bool pinned = false) noexcept {
    if (pinned || ttlHours == 0u || addedAtEpoch <= 0 || nowEpoch <= 0) {
        return false;
    }
    if (nowEpoch < addedAtEpoch) {
        return false;
    }
    const int64_t ttlSeconds = static_cast<int64_t>(ttlHours) * 3600LL;
    return (nowEpoch - addedAtEpoch) >= ttlSeconds;
}

struct ShelfMeta {
    std::string id;
    int64_t addedAtEpoch = 0;
    bool missing = false;
    bool pinned = false;
    std::string path{};
};

inline std::vector<std::string> collectExpiredIds(
    const std::vector<ShelfMeta>& items,
    int64_t nowEpoch,
    unsigned ttlHours) {
    std::vector<std::string> expired;
    if (ttlHours == 0u || nowEpoch <= 0) return expired;
    for (const auto& item : items) {
        if (isItemExpired(item.addedAtEpoch, nowEpoch, ttlHours, item.pinned)) {
            expired.push_back(item.id);
        }
    }
    return expired;
}

inline std::vector<std::string> collectMissingIds(const std::vector<ShelfMeta>& items) {
    std::vector<std::string> missing;
    for (const auto& item : items) {
        if (item.missing) {
            missing.push_back(item.id);
        }
    }
    return missing;
}

// Batch clear policy: protects pinned entries unless includePinned is explicitly true.
inline std::vector<std::string> collectClearIds(
    const std::vector<ShelfMeta>& items,
    bool includePinned = false) {
    std::vector<std::string> toRemove;
    for (const auto& item : items) {
        if (includePinned || !item.pinned) {
            toRemove.push_back(item.id);
        }
    }
    return toRemove;
}

// Admission gate for adding a brand-new unpinned item:
// Returns false when the shelf is already at/above maxItems and every slot is pinned,
// preventing insert-then-immediate-evict ghost IDs.
inline bool canAcceptNewUnpinnedItem(
    const std::vector<ShelfMeta>& items,
    size_t maxItems) noexcept {
    if (maxItems == 0u) return false;
    if (items.size() < maxItems) return true;
    for (const auto& item : items) {
        if (!item.pinned) return true;
    }
    return false;
}

// Distinguishes item removals from availability/state mutations (e.g. DROPEFFECT_MOVE
// marking a moved file as missing while autoClearAfterDrag == false or item is pinned).
struct DragCompletionSummary {
    unsigned removedCount = 0;
    bool availabilityChanged = false;
    constexpr bool changed() const noexcept {
        return removedCount > 0u || availabilityChanged;
    }
};

// Capacity eviction policy (items ordered newest-first): evicts oldest unpinned
// entries first; only evicts oldest pinned entries if pinned count alone exceeds maxItems.
inline std::vector<std::string> collectEvictionIds(
    const std::vector<ShelfMeta>& items,
    size_t maxItems) {
    std::vector<std::string> evicted;
    if (items.size() <= maxItems) return evicted;
    size_t excess = items.size() - maxItems;
    for (auto it = items.rbegin(); it != items.rend() && excess > 0; ++it) {
        if (!it->pinned) {
            evicted.push_back(it->id);
            --excess;
        }
    }
    for (auto it = items.rbegin(); it != items.rend() && excess > 0; ++it) {
        if (it->pinned) {
            evicted.push_back(it->id);
            --excess;
        }
    }
    return evicted;
}

// Cross-platform Win32 OLE drag-drop constants (matching <ole2.h> values).
inline constexpr uint32_t kDropEffectNone = 0u;
inline constexpr uint32_t kDropEffectCopy = 1u;
inline constexpr uint32_t kDropEffectMove = 2u;
inline constexpr uint32_t kDropEffectLink = 4u;
inline constexpr long kDragDropSDrop = 0x00040100L;   // DRAGDROP_S_DROP
inline constexpr long kDragDropSCancel = 0x00040101L; // DRAGDROP_S_CANCEL

inline constexpr uint32_t allowedDropEffects(bool allowMove = true) noexcept {
    return kDropEffectCopy | kDropEffectLink | (allowMove ? kDropEffectMove : 0u);
}

// Resolves the effective OLE drop effect by combining DoDragDrop's outEffect with
// CFSTR_PERFORMEDDROPEFFECT recorded by IDataObject::SetData (critical for Windows Explorer
// optimized move, where DoDragDrop returns DRAGDROP_S_DROP + DROPEFFECT_NONE while
// CFSTR_PERFORMEDDROPEFFECT carries DROPEFFECT_MOVE).
inline constexpr uint32_t resolveEffectiveDropEffect(
    long dragResultHr,
    uint32_t doDragDropEffect,
    uint32_t performedDropEffect = kDropEffectNone) noexcept {
    if (dragResultHr != kDragDropSDrop) return kDropEffectNone;
    constexpr uint32_t effectiveMask = kDropEffectCopy | kDropEffectMove | kDropEffectLink;
    const uint32_t performed = performedDropEffect & effectiveMask;
    if (performed != kDropEffectNone) {
        return performed;
    }
    return doDragDropEffect & effectiveMask;
}

// Strictly verifies that DoDragDrop completed with DRAGDROP_S_DROP and a valid
// non-zero effective drop effect (COPY / MOVE / LINK). Cancelled or failed drags return false.
inline constexpr bool isSuccessfulDrop(
    long dragResultHr,
    uint32_t dropEffect,
    uint32_t performedDropEffect = kDropEffectNone) noexcept {
    return resolveEffectiveDropEffect(dragResultHr, dropEffect, performedDropEffect) != kDropEffectNone;
}

inline constexpr bool isMoveDropEffect(
    long dragResultHr,
    uint32_t dropEffect,
    uint32_t performedDropEffect = kDropEffectNone) noexcept {
    return (resolveEffectiveDropEffect(dragResultHr, dropEffect, performedDropEffect) & kDropEffectMove) != 0u;
}

inline constexpr bool shouldAutoClearAfterDrag(
    long dragResultHr,
    uint32_t dropEffect,
    bool autoClearAfterDrag,
    uint32_t performedDropEffect = kDropEffectNone) noexcept {
    return autoClearAfterDrag && isSuccessfulDrop(dragResultHr, dropEffect, performedDropEffect);
}

inline std::string toLowerAsciiPath(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

// Collects non-pinned item IDs matching draggedPaths when auto-clear after drag applies.
inline std::vector<std::string> collectAutoClearIdsAfterDrag(
    const std::vector<ShelfMeta>& items,
    const std::vector<std::string>& draggedPaths,
    long dragResultHr,
    uint32_t dropEffect,
    bool autoClearAfterDrag,
    uint32_t performedDropEffect = kDropEffectNone) {
    std::vector<std::string> toRemove;
    if (!shouldAutoClearAfterDrag(dragResultHr, dropEffect, autoClearAfterDrag, performedDropEffect) || draggedPaths.empty()) {
        return toRemove;
    }
    std::vector<std::string> draggedLower;
    draggedLower.reserve(draggedPaths.size());
    for (const auto& p : draggedPaths) {
        draggedLower.push_back(toLowerAsciiPath(p));
    }
    for (const auto& item : items) {
        if (item.pinned || item.path.empty()) continue;
        const std::string itemLower = toLowerAsciiPath(item.path);
        if (std::ranges::find(draggedLower, itemLower) != draggedLower.end()) {
            toRemove.push_back(item.id);
        }
    }
    return toRemove;
}

// Cross-platform Win32 DROPFILES binary serializer (20-byte header + UTF-16LE double-NUL list).
inline constexpr size_t kDropFilesHeaderBytes = 20u;

inline std::vector<uint8_t> buildHDropPayloadBytes(const std::vector<std::u16string>& paths) {
    if (paths.empty()) return {};
    size_t totalChars = 1u; // Final terminating NUL
    for (const auto& p : paths) {
        if (p.empty()) continue;
        totalChars += p.size() + 1u;
    }
    if (totalChars <= 1u) return {};

    std::vector<uint8_t> buf(kDropFilesHeaderBytes + totalChars * 2u, 0u);
    // pFiles = 20 (little-endian uint32)
    buf[0] = static_cast<uint8_t>(kDropFilesHeaderBytes);
    // fWide = 1 (little-endian uint32 at offset 16)
    buf[16] = 1u;

    size_t off = kDropFilesHeaderBytes;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        for (char16_t ch : p) {
            buf[off++] = static_cast<uint8_t>(ch & 0xFFu);
            buf[off++] = static_cast<uint8_t>((ch >> 8u) & 0xFFu);
        }
        buf[off++] = 0u;
        buf[off++] = 0u;
    }
    // Final double-NUL already zero-initialized
    return buf;
}

inline bool parseHDropPayloadBytes(
    const uint8_t* data,
    size_t size,
    std::vector<std::u16string>& outPaths) {
    outPaths.clear();
    if (!data || size < kDropFilesHeaderBytes + 2u) return false;
    const uint32_t pFiles =
        static_cast<uint32_t>(data[0]) |
        (static_cast<uint32_t>(data[1]) << 8u) |
        (static_cast<uint32_t>(data[2]) << 16u) |
        (static_cast<uint32_t>(data[3]) << 24u);
    const uint32_t fWide =
        static_cast<uint32_t>(data[16]) |
        (static_cast<uint32_t>(data[17]) << 8u) |
        (static_cast<uint32_t>(data[18]) << 16u) |
        (static_cast<uint32_t>(data[19]) << 24u);
    if (pFiles < kDropFilesHeaderBytes || pFiles >= size || fWide == 0u) return false;
    if (((size - pFiles) % 2u) != 0u) return false;

    size_t off = pFiles;
    while (off + 2u <= size) {
        std::u16string current;
        while (off + 2u <= size) {
            const char16_t ch = static_cast<char16_t>(
                static_cast<uint16_t>(data[off]) |
                (static_cast<uint16_t>(data[off + 1]) << 8u));
            off += 2u;
            if (ch == 0) break;
            current.push_back(ch);
        }
        if (current.empty()) break;
        outPaths.push_back(std::move(current));
    }
    return !outPaths.empty();
}

} // namespace island::file_shelf_core
