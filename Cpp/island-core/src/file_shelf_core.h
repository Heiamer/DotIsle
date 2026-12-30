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
// - ttlHours == 0 disables expiration;
// - addedAtEpoch <= 0 or nowEpoch <= 0 is never treated as expired.
inline bool isItemExpired(int64_t addedAtEpoch, int64_t nowEpoch, unsigned ttlHours) noexcept {
    if (ttlHours == 0u || addedAtEpoch <= 0 || nowEpoch <= 0) {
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
};

inline constexpr uint32_t kDropEffectNone = 0u;
inline constexpr uint32_t kDropEffectCopy = 1u;
inline constexpr uint32_t kDropEffectMove = 2u;
inline constexpr uint32_t kDropEffectLink = 4u;

enum class FileShelfDragMode {
    Copy,
    Move,
};

inline FileShelfDragMode parseFileShelfDragMode(std::string_view raw) noexcept {
    if (raw == "move" || raw == "MOVE" || raw == "Move") {
        return FileShelfDragMode::Move;
    }
    return FileShelfDragMode::Copy;
}

inline std::string_view fileShelfDragModeToString(FileShelfDragMode mode) noexcept {
    return mode == FileShelfDragMode::Move ? "move" : "copy";
}

// 解析文件暂存架 OLE 拖出的允许效果与首选效果：
// - Copy 模式仅允许复制与链接，避免误移动原文件；
// - Move 模式允许移动/复制/链接，并以移动作为首选语义。
inline uint32_t resolveAllowedDragEffects(FileShelfDragMode mode) noexcept {
    if (mode == FileShelfDragMode::Move) {
        return kDropEffectMove | kDropEffectCopy | kDropEffectLink;
    }
    return kDropEffectCopy | kDropEffectLink;
}

inline uint32_t resolvePreferredDragEffect(FileShelfDragMode mode) noexcept {
    return mode == FileShelfDragMode::Move ? kDropEffectMove : kDropEffectCopy;
}

// 合并 DoDragDrop 返回值与目标通过 CFSTR_PERFORMEDDROPEFFECT 回写的真实效果。
inline uint32_t resolveEffectiveDropEffect(uint32_t doDragDropEffect,
                                           uint32_t performedDropEffect) noexcept {
    if (performedDropEffect != kDropEffectNone) return performedDropEffect;
    return doDragDropEffect;
}

// 判定拖出完成后是否应自动移出暂存架：
// - 置顶条目（pinned）始终受保护，不被自动清理；
// - DROPEFFECT_NONE 表示取消拖放，不清理；
// - 显式执行 DROPEFFECT_MOVE 或开启 autoClearAfterDrag 时清理。
inline bool shouldAutoClearAfterDrag(bool autoClearAfterDrag,
                                     uint32_t dropEffect,
                                     bool pinned) noexcept {
    if (pinned || dropEffect == kDropEffectNone) return false;
    if ((dropEffect & kDropEffectMove) != 0u) return true;
    return autoClearAfterDrag;
}

inline std::vector<std::string> collectExpiredIds(
    const std::vector<ShelfMeta>& items,
    int64_t nowEpoch,
    unsigned ttlHours) {
    std::vector<std::string> expired;
    if (ttlHours == 0u || nowEpoch <= 0) return expired;
    for (const auto& item : items) {
        if (item.pinned) continue;
        if (isItemExpired(item.addedAtEpoch, nowEpoch, ttlHours)) {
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
