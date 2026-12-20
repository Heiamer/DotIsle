#pragma once
// Pure C++23 PE32/PE64 header parser and NetEase process-memory identity parser.
// Decoupled from Win32 OpenProcess/ReadProcessMemory via IMemoryReader for isolated unit & ASan fuzz testing.

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::netease_pe {

inline constexpr uint32_t kSecExec = 0x20000000u;
inline constexpr uint32_t kSecRead = 0x40000000u;
inline constexpr uint32_t kSecWrite = 0x80000000u;

inline constexpr std::string_view kRttiAudio(".?AVAudioPlayer@audio@@\0", 24);
inline constexpr std::string_view kRttiInfo1(".?AVAudioPlayInfo@player@@\0", 27);
inline constexpr std::string_view kRttiInfo2(".?AVAudioPlayInfo@plugin@@\0", 27);

class IMemoryReader {
public:
    virtual ~IMemoryReader() = default;
    [[nodiscard]] virtual std::optional<std::vector<uint8_t>> read(uint64_t addr, size_t len) const = 0;
};

inline bool userPointer(uint64_t p, size_t n) noexcept {
    return p >= 0x10000ull && n <= 0x0000800000000000ull && p <= 0x0000800000000000ull - n;
}

inline bool readU16(std::span<const uint8_t> b, size_t at, uint16_t& out) noexcept {
    if (at > b.size() || b.size() - at < 2u) return false;
    std::memcpy(&out, b.data() + at, 2u);
    return true;
}

inline bool readU32(std::span<const uint8_t> b, size_t at, uint32_t& out) noexcept {
    if (at > b.size() || b.size() - at < 4u) return false;
    std::memcpy(&out, b.data() + at, 4u);
    return true;
}

inline bool readU64(std::span<const uint8_t> b, size_t at, uint64_t& out) noexcept {
    if (at > b.size() || b.size() - at < 8u) return false;
    std::memcpy(&out, b.data() + at, 8u);
    return true;
}

inline bool readF64(std::span<const uint8_t> b, size_t at, double& out) noexcept {
    if (at > b.size() || b.size() - at < 8u) return false;
    std::memcpy(&out, b.data() + at, 8u);
    return true;
}

struct Section {
    size_t rva = 0;
    size_t virtualSize = 0;
    size_t raw = 0;
    size_t rawSize = 0;
    uint32_t flags = 0;

    [[nodiscard]] bool contains(size_t a, size_t n) const noexcept {
        return a >= rva && n <= virtualSize && a - rva <= virtualSize - n;
    }
};

struct Layout {
    size_t audio = 0;
    size_t info = 0;
    size_t secondary = 0;
    size_t secondaryOffset = 0;
    size_t state = 0;
    std::vector<size_t> idFields;
    size_t position = 0;
    size_t buffered = 0;
    size_t duration = 0;
    bool operator==(const Layout& o) const = default;
};

struct Identity {
    uint64_t pointer = 0;
    std::string id;
    std::vector<uint8_t> field;
    std::vector<uint8_t> header;
    bool operator==(const Identity& o) const = default;
};

struct PeImage {
    std::vector<uint8_t> file;
    uint64_t base = 0;
    uint32_t bits = 0;
    size_t size = 0;
    uint32_t timestamp = 0;
    std::vector<Section> sections;
    std::vector<std::pair<size_t, size_t>> functions;

    [[nodiscard]] size_t ptr() const noexcept { return bits / 8u; }

    [[nodiscard]] bool word(std::span<const uint8_t> b, size_t at, uint64_t& out) const noexcept {
        if (bits == 64u) return readU64(b, at, out);
        uint32_t v = 0;
        if (!readU32(b, at, v)) return false;
        out = v;
        return true;
    }

    [[nodiscard]] const Section* section(size_t rva, size_t n) const noexcept {
        for (const auto& s : sections) {
            if (s.contains(rva, n)) return &s;
        }
        return nullptr;
    }

    [[nodiscard]] bool executable(size_t rva, size_t n) const noexcept {
        const auto* s = section(rva, n);
        return s && (s->flags & kSecExec) != 0u;
    }

    [[nodiscard]] bool writable(size_t rva, size_t n) const noexcept {
        const auto* s = section(rva, n);
        return s && (s->flags & kSecWrite) != 0u && (s->flags & kSecExec) == 0u;
    }

    [[nodiscard]] std::optional<std::span<const uint8_t>> at(size_t rva, size_t n) const noexcept {
        const auto* s = section(rva, n);
        if (!s) return std::nullopt;
        const size_t d = rva - s->rva;
        if (d > s->rawSize || s->rawSize - d < n) return std::nullopt;
        if (s->raw > file.size() || file.size() - s->raw < d || file.size() - s->raw - d < n) return std::nullopt;
        return std::span<const uint8_t>(file.data() + s->raw + d, n);
    }

    [[nodiscard]] std::optional<size_t> rvaOf(uint64_t addr) const noexcept {
        if (addr < base) return std::nullopt;
        const uint64_t r = addr - base;
        if (r > size) return std::nullopt;
        if (!section(static_cast<size_t>(r), 1u)) return std::nullopt;
        return static_cast<size_t>(r);
    }

    [[nodiscard]] static std::optional<PeImage> parse(std::vector<uint8_t> data) {
        std::span<const uint8_t> f(data);
        if (f.size() < 0x40u || f[0] != 'M' || f[1] != 'Z') return std::nullopt;
        uint32_t pe = 0;
        if (!readU32(f, 0x3cu, pe)) return std::nullopt;
        if (pe > f.size() || f.size() - pe < 26u) return std::nullopt;
        if (f[pe] != 'P' || f[pe + 1u] != 'E' || f[pe + 2u] != 0u || f[pe + 3u] != 0u) return std::nullopt;
        uint16_t machine = 0;
        uint16_t magic = 0;
        uint16_t count = 0;
        uint16_t optional = 0;
        if (!readU16(f, static_cast<size_t>(pe) + 4u, machine) || !readU16(f, static_cast<size_t>(pe) + 6u, count) ||
            !readU16(f, static_cast<size_t>(pe) + 20u, optional) || !readU16(f, static_cast<size_t>(pe) + 24u, magic)) {
            return std::nullopt;
        }
        uint32_t bits = 0;
        uint32_t minimum = 0;
        if (machine == 0x8664u && magic == 0x20bu) {
            bits = 64u;
            minimum = 240u;
        } else if (machine == 0x14cu && magic == 0x10bu) {
            bits = 32u;
            minimum = 224u;
        } else {
            return std::nullopt;
        }
        if (count == 0u || count > 96u || optional < minimum) return std::nullopt;
        uint32_t imgSize = 0;
        uint32_t ts = 0;
        if (!readU32(f, static_cast<size_t>(pe) + 8u, ts) || !readU32(f, static_cast<size_t>(pe) + 24u + 56u, imgSize))
            return std::nullopt;
        if (imgSize < 4096u || imgSize > 256u * 1024u * 1024u) return std::nullopt;
        uint64_t base = 0;
        if (bits == 64u) {
            if (!readU64(f, static_cast<size_t>(pe) + 24u + 24u, base)) return std::nullopt;
        } else {
            uint32_t b32 = 0;
            if (!readU32(f, static_cast<size_t>(pe) + 24u + 28u, b32)) return std::nullopt;
            base = b32;
        }
        PeImage img;
        img.base = base;
        img.bits = bits;
        img.size = imgSize;
        img.timestamp = ts;
        for (uint16_t i = 0; i < count; ++i) {
            const size_t off = static_cast<size_t>(pe) + 24u + optional + static_cast<size_t>(i) * 40u;
            uint32_t vs = 0;
            uint32_t rv = 0;
            uint32_t rs = 0;
            uint32_t rw = 0;
            uint32_t fl = 0;
            if (!readU32(f, off + 8u, vs) || !readU32(f, off + 12u, rv) || !readU32(f, off + 16u, rs) ||
                !readU32(f, off + 20u, rw) || !readU32(f, off + 36u, fl)) {
                return std::nullopt;
            }
            Section s{rv, vs, rw, rs, fl};
            if (s.rva > img.size || s.virtualSize > img.size - s.rva || s.raw > f.size() ||
                s.rawSize > f.size() - s.raw)
                return std::nullopt;
            for (const auto& o : img.sections) {
                if (s.rva < o.rva + o.virtualSize && o.rva < s.rva + s.virtualSize) return std::nullopt;
            }
            img.sections.push_back(s);
        }
        img.file = std::move(data);
        if (bits == 64u) {
            uint32_t table = 0;
            uint32_t tsize = 0;
            if (!readU32(img.file, static_cast<size_t>(pe) + 24u + 112u + 3u * 8u, table) ||
                !readU32(img.file, static_cast<size_t>(pe) + 24u + 116u + 3u * 8u, tsize)) {
                return std::nullopt;
            }
            if (tsize > 8u * 1024u * 1024u || (tsize % 12u) != 0u) return std::nullopt;
            if (tsize > 0u) {
                auto slice = img.at(table, tsize);
                if (!slice) return std::nullopt;
                for (size_t off = 0; off < slice->size(); off += 12u) {
                    uint32_t st = 0;
                    uint32_t en = 0;
                    readU32(*slice, off, st);
                    readU32(*slice, off + 4u, en);
                    if (st >= en || !img.executable(st, en - st)) return std::nullopt;
                    img.functions.emplace_back(st, en);
                }
                std::sort(img.functions.begin(), img.functions.end());
            }
        }
        return img;
    }
};

inline std::optional<std::string> parsePlayId(std::span<const uint8_t> data, size_t ptrSize, const IMemoryReader& mem) {
    if (ptrSize != 4u && ptrSize != 8u) return std::nullopt;
    auto wordAt = [&](size_t at, uint64_t& out) noexcept -> bool {
        if (ptrSize == 8u) return readU64(data, at, out);
        uint32_t v = 0;
        if (!readU32(data, at, v)) return false;
        out = v;
        return true;
    };
    uint64_t len64 = 0;
    uint64_t cap64 = 0;
    if (!wordAt(16u, len64) || !wordAt(16u + ptrSize, cap64)) return std::nullopt;
    if (len64 == 0u || len64 > 96u || cap64 < len64 || cap64 > 4096u) return std::nullopt;
    const size_t len = static_cast<size_t>(len64);
    std::vector<uint8_t> content;
    if (cap64 < 16u) {
        if (len > 15u || data.size() < len) return std::nullopt;
        content.assign(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(len));
    } else {
        uint64_t p = 0;
        if (!wordAt(0u, p) || !userPointer(p, len)) return std::nullopt;
        auto buf = mem.read(p, len);
        if (!buf || buf->size() < len) return std::nullopt;
        content = std::move(*buf);
        content.resize(len);
    }
    std::string text(reinterpret_cast<const char*>(content.data()), content.size());
    for (unsigned char c : text) {
        if (!std::isalnum(c) && c != '_') return std::nullopt;
    }
    const auto sep = text.find('_');
    std::string id = (sep == std::string::npos) ? text : text.substr(0, sep);
    if (id.empty() || id.size() > 32u) return std::nullopt;
    for (unsigned char c : id) {
        if (!std::isdigit(c)) return std::nullopt;
    }
    return id;
}

inline std::optional<std::vector<uint8_t>> readInfoHeader(const PeImage& image, uint64_t base, const Layout& layout,
                                                          uint64_t p, const IMemoryReader& mem) {
    const size_t ptrSize = image.ptr();
    if (ptrSize == 0u) return std::nullopt;
    if (layout.secondaryOffset > 65536u) return std::nullopt;
    auto data = mem.read(p, layout.secondaryOffset + ptrSize);
    if (!data) return std::nullopt;
    uint64_t w0 = 0;
    uint64_t w1 = 0;
    if (!image.word(*data, 0u, w0) || !image.word(*data, layout.secondaryOffset, w1)) return std::nullopt;
    if (w0 != base + layout.info || w1 != base + layout.secondary) return std::nullopt;
    return data;
}

inline std::optional<Identity> readIdentity(const PeImage& image, uint64_t base, const Layout& layout,
                                            std::span<const uint8_t> objBytes, const IMemoryReader& mem,
                                            std::optional<std::pair<size_t, size_t>>& link,
                                            std::optional<size_t>& idField) {
    uint64_t vtbl = 0;
    if (!image.word(objBytes, 0u, vtbl) || vtbl != base + layout.audio) return std::nullopt;
    const size_t ptrSize = image.ptr();
    if (ptrSize != 4u && ptrSize != 8u) return std::nullopt;
    if (!link) {
        struct Cand {
            uint64_t p;
            size_t at;
            size_t adj;
        };
        std::vector<Cand> cands;
        const size_t limit = std::min<size_t>(objBytes.size(), 512u);
        for (size_t off = ptrSize; off + ptrSize <= limit; off += ptrSize) {
            uint64_t val = 0;
            if (!image.word(objBytes, off, val)) continue;
            for (size_t adj : {size_t(0), layout.secondaryOffset}) {
                if (val < adj) continue;
                const uint64_t p = val - adj;
                if (!userPointer(p, ptrSize)) continue;
                if (readInfoHeader(image, base, layout, p, mem)) cands.push_back({p, off, adj});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.p < b.p; });
        cands.erase(std::unique(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.p == b.p; }),
                    cands.end());
        if (cands.size() != 1u) return std::nullopt;
        link = std::make_pair(cands[0].at, cands[0].adj);
    }
    uint64_t rawPtr = 0;
    if (!image.word(objBytes, link->first, rawPtr) || rawPtr < link->second) return std::nullopt;
    const uint64_t infoPtr = rawPtr - link->second;
    auto hdr = readInfoHeader(image, base, layout, infoPtr, mem);
    if (!hdr) return std::nullopt;
    const size_t strSize = 16u + 2u * ptrSize;
    if (!idField) {
        if (layout.idFields.empty()) return std::nullopt;
        const size_t first = layout.idFields.front();
        bool okFirst = false;
        for (size_t off : layout.idFields) {
            auto buf = mem.read(infoPtr + off, strSize);
            if (buf && parsePlayId(*buf, ptrSize, mem)) {
                if (off == first) okFirst = true;
            }
        }
        if (!okFirst) return std::nullopt;
        idField = first;
    }
    auto field = mem.read(infoPtr + *idField, strSize);
    if (!field) return std::nullopt;
    auto id = parsePlayId(*field, ptrSize, mem);
    if (!id) return std::nullopt;
    return Identity{infoPtr, *id, std::move(*field), std::move(*hdr)};
}

} // namespace island::netease_pe
