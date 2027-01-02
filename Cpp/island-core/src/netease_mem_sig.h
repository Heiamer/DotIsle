#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace island::netease_sig {

constexpr size_t kMaxTextBytes = 32u * 1024u * 1024u;
constexpr size_t kSectionEntryBytes = 40u;
constexpr size_t kPlayerStructBytes = 0xB0u;
constexpr size_t kInfoPtrOffset = 0x50u;
constexpr size_t kStatusOffset = 0x60u;
constexpr size_t kDurationOffset = 0xA8u;
constexpr size_t kSongIdOffset = 0x10u;

struct TextSectionRange {
    size_t start = 0;
    size_t length = 0;
    bool operator==(const TextSectionRange&) const = default;
};

struct X64SignatureLayout {
    size_t playerRva = 0;
    size_t positionRva = 0;
    bool operator==(const X64SignatureLayout&) const = default;
};

namespace detail {

inline bool readU16Le(std::span<const uint8_t> bytes, size_t offset, uint16_t& out) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 2u) return false;
    std::memcpy(&out, bytes.data() + offset, 2u);
    return true;
}

inline bool readU32Le(std::span<const uint8_t> bytes, size_t offset, uint32_t& out) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 4u) return false;
    std::memcpy(&out, bytes.data() + offset, 4u);
    return true;
}

inline bool readI32Le(std::span<const uint8_t> bytes, size_t offset, int32_t& out) noexcept {
    uint32_t raw = 0;
    if (!readU32Le(bytes, offset, raw)) return false;
    std::memcpy(&out, &raw, 4u);
    return true;
}

inline std::optional<std::pair<size_t, size_t>> longestFixedRun(std::span<const int16_t> pattern) noexcept {
    size_t bestStart = 0, bestLen = 0, curStart = 0, curLen = 0;
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] >= 0) {
            if (curLen == 0) curStart = i;
            ++curLen;
            if (curLen > bestLen) {
                bestStart = curStart;
                bestLen = curLen;
            }
        } else {
            curLen = 0;
        }
    }
    if (bestLen == 0) return std::nullopt;
    return std::make_pair(bestStart, bestLen);
}

// 在代码段字节流中用 Horspool 跳跃表查找唯一匹配偏移，存在多处命中时返回 nullopt。
inline std::optional<size_t> findUniquePattern(std::span<const uint8_t> haystack,
                                               std::span<const int16_t> pattern) {
    const size_t patLen = pattern.size();
    if (patLen == 0 || haystack.size() < patLen) return std::nullopt;
    const auto run = longestFixedRun(pattern);
    if (!run) return std::nullopt;
    const auto [anchorStart, anchorLen] = *run;

    std::vector<uint8_t> anchor(anchorLen);
    for (size_t i = 0; i < anchorLen; ++i) anchor[i] = static_cast<uint8_t>(pattern[anchorStart + i]);

    std::vector<std::pair<size_t, uint8_t>> checks;
    checks.reserve(patLen - anchorLen);
    for (size_t i = 0; i < patLen; ++i) {
        if (pattern[i] < 0) continue;
        if (i >= anchorStart && i < anchorStart + anchorLen) continue;
        checks.emplace_back(i, static_cast<uint8_t>(pattern[i]));
    }

    std::array<size_t, 256> shift{};
    shift.fill(anchorLen);
    const size_t lastAnchor = anchorLen - 1u;
    for (size_t k = 0; k < lastAnchor; ++k) {
        shift[anchor[k]] = lastAnchor - k;
    }

    const uint8_t anchorTail = anchor[lastAnchor];
    const size_t limit = haystack.size() - patLen;
    size_t i = 0;
    std::optional<size_t> matched;
    while (i <= limit) {
        const uint8_t tailByte = haystack[i + anchorStart + lastAnchor];
        if (tailByte == anchorTail &&
            std::memcmp(haystack.data() + i + anchorStart, anchor.data(), anchorLen) == 0) {
            bool full = true;
            for (const auto& [idx, expected] : checks) {
                if (haystack[i + idx] != expected) {
                    full = false;
                    break;
                }
            }
            if (full) {
                if (matched.has_value()) return std::nullopt;
                matched = i;
            }
        }
        i += shift[tailByte];
    }
    return matched;
}

inline std::optional<size_t> uniqueRipTarget(std::span<const uint8_t> text,
                                             size_t textRva,
                                             std::span<const int16_t> pattern,
                                             size_t dispOffset) {
    const auto at = findUniquePattern(text, pattern);
    if (!at) return std::nullopt;
    if (*at > text.size() || text.size() - *at < pattern.size()) return std::nullopt;
    if (dispOffset > pattern.size() || pattern.size() - dispOffset < 4u) return std::nullopt;
    int32_t disp = 0;
    if (!readI32Le(text, *at + dispOffset, disp)) return std::nullopt;
    const uint64_t nextRip = static_cast<uint64_t>(textRva) + static_cast<uint64_t>(*at) +
                             static_cast<uint64_t>(dispOffset) + 4ull;
    const int64_t target = static_cast<int64_t>(nextRip) + static_cast<int64_t>(disp);
    if (target <= 0 || target > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) return std::nullopt;
    return static_cast<size_t>(target);
}

inline constexpr int16_t kPlayerPattern[] = {
    0x48, 0x8D, 0x0D, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1,
    0x48, 0x8D, 0x0D, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1,
    0x90, 0x48, 0x8D, 0x0D, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1,
    0x48, 0x8D, 0x05, -1, -1, -1, -1, 0x48, 0x8D, 0xA5, -1, -1, -1, -1,
    0x5F, 0x5D, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
    0x48, 0x89, 0x4C, 0x24, -1, 0x55, 0x57, 0x48, 0x81, 0xEC, -1, -1, -1, -1,
    0x48, 0x8D, 0x6C, 0x24, -1, 0x48, 0x8D, 0x7C, 0x24,
};

inline constexpr int16_t kPositionPattern[] = {
    0x66, 0x0F, 0x2E, 0x0D, -1, -1, -1, -1, 0x7A, -1, 0x75, -1, 0x66, 0x0F, 0x2E, 0x15,
};

} // namespace detail

/// 从 x64 PE32+ 模块头解析 `.text` 虚拟区间。
inline std::optional<TextSectionRange> locateTextSection(std::span<const uint8_t> headers, size_t imageSize) noexcept {
    if (headers.size() < 0x40u || headers[0] != 'M' || headers[1] != 'Z') return std::nullopt;
    uint32_t pe = 0;
    if (!detail::readU32Le(headers, 0x3Cu, pe)) return std::nullopt;
    if (pe > headers.size() || headers.size() - pe < 24u) return std::nullopt;
    if (headers[pe] != 'P' || headers[pe + 1] != 'E' || headers[pe + 2] != 0 || headers[pe + 3] != 0) {
        return std::nullopt;
    }
    const size_t file = static_cast<size_t>(pe) + 4u;
    uint16_t machine = 0, sectionCount = 0, optionalBytes = 0, magic = 0;
    if (!detail::readU16Le(headers, file, machine) || machine != 0x8664u) return std::nullopt;
    if (!detail::readU16Le(headers, file + 2u, sectionCount) || sectionCount == 0 || sectionCount > 96u) {
        return std::nullopt;
    }
    if (!detail::readU16Le(headers, file + 16u, optionalBytes) || optionalBytes < 2u) return std::nullopt;
    const size_t optional = file + 20u;
    if (!detail::readU16Le(headers, optional, magic) || magic != 0x020Bu) return std::nullopt;
    if (optional > headers.size() || headers.size() - optional < optionalBytes) return std::nullopt;
    const size_t table = optional + optionalBytes;
    const size_t tableBytes = static_cast<size_t>(sectionCount) * kSectionEntryBytes;
    if (table > headers.size() || headers.size() - table < tableBytes) return std::nullopt;

    for (uint16_t i = 0; i < sectionCount; ++i) {
        const size_t entry = table + static_cast<size_t>(i) * kSectionEntryBytes;
        if (std::memcmp(headers.data() + entry, ".text\0", 6u) != 0) continue;
        uint32_t vlen = 0, vstart = 0;
        if (!detail::readU32Le(headers, entry + 8u, vlen) || !detail::readU32Le(headers, entry + 12u, vstart)) {
            return std::nullopt;
        }
        if (vstart == 0 || vlen == 0 || vlen > kMaxTextBytes) return std::nullopt;
        const size_t start = static_cast<size_t>(vstart);
        const size_t len = static_cast<size_t>(vlen);
        if (start > imageSize || imageSize - start < len) return std::nullopt;
        return TextSectionRange{start, len};
    }
    return std::nullopt;
}

/// 在 x64 `cloudmusic.dll` 的 `.text` 字节流中定位播放器对象与全局进度 RVA。
inline std::optional<X64SignatureLayout> locateX64SignatureLayout(std::span<const uint8_t> text,
                                                                  size_t textRva,
                                                                  size_t imageSize) {
    const auto player = detail::uniqueRipTarget(text, textRva, detail::kPlayerPattern, 3u);
    const auto position = detail::uniqueRipTarget(text, textRva, detail::kPositionPattern, 4u);
    if (!player || !position) return std::nullopt;
    if (*player > imageSize || imageSize - *player < kPlayerStructBytes) return std::nullopt;
    if (*position > imageSize || imageSize - *position < 8u) return std::nullopt;
    return X64SignatureLayout{*player, *position};
}

} // namespace island::netease_sig
