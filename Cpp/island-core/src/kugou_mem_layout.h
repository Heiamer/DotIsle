#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace island::kugou_layout {

/// 酷狗播放器对象到当前歌曲对象的字段偏移。
inline constexpr size_t kSongPointerOffset = 0x30u;
/// 歌曲对象到 UTF-16 标题指针的字段偏移。
inline constexpr size_t kCaptionPointerOffset = 0xF8u;
/// 歌曲对象总时长字段偏移（i32 毫秒）。
inline constexpr size_t kDurationOffset = 0x118u;
/// 歌曲对象当前播放进度字段偏移（i64 毫秒）。
inline constexpr size_t kPositionOffset = 0x120u;
/// 歌曲对象 MixSongId 字段偏移（u32）。
inline constexpr size_t kMixSongIdOffset = 0x128u;
/// 合法单曲时间轴上限（24 小时毫秒）。
inline constexpr int64_t kMaxTimelineMs = 86'400'000;

/// PE 模块构建指纹（COFF TimeDateStamp + OptionalHeader SizeOfImage）。
struct PeBuildFingerprint {
    uint32_t timeDateStamp = 0;
    uint32_t sizeOfImage = 0;
    bool operator==(const PeBuildFingerprint&) const = default;
};

using FileVersionQuad = std::array<uint16_t, 4>;

/// 从酷狗 x64 PE32+ 主模块镜像离线解析出的关键 RVA 布局。
struct KuGouModuleLayout {
    size_t rootRva = 0;
    size_t playerVtableRva = 0;
    size_t songVtableRva = 0;
    bool operator==(const KuGouModuleLayout&) const = default;
};

/// 已知酷狗构建的精确偏移档案（配合 PE 构建指纹使用）。
struct KuGouBuildLayout {
    size_t positionRva = 0;
    size_t durationRva = 0;
    std::array<size_t, 4> durationChain{};
    size_t durationChainLen = 0;
    size_t graphRva = 0;
    int64_t durationMsPerUnit = 1;
    bool operator==(const KuGouBuildLayout&) const = default;
};

namespace detail {

inline constexpr uint16_t kDosMagic = 0x5A4Du;
inline constexpr uint16_t kMachineAmd64 = 0x8664u;
inline constexpr uint16_t kPe32PlusMagic = 0x020Bu;
inline constexpr size_t kCoffHeaderSize = 20u;
inline constexpr size_t kSectionHeaderSize = 40u;
inline constexpr uint32_t kSecExec = 0x20000000u;
inline constexpr uint32_t kSecRead = 0x40000000u;
inline constexpr uint32_t kSecWrite = 0x80000000u;
inline constexpr size_t kSongCtorScanWindow = 80u;
inline constexpr size_t kPointerSize = 8u;

inline constexpr int16_t kSingletonPattern[] = {
    0x48, 0x8B, 0x05, -1, -1, -1, -1, 0xBB, 0x01, 0x00, 0x00, 0x00, 0x48, 0x3B, 0xC3, 0x77, -1,
    0x33, 0xC0, 0xF0, 0x48, 0x0F, 0xB1, 0x1D, -1, -1, -1, -1, 0x75, -1, 0x8D, 0x4B, 0x47, 0xE8, -1,
    -1, -1, -1, 0x48, 0x89, 0x44, 0x24, 0x30, 0x48, 0x85, 0xC0, 0x74, 0x0D, 0x48, 0x8B, 0xC8, 0xE8,
    -1, -1, -1, -1, 0x48, 0x8B, 0xD8, 0xEB, 0x02, 0x33, 0xDB, 0xE8, -1, -1, -1, -1, 0x48, 0x8B,
    0xD3, 0x48, 0x8B, 0xC8, 0xE8, -1, -1, -1, -1, 0x48, 0x89, 0x1D, -1, -1, -1, -1,
};

inline constexpr int16_t kRootCtorPattern[] = {
    0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48,
    0x8B, 0xF9, 0x48, 0x8D, 0x15, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0x90, 0x48, 0x8D, 0x05, -1,
    -1, -1, -1, 0x48, 0x89, 0x07, 0x48, 0x8D, 0x05, -1, -1, -1, -1, 0x48, 0x89, 0x47, 0x20, 0x33,
    0xDB, 0x88, 0x5F, 0x28, 0xB9, 0x60, 0x03, 0x00, 0x00, 0xE8, -1, -1, -1, -1, 0x48, 0x89, 0x44,
    0x24, 0x38, 0x48, 0x85, 0xC0, 0x74, 0x0A, 0x48, 0x8B, 0xC8, 0xE8, -1, -1, -1, -1, 0xEB, 0x03,
    0x48, 0x8B, 0xC3, 0x48, 0x89, 0x47, 0x30,
};

inline constexpr int16_t kSongVtableSetupPattern[] = {
    0x48, 0x8D, 0x05, -1, -1, -1, -1, 0x48, 0x89, 0x06, 0x48, 0x8D, 0x05, -1, -1, -1, -1, 0x48,
    0x89, 0x46, 0x08,
};

struct PeSection {
    uint32_t virtualSize = 0;
    uint32_t virtualAddress = 0;
    uint32_t rawSize = 0;
    uint32_t rawOffset = 0;
    uint32_t characteristics = 0;

    bool isExecutable() const noexcept { return (characteristics & kSecExec) != 0u; }
    bool isWritable() const noexcept { return (characteristics & kSecWrite) != 0u; }
    bool isVtableSection() const noexcept {
        return (characteristics & kSecRead) != 0u && (characteristics & (kSecWrite | kSecExec)) == 0u;
    }

    uint64_t virtualSpan() const noexcept { return virtualSize != 0u ? virtualSize : rawSize; }

    bool containsVirtualRange(size_t rva, size_t len) const noexcept {
        const uint64_t start = virtualAddress;
        const uint64_t end = start + virtualSpan();
        const uint64_t reqStart = rva;
        if (reqStart > std::numeric_limits<uint64_t>::max() - len) return false;
        const uint64_t reqEnd = reqStart + len;
        return reqStart >= start && reqEnd <= end;
    }

    std::span<const uint8_t> rawBytes(std::span<const uint8_t> image) const noexcept {
        if (rawOffset >= image.size()) return {};
        const size_t maxInFile = image.size() - rawOffset;
        size_t len = std::min<size_t>(rawSize, maxInFile);
        if (virtualSize != 0u) len = std::min<size_t>(len, virtualSize);
        return image.subspan(rawOffset, len);
    }
};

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

inline bool matchesPattern(std::span<const uint8_t> bytes, std::span<const int16_t> pattern) noexcept {
    if (bytes.size() < pattern.size()) return false;
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] >= 0 && bytes[i] != static_cast<uint8_t>(pattern[i])) return false;
    }
    return true;
}

inline std::optional<size_t> readRipTarget(std::span<const uint8_t> bytes,
                                           size_t baseRva,
                                           size_t dispOffset) noexcept {
    int32_t disp = 0;
    if (!readI32Le(bytes, dispOffset, disp)) return std::nullopt;
    const int64_t nextRip = static_cast<int64_t>(baseRva) + static_cast<int64_t>(dispOffset) + 4ll;
    const int64_t target = nextRip + static_cast<int64_t>(disp);
    if (target < 1ll || target > static_cast<int64_t>(std::numeric_limits<int32_t>::max())) return std::nullopt;
    return static_cast<size_t>(target);
}

inline std::optional<std::vector<PeSection>> parsePe32PlusSections(std::span<const uint8_t> image) {
    uint16_t dosMagic = 0;
    if (image.size() < 0x40u || !readU16Le(image, 0u, dosMagic) || dosMagic != kDosMagic) return std::nullopt;
    uint32_t peOffset = 0;
    if (!readU32Le(image, 0x3Cu, peOffset)) return std::nullopt;
    if (peOffset > image.size() || image.size() - peOffset < 4u + kCoffHeaderSize) return std::nullopt;
    if (image[peOffset] != 'P' || image[peOffset + 1] != 'E' || image[peOffset + 2] != 0 || image[peOffset + 3] != 0) {
        return std::nullopt;
    }
    const size_t coff = static_cast<size_t>(peOffset) + 4u;
    const size_t opt = coff + kCoffHeaderSize;
    uint16_t machine = 0, secCount = 0, optSize = 0, optMagic = 0;
    if (!readU16Le(image, coff, machine) || machine != kMachineAmd64) return std::nullopt;
    if (!readU16Le(image, coff + 2u, secCount) || secCount == 0u || secCount > 128u) return std::nullopt;
    if (!readU16Le(image, coff + 16u, optSize) || optSize < 2u) return std::nullopt;
    if (opt > image.size() || image.size() - opt < optSize) return std::nullopt;
    if (!readU16Le(image, opt, optMagic) || optMagic != kPe32PlusMagic) return std::nullopt;

    const size_t table = opt + optSize;
    const size_t tableBytes = static_cast<size_t>(secCount) * kSectionHeaderSize;
    if (table > image.size() || image.size() - table < tableBytes) return std::nullopt;

    std::vector<PeSection> sections;
    sections.reserve(secCount);
    for (uint16_t i = 0; i < secCount; ++i) {
        const size_t e = table + static_cast<size_t>(i) * kSectionHeaderSize;
        PeSection s{};
        if (!readU32Le(image, e + 8u, s.virtualSize) ||
            !readU32Le(image, e + 12u, s.virtualAddress) ||
            !readU32Le(image, e + 16u, s.rawSize) ||
            !readU32Le(image, e + 20u, s.rawOffset) ||
            !readU32Le(image, e + 36u, s.characteristics)) {
            return std::nullopt;
        }
        sections.push_back(s);
    }
    return sections;
}

inline std::optional<std::span<const uint8_t>> executableSliceAtRva(std::span<const uint8_t> image,
                                                                    std::span<const PeSection> sections,
                                                                    size_t rva) noexcept {
    for (const auto& s : sections) {
        if (!s.isExecutable() || rva < s.virtualAddress) continue;
        const size_t rel = rva - s.virtualAddress;
        const auto bytes = s.rawBytes(image);
        if (rel < bytes.size()) return bytes.subspan(rel);
    }
    return std::nullopt;
}

inline bool isWritableRange(std::span<const PeSection> sections, size_t rva, size_t len) noexcept {
    return std::ranges::any_of(sections, [&](const PeSection& s) {
        return s.isWritable() && s.containsVirtualRange(rva, len);
    });
}

inline bool isVtableRange(std::span<const PeSection> sections, size_t rva, size_t len) noexcept {
    return std::ranges::any_of(sections, [&](const PeSection& s) {
        return s.isVtableSection() && s.containsVirtualRange(rva, len);
    });
}

inline std::optional<size_t> resolveSongVtable(std::span<const uint8_t> image,
                                               std::span<const PeSection> sections,
                                               size_t songCtorRva) noexcept {
    const auto tail = executableSliceAtRva(image, sections, songCtorRva);
    if (!tail) return std::nullopt;
    const auto window = tail->first(std::min(tail->size(), kSongCtorScanWindow));
    constexpr size_t patLen = std::size(kSongVtableSetupPattern);
    if (window.size() < patLen) return std::nullopt;

    std::optional<size_t> found;
    const size_t lastStart = window.size() - patLen;
    for (size_t pos = 0; pos <= lastStart; ++pos) {
        if (!matchesPattern(window.subspan(pos, patLen), kSongVtableSetupPattern)) continue;
        const auto primary = readRipTarget(window, songCtorRva, pos + 3u);
        const auto secondary = readRipTarget(window, songCtorRva, pos + 13u);
        if (!primary || !secondary || *primary == *secondary) continue;
        if (!isVtableRange(sections, *primary, kPointerSize) || !isVtableRange(sections, *secondary, kPointerSize)) {
            continue;
        }
        if (!found) found = *primary;
        else if (*found != *primary) return std::nullopt;
    }
    return found;
}

inline std::optional<KuGouModuleLayout> tryResolveCandidate(std::span<const uint8_t> image,
                                                            std::span<const PeSection> sections,
                                                            std::span<const uint8_t> singletonSlice,
                                                            size_t singletonRva) noexcept {
    const auto rootRva = readRipTarget(singletonSlice, singletonRva, 3u);
    const auto rootCmpxchg = readRipTarget(singletonSlice, singletonRva, 24u);
    const auto rootStore = readRipTarget(singletonSlice, singletonRva, 82u);
    if (!rootRva || !rootCmpxchg || !rootStore || *rootRva != *rootCmpxchg || *rootRva != *rootStore) {
        return std::nullopt;
    }
    if (!isWritableRange(sections, *rootRva, kPointerSize)) return std::nullopt;

    const auto rootCtorRva = readRipTarget(singletonSlice, singletonRva, 52u);
    if (!rootCtorRva) return std::nullopt;
    const auto rootCtorBytes = executableSliceAtRva(image, sections, *rootCtorRva);
    constexpr size_t ctorLen = std::size(kRootCtorPattern);
    if (!rootCtorBytes || rootCtorBytes->size() < ctorLen ||
        !matchesPattern(rootCtorBytes->first(ctorLen), kRootCtorPattern)) {
        return std::nullopt;
    }

    const auto playerVtableRva = readRipTarget(*rootCtorBytes, *rootCtorRva, 34u);
    if (!playerVtableRva || !isVtableRange(sections, *playerVtableRva, kPointerSize)) return std::nullopt;

    const auto songCtorRva = readRipTarget(*rootCtorBytes, *rootCtorRva, 81u);
    if (!songCtorRva) return std::nullopt;
    const auto songVtableRva = resolveSongVtable(image, sections, *songCtorRva);
    if (!songVtableRva || *songVtableRva == *playerVtableRva) return std::nullopt;

    return KuGouModuleLayout{*rootRva, *playerVtableRva, *songVtableRva};
}

} // namespace detail

/// 解析 PE 头缓冲区（前 64 + PE_HEADER 字节）提取构建指纹。
inline std::optional<PeBuildFingerprint> parsePeBuildFingerprint(std::span<const uint8_t> image) noexcept {
    uint16_t dosMagic = 0;
    uint32_t peOffset = 0;
    if (image.size() < 0x40u || !detail::readU16Le(image, 0u, dosMagic) || dosMagic != detail::kDosMagic) {
        return std::nullopt;
    }
    if (!detail::readU32Le(image, 0x3Cu, peOffset) || peOffset == 0u || peOffset > 0x10000u) return std::nullopt;
    constexpr size_t kMinPeLen = 4u + detail::kCoffHeaderSize + 60u;
    if (peOffset > image.size() || image.size() - peOffset < kMinPeLen) return std::nullopt;
    if (image[peOffset] != 'P' || image[peOffset + 1] != 'E' || image[peOffset + 2] != 0 || image[peOffset + 3] != 0) {
        return std::nullopt;
    }
    uint32_t ts = 0, sz = 0;
    if (!detail::readU32Le(image, static_cast<size_t>(peOffset) + 8u, ts) ||
        !detail::readU32Le(image, static_cast<size_t>(peOffset) + 4u + detail::kCoffHeaderSize + 56u, sz)) {
        return std::nullopt;
    }
    return PeBuildFingerprint{ts, sz};
}

/// 从酷狗 x64 PE32+ 模块镜像离线反解唯一确定的单例与虚表 RVA 布局。
inline std::optional<KuGouModuleLayout> resolveKuGouModuleLayout(std::span<const uint8_t> image) {
    const auto sections = detail::parsePe32PlusSections(image);
    if (!sections) return std::nullopt;
    constexpr size_t sigLen = std::size(detail::kSingletonPattern);
    std::optional<KuGouModuleLayout> resolved;

    for (const auto& s : *sections) {
        if (!s.isExecutable()) continue;
        const auto code = s.rawBytes(image);
        if (code.size() < sigLen) continue;
        const size_t lastStart = code.size() - sigLen;
        for (size_t off = 0; off <= lastStart; ++off) {
            if (code[off] != 0x48u || code[off + 1u] != 0x8Bu || code[off + 2u] != 0x05u) continue;
            const auto slice = code.subspan(off, sigLen);
            if (!detail::matchesPattern(slice, detail::kSingletonPattern)) continue;
            const size_t singletonRva = static_cast<size_t>(s.virtualAddress) + off;
            const auto cand = detail::tryResolveCandidate(image, *sections, slice, singletonRva);
            if (!cand) continue;
            if (!resolved) resolved = *cand;
            else if (*resolved != *cand) return std::nullopt;
        }
    }
    return resolved;
}

/// 先按 PE 构建指纹匹配已知偏移档案，登记了指纹的构建绝不降级到文件版本号匹配。
inline std::optional<KuGouBuildLayout> matchKuGouBuildProfile(
    std::optional<PeBuildFingerprint> playerFp,
    std::optional<PeBuildFingerprint> durationFp,
    std::optional<FileVersionQuad> playerVer,
    std::optional<FileVersionQuad> durationVer) noexcept {
    struct Profile {
        KuGouBuildLayout layout;
        std::optional<PeBuildFingerprint> playerFp;
        std::optional<PeBuildFingerprint> durationFp;
        FileVersionQuad legacyPlayerVer;
        FileVersionQuad legacyDurationVer;
    };
    static constexpr KuGouBuildLayout kLegacy{0x3929D8u, 0x023C9B68u, {0x70u, 0x30u, 0u, 0x24u}, 4u, 0x3936A8u, 1000};
    static constexpr Profile kProfiles[] = {
        {KuGouBuildLayout{0x3949F8u, 0x02457698u, {0x30u, 0x118u, 0u, 0u}, 2u, 0x3956C8u, 1},
         PeBuildFingerprint{0x6AC9EC86u, 4'587'520u},
         PeBuildFingerprint{0x6B113F64u, 39'997'440u},
         {1, 2, 0, 523},
         {20, 1, 71, 28046}},
        {KuGouBuildLayout{0x3949F8u, 0x024363D8u, {0x30u, 0x118u, 0u, 0u}, 2u, 0x3956C8u, 1},
         PeBuildFingerprint{0x6AC9EC86u, 4'587'520u},
         PeBuildFingerprint{0x6AE2B74Cu, 39'858'176u},
         {1, 2, 0, 523},
         {20, 1, 61, 28014}},
        {KuGouBuildLayout{0x3929D8u, 0x023C7B68u, {0x70u, 0x30u, 0u, 0x24u}, 4u, 0x3936A8u, 1000},
         std::nullopt,
         std::nullopt,
         {1, 2, 0, 519},
         {20, 1, 51, 27974}},
        {kLegacy, std::nullopt, std::nullopt, {1, 2, 0, 519}, {20, 1, 51, 27972}},
    };
    for (const auto& p : kProfiles) {
        if (p.playerFp && p.durationFp) {
            if (playerFp == p.playerFp && durationFp == p.durationFp) return p.layout;
            continue;
        }
        if (playerVer == p.legacyPlayerVer && durationVer == p.legacyDurationVer) return p.layout;
    }
    return std::nullopt;
}

/// 校验签名解析出的酷狗时间轴读数合法性（毫秒）。
inline bool isValidKuGouTimelineMs(int64_t durationMs, int64_t positionMs) noexcept {
    if (durationMs < 0 || durationMs > kMaxTimelineMs) return false;
    if (positionMs < 0 || positionMs > kMaxTimelineMs) return false;
    if (durationMs == 0 && positionMs > 0) return false;
    if (durationMs > 0 && positionMs > durationMs + 2000) return false;
    return true;
}

} // namespace island::kugou_layout
