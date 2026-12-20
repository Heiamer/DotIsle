#pragma once
// Pure C++23 lyrics codec and parser (KRC/QRC 3DES + RFC1950/1951 inflate + LRC/word-timing).
// Zero Win32/WinRT dependencies; links third_party/qq-lyric-codec/des.c for QRC 3DES decryption.

#include "json_util.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern "C" {
void three_des_key_setup(const unsigned char key[], unsigned char schedule[][16][6], int mode);
void three_des_crypt(const unsigned char in[], unsigned char out[], const unsigned char key[][16][6]);
}

namespace island::lyrics_codec {

inline constexpr size_t kMaxLyricBytes = 8u * 1024u * 1024u;

inline std::string trimAscii(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return std::string(s);
}

inline std::string stripBom(std::string_view s) {
    if (s.size() >= 3 && static_cast<uint8_t>(s[0]) == 0xEFu && static_cast<uint8_t>(s[1]) == 0xBBu &&
        static_cast<uint8_t>(s[2]) == 0xBFu) {
        s.remove_prefix(3);
    }
    return std::string(s);
}

inline void replaceAll(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

inline std::optional<std::vector<uint8_t>> base64Decode(std::string_view input) {
    std::string cleaned;
    cleaned.reserve(input.size());
    for (char c : input) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') cleaned.push_back(c);
    }
    if (cleaned.empty() || cleaned.size() > kMaxLyricBytes * 3u) return std::nullopt;
    while ((cleaned.size() % 4u) != 0) {
        if ((cleaned.size() % 4u) == 1u) return std::nullopt;
        cleaned.push_back('=');
    }
    auto b64Val = [](char c) noexcept -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    const size_t maxOut = (cleaned.size() / 4u) * 3u;
    if (maxOut > kMaxLyricBytes * 2u) return std::nullopt;
    std::vector<uint8_t> out;
    out.reserve(maxOut);
    for (size_t i = 0; i < cleaned.size(); i += 4) {
        const char c0 = cleaned[i];
        const char c1 = cleaned[i + 1];
        const char c2 = cleaned[i + 2];
        const char c3 = cleaned[i + 3];
        const int v0 = b64Val(c0);
        const int v1 = b64Val(c1);
        if (v0 < 0 || v1 < 0) return std::nullopt;
        const bool p2 = (c2 == '=');
        const bool p3 = (c3 == '=');
        if (p2 && !p3) return std::nullopt;
        if ((p2 || p3) && i + 4 != cleaned.size()) return std::nullopt;
        const int v2 = p2 ? 0 : b64Val(c2);
        const int v3 = p3 ? 0 : b64Val(c3);
        if (v2 < 0 || v3 < 0) return std::nullopt;
        out.push_back(static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
        if (!p2) out.push_back(static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        if (!p3) out.push_back(static_cast<uint8_t>(((v2 & 0x03) << 6) | v3));
    }
    return out;
}

// ---------- Pure C++23 RFC1950 / RFC1951 Zlib Inflate (KRC & QRC decompression) ----------

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint32_t buf = 0;
    int bits = 0;

    bool ensure(int n) noexcept {
        while (bits < n) {
            if (pos >= size) return false;
            buf |= static_cast<uint32_t>(data[pos++]) << bits;
            bits += 8;
        }
        return true;
    }

    uint32_t read(int n) noexcept {
        if (n == 0) return 0;
        if (!ensure(n)) return 0xFFFFFFFFu;
        const uint32_t v = buf & ((1u << n) - 1u);
        buf >>= n;
        bits -= n;
        return v;
    }

    void alignByte() noexcept {
        const int drop = bits & 7;
        buf >>= drop;
        bits -= drop;
    }
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool build(const int* lengths, int num) {
        count.fill(0);
        for (int i = 0; i < num; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
            ++count[static_cast<size_t>(lengths[i])];
        }
        if (count[0] == num) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[static_cast<size_t>(len)];
            if (left < 0) return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        for (int len = 1; len < kMaxBits; ++len)
            offs[static_cast<size_t>(len + 1)] = offs[static_cast<size_t>(len)] + count[static_cast<size_t>(len)];
        symbols.assign(static_cast<size_t>(num), 0);
        for (int sym = 0; sym < num; ++sym) {
            if (lengths[sym] != 0) symbols[static_cast<size_t>(offs[static_cast<size_t>(lengths[sym])]++)] = sym;
        }
        return true;
    }

    int decode(BitReader& br) const noexcept {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            const uint32_t b = br.read(1);
            if (b == 0xFFFFFFFFu) return -1;
            code |= static_cast<int>(b);
            const int c = count[static_cast<size_t>(len)];
            if (code - c < first) {
                const int symIdx = index + (code - first);
                if (symIdx < 0 || static_cast<size_t>(symIdx) >= symbols.size()) return -1;
                return symbols[static_cast<size_t>(symIdx)];
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

inline std::optional<std::string> zlibInflate(const uint8_t* data, size_t size) {
    if (!data || size < 6) return std::nullopt;
    const uint8_t cmf = data[0];
    const uint8_t flg = data[1];
    if ((cmf & 0x0Fu) != 8u || (((static_cast<uint32_t>(cmf) << 8) | flg) % 31u) != 0u) return std::nullopt;
    const size_t start = (flg & 0x20u) ? 6u : 2u;
    if (start >= size) return std::nullopt;

    BitReader br{data + start, size - start, 0, 0, 0};
    std::string out;
    out.reserve(std::min<size_t>(size * 4u, kMaxLyricBytes));

    static constexpr int kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                         31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                          2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr int kDistBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                          33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                          1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                           6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static constexpr int kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

    bool bfinal = false;
    while (!bfinal) {
        const uint32_t bf = br.read(1);
        const uint32_t btype = br.read(2);
        if (bf == 0xFFFFFFFFu || btype == 0xFFFFFFFFu || btype == 3u) return std::nullopt;
        bfinal = (bf != 0u);

        if (btype == 0u) {
            br.alignByte();
            const uint32_t len = br.read(16);
            const uint32_t nlen = br.read(16);
            if (len == 0xFFFFFFFFu || nlen == 0xFFFFFFFFu || ((len ^ 0xFFFFu) & 0xFFFFu) != nlen) return std::nullopt;
            if (out.size() + len > kMaxLyricBytes) return std::nullopt;
            for (uint32_t i = 0; i < len; ++i) {
                const uint32_t ch = br.read(8);
                if (ch == 0xFFFFFFFFu) return std::nullopt;
                out.push_back(static_cast<char>(ch));
            }
        } else {
            HuffTable litTable;
            HuffTable distTable;
            if (btype == 1u) {
                int litLen[288];
                int distLen[32];
                for (int i = 0; i <= 143; ++i)
                    litLen[i] = 8;
                for (int i = 144; i <= 255; ++i)
                    litLen[i] = 9;
                for (int i = 256; i <= 279; ++i)
                    litLen[i] = 7;
                for (int i = 280; i <= 287; ++i)
                    litLen[i] = 8;
                for (int i = 0; i < 32; ++i)
                    distLen[i] = 5;
                if (!litTable.build(litLen, 288) || !distTable.build(distLen, 32)) return std::nullopt;
            } else {
                const uint32_t hlit = br.read(5);
                const uint32_t hdist = br.read(5);
                const uint32_t hclen = br.read(4);
                if (hlit == 0xFFFFFFFFu || hdist == 0xFFFFFFFFu || hclen == 0xFFFFFFFFu) return std::nullopt;
                const int nlit = static_cast<int>(hlit) + 257;
                const int ndist = static_cast<int>(hdist) + 1;
                const int ncode = static_cast<int>(hclen) + 4;
                if (nlit > 286 || ndist > 30) return std::nullopt;
                int clen[19]{};
                for (int i = 0; i < ncode; ++i) {
                    const uint32_t v = br.read(3);
                    if (v == 0xFFFFFFFFu) return std::nullopt;
                    clen[kOrder[i]] = static_cast<int>(v);
                }
                HuffTable codeTable;
                if (!codeTable.build(clen, 19)) return std::nullopt;
                std::vector<int> lengths(static_cast<size_t>(nlit + ndist), 0);
                int idx = 0;
                while (idx < nlit + ndist) {
                    const int sym = codeTable.decode(br);
                    if (sym < 0) return std::nullopt;
                    if (sym < 16) {
                        lengths[static_cast<size_t>(idx++)] = sym;
                    } else {
                        int repeat = 0;
                        int val = 0;
                        if (sym == 16) {
                            if (idx == 0) return std::nullopt;
                            val = lengths[static_cast<size_t>(idx - 1)];
                            const uint32_t r = br.read(2);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 3 + static_cast<int>(r);
                        } else if (sym == 17) {
                            const uint32_t r = br.read(3);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 3 + static_cast<int>(r);
                        } else if (sym == 18) {
                            const uint32_t r = br.read(7);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 11 + static_cast<int>(r);
                        } else {
                            return std::nullopt;
                        }
                        if (idx + repeat > nlit + ndist) return std::nullopt;
                        while (repeat-- > 0)
                            lengths[static_cast<size_t>(idx++)] = val;
                    }
                }
                if (!litTable.build(lengths.data(), nlit) || !distTable.build(lengths.data() + nlit, ndist))
                    return std::nullopt;
            }
            for (;;) {
                const int sym = litTable.decode(br);
                if (sym < 0) return std::nullopt;
                if (sym < 256) {
                    if (out.size() + 1u > kMaxLyricBytes) return std::nullopt;
                    out.push_back(static_cast<char>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int li = sym - 257;
                    if (li >= 29) return std::nullopt;
                    const uint32_t le = br.read(kLenExtra[li]);
                    if (le == 0xFFFFFFFFu) return std::nullopt;
                    const int length = kLenBase[li] + static_cast<int>(le);
                    const int di = distTable.decode(br);
                    if (di < 0 || di >= 30) return std::nullopt;
                    const uint32_t de = br.read(kDistExtra[di]);
                    if (de == 0xFFFFFFFFu) return std::nullopt;
                    const size_t dist = static_cast<size_t>(kDistBase[di] + static_cast<int>(de));
                    if (dist == 0 || dist > out.size() || out.size() + static_cast<size_t>(length) > kMaxLyricBytes)
                        return std::nullopt;
                    for (int k = 0; k < length; ++k)
                        out.push_back(out[out.size() - dist]);
                }
            }
        }
    }
    while (!out.empty() && out.back() == '\0')
        out.pop_back();
    return stripBom(out);
}

inline std::optional<std::string> decryptKrc(std::string_view input) {
    if (input.empty() || input.size() > kMaxLyricBytes * 2u) return std::nullopt;
    std::string trimmed = trimAscii(input);
    if (!trimmed.empty() && trimmed.front() == '[') return stripBom(trimmed);
    std::vector<uint8_t> decoded;
    if (input.starts_with("krc1")) {
        decoded.assign(input.begin(), input.end());
    } else {
        auto b = base64Decode(trimmed);
        if (!b) return std::nullopt;
        decoded = std::move(*b);
    }
    if (decoded.size() < 5u || std::memcmp(decoded.data(), "krc1", 4) != 0) return std::nullopt;
    static constexpr uint8_t kKey[16] = {64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105};
    std::vector<uint8_t> comp(decoded.size() - 4u);
    for (size_t i = 0; i < comp.size(); ++i)
        comp[i] = static_cast<uint8_t>(decoded[4u + i] ^ kKey[i % 16u]);
    return zlibInflate(comp.data(), comp.size());
}

inline std::optional<std::string> decryptQrc(std::string_view hex) {
    if (hex.empty() || hex.size() > kMaxLyricBytes * 2u || (hex.size() % 16u) != 0u) return std::nullopt;
    auto hexVal = [](char c) noexcept -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::vector<uint8_t> cipher(hex.size() / 2u);
    for (size_t i = 0; i < cipher.size(); ++i) {
        const int hi = hexVal(hex[2u * i]);
        const int lo = hexVal(hex[2u * i + 1u]);
        if (hi < 0 || lo < 0) return std::nullopt;
        cipher[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    static constexpr unsigned char kQrcKey[24] = {'!', '@', '#', ')', '(', '*', '$', '%', '1', '2', '3', 'Z',
                                                  'X', 'C', '!', '@', '!', '@', '#', ')', '(', 'N', 'H', 'L'};
    unsigned char schedule[3][16][6]{};
    three_des_key_setup(kQrcKey, schedule, 1 /* DES_DECRYPT */);
    std::vector<uint8_t> plain(cipher.size());
    for (size_t i = 0; i < cipher.size(); i += 8u) {
        three_des_crypt(cipher.data() + i, plain.data() + i, schedule);
    }
    return zlibInflate(plain.data(), plain.size());
}

// ---------- LRC / KRC / QRC / YRC parsers ----------

struct WordSpan {
    uint64_t at = 0;
    uint64_t until = 0;
    std::string text;
};

struct LyricLine {
    uint64_t at = 0;
    uint64_t until = 0;
    std::string text;
    std::string translation;
    std::string romanization;
    std::vector<WordSpan> words;
};

inline std::optional<uint64_t> parseStampMs(std::string_view s) {
    const auto colon = s.find(':');
    if (colon == std::string_view::npos || colon == 0) return std::nullopt;
    uint64_t mins = 0;
    for (size_t i = 0; i < colon; ++i) {
        if (s[i] < '0' || s[i] > '9') return std::nullopt;
        if (mins > 100000000ull) return std::nullopt;
        mins = mins * 10u + static_cast<uint64_t>(s[i] - '0');
    }
    std::string_view secPart = s.substr(colon + 1);
    while (!secPart.empty() && (secPart.front() == ' ' || secPart.front() == '\t'))
        secPart.remove_prefix(1);
    if (secPart.empty()) return std::nullopt;
    char* endPtr = nullptr;
    std::string tmp(secPart);
    const double secs = std::strtod(tmp.c_str(), &endPtr);
    if (endPtr == tmp.c_str() || !std::isfinite(secs)) return std::nullopt;
    const double ms = (static_cast<double>(mins) * 60.0 + secs) * 1000.0 + 0.5;
    if (!std::isfinite(ms) || ms < 0.0 || ms > 864000000.0) return std::nullopt;
    return static_cast<uint64_t>(ms);
}

inline void finishLines(std::vector<LyricLine>& lines) {
    std::stable_sort(lines.begin(), lines.end(), [](const LyricLine& a, const LyricLine& b) { return a.at < b.at; });
    for (size_t i = 0; i < lines.size(); ++i) {
        const uint64_t end = (i + 1u < lines.size()) ? lines[i + 1u].at : (lines[i].at + 6000u);
        uint64_t resolvedEnd = lines[i].until;
        if (!lines[i].words.empty()) {
            resolvedEnd = std::max(resolvedEnd, lines[i].words.back().until);
        } else if (resolvedEnd == 0) {
            resolvedEnd = end;
        }
        lines[i].until = std::max(resolvedEnd, lines[i].at + 1u);
    }
}

inline std::vector<LyricLine> parseLrcLines(std::string_view input) {
    std::vector<LyricLine> out;
    std::string clean = stripBom(input);
    std::string_view restAll = clean;
    while (!restAll.empty()) {
        const auto nl = restAll.find('\n');
        std::string_view raw = (nl == std::string_view::npos) ? restAll : restAll.substr(0, nl);
        restAll.remove_prefix((nl == std::string_view::npos) ? restAll.size() : nl + 1u);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        std::vector<uint64_t> times;
        std::string_view r = raw;
        while (!r.empty() && r.front() == '[') {
            const auto end = r.find(']');
            if (end == std::string_view::npos) break;
            auto ms = parseStampMs(r.substr(1, end - 1));
            if (!ms) {
                times.clear();
                break;
            }
            times.push_back(*ms);
            r.remove_prefix(end + 1u);
        }
        while (!r.empty() && (r.front() == ' ' || r.front() == '\t'))
            r.remove_prefix(1);
        while (!r.empty() && (r.back() == ' ' || r.back() == '\t'))
            r.remove_suffix(1);
        if (r.empty() || times.empty()) continue;
        for (uint64_t at : times) {
            LyricLine ln;
            ln.at = at;
            ln.text = std::string(r);
            out.push_back(std::move(ln));
        }
    }
    finishLines(out);
    return out;
}

inline std::string unwrapQrcXml(std::string s) {
    s = stripBom(s);
    if (s.contains("<Lyric_1")) {
        auto pos = s.find("LyricContent=\"");
        if (pos == std::string::npos) return {};
        pos += 14u;
        const auto end = s.find('"', pos);
        if (end == std::string::npos) return {};
        s = s.substr(pos, end - pos);
        replaceAll(s, "&quot;", "\"");
        replaceAll(s, "&apos;", "'");
        replaceAll(s, "&lt;", "<");
        replaceAll(s, "&gt;", ">");
        replaceAll(s, "&amp;", "&");
    }
    return s;
}

inline std::vector<std::string_view> splitUtf8Codepoints(std::string_view s) {
    std::vector<std::string_view> cps;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((b & 0x80u) == 0u) {
            len = 1;
        } else if ((b & 0xE0u) == 0xC0u) {
            len = 2;
        } else if ((b & 0xF0u) == 0xE0u) {
            len = 3;
        } else if ((b & 0xF8u) == 0xF0u) {
            len = 4;
        }
        if (i + len > s.size()) len = 1;
        cps.push_back(s.substr(i, len));
        i += len;
    }
    return cps;
}

inline std::vector<LyricLine> parseWordLines(std::string_view input, std::string_view fmt) {
    const bool isQrc = (fmt == "Qrc");
    const bool isKrc = (fmt == "Krc");
    const bool isYrc = (fmt == "Yrc");
    std::string s = isQrc ? unwrapQrcXml(std::string(input)) : stripBom(input);
    if (isKrc) {
        replaceAll(s, "&apos;", "'");
        replaceAll(s, "&quot;", "\"");
        replaceAll(s, "&amp;", "&");
    }

    std::vector<LyricLine> out;
    std::string_view all = s;
    while (!all.empty()) {
        const auto nl = all.find('\n');
        std::string_view raw = (nl == std::string_view::npos) ? all : all.substr(0, nl);
        all.remove_prefix((nl == std::string_view::npos) ? all.size() : nl + 1u);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        if (isYrc) {
            while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
                raw.remove_prefix(1);
        }
        uint64_t at = 0;
        uint64_t length = 0;
        bool hasHead = false;
        std::string_view body;
        if (!raw.empty() && raw.front() == '[') {
            const auto close = raw.find(']');
            if (close != std::string_view::npos) {
                const std::string_view inside = raw.substr(1, close - 1);
                const auto comma = inside.find(',');
                if (comma != std::string_view::npos) {
                    const auto r1 = std::from_chars(inside.data(), inside.data() + comma, at);
                    const auto r2 = std::from_chars(inside.data() + comma + 1, inside.data() + inside.size(), length);
                    if (r1.ec == std::errc{} && r1.ptr == inside.data() + comma && r2.ec == std::errc{} &&
                        r2.ptr == inside.data() + inside.size()) {
                        hasHead = true;
                        body = raw.substr(close + 1);
                    }
                }
            }
        }
        if (!hasHead) {
            if (isYrc && !raw.empty() && raw.front() == '[') {
                const auto close = raw.find(']');
                if (close != std::string_view::npos) {
                    if (auto ms = parseStampMs(raw.substr(1, close - 1))) {
                        std::string_view t = raw.substr(close + 1);
                        while (!t.empty() && (t.back() == ' ' || t.back() == '\t'))
                            t.remove_suffix(1);
                        if (!t.empty()) {
                            LyricLine ln;
                            ln.at = *ms;
                            ln.text = std::string(t);
                            out.push_back(std::move(ln));
                        }
                    }
                }
            }
            continue;
        }

        struct Tag {
            size_t start;
            size_t end;
            int64_t t1;
            int64_t t2;
        };
        std::vector<Tag> tags;
        const char openCh = isKrc ? '<' : '(';
        const char closeCh = isKrc ? '>' : ')';
        for (size_t i = 0; i < body.size(); ++i) {
            if (body[i] != openCh) continue;
            const auto end = body.find(closeCh, i + 1);
            if (end == std::string_view::npos) break;
            const std::string_view inside = body.substr(i + 1, end - i - 1);
            const auto c1 = inside.find(',');
            if (c1 == std::string_view::npos) continue;
            const std::string_view s1 = inside.substr(0, c1);
            const std::string_view rest2 = inside.substr(c1 + 1);
            const auto c2 = rest2.find(',');
            if ((isYrc || isKrc) && c2 == std::string_view::npos) continue;
            if (isQrc && c2 != std::string_view::npos) continue;
            const std::string_view s2 = (c2 == std::string_view::npos) ? rest2 : rest2.substr(0, c2);
            int64_t v1 = 0;
            int64_t v2 = 0;
            const auto p1 = std::from_chars(s1.data(), s1.data() + s1.size(), v1);
            const auto p2 = std::from_chars(s2.data(), s2.data() + s2.size(), v2);
            if (p1.ec == std::errc{} && p1.ptr == s1.data() + s1.size() && p2.ec == std::errc{} &&
                p2.ptr == s2.data() + s2.size()) {
                if (isQrc && (v1 < 0 || v2 < 0)) continue;
                tags.push_back({i, end + 1, v1, v2});
                i = end;
            }
        }

        LyricLine ln;
        ln.at = at;
        size_t pos = 0;
        for (size_t i = 0; i < tags.size(); ++i) {
            const auto& tg = tags[i];
            if (!isQrc && tg.start != pos) break;
            const std::string_view token =
                isQrc ? body.substr(pos, tg.start - pos)
                      : body.substr(tg.end, (i + 1 < tags.size() ? tags[i + 1].start : body.size()) - tg.end);
            pos = isQrc ? tg.end : (i + 1 < tags.size() ? tags[i + 1].start : body.size());
            if (token.empty()) continue;
            uint64_t wStart = 0;
            if (isKrc) {
                if (tg.t1 >= 0) {
                    const uint64_t add = static_cast<uint64_t>(tg.t1);
                    wStart = (add <= UINT64_MAX - at) ? (at + add) : UINT64_MAX;
                } else {
                    const uint64_t sub = static_cast<uint64_t>(-(tg.t1 + 1)) + 1u;
                    wStart = (at > sub) ? (at - sub) : 0u;
                }
            } else {
                wStart = (tg.t1 > 0) ? static_cast<uint64_t>(tg.t1) : 0u;
            }
            const uint64_t wDur = static_cast<uint64_t>(std::max<int64_t>(tg.t2, 1));
            const uint64_t wEnd = (wDur <= UINT64_MAX - wStart) ? (wStart + wDur) : UINT64_MAX;
            ln.text.append(token);
            ln.words.push_back(WordSpan{wStart, wEnd, std::string(token)});
        }

        if (ln.words.empty() && isKrc) {
            std::string cleaned;
            for (size_t i = 0; i < body.size();) {
                if (body[i] == '<') {
                    const auto end = body.find('>', i + 1);
                    if (end == std::string_view::npos) break;
                    i = end + 1;
                } else {
                    cleaned.push_back(body[i++]);
                }
            }
            ln.text = trimAscii(cleaned);
            const auto cps = splitUtf8Codepoints(ln.text);
            if (!cps.empty()) {
                const uint64_t total = std::max<uint64_t>(length, static_cast<uint64_t>(cps.size()) * 120u);
                for (size_t i = 0; i < cps.size(); ++i) {
                    const uint64_t st = at + (static_cast<uint64_t>(i) * total) / static_cast<uint64_t>(cps.size());
                    const uint64_t en = std::max(
                        at + (static_cast<uint64_t>(i + 1u) * total) / static_cast<uint64_t>(cps.size()), st + 1u);
                    ln.words.push_back(WordSpan{st, en, std::string(cps[i])});
                }
            }
        }
        if (!isQrc) {
            while (!ln.text.empty() && (ln.text.back() == ' ' || ln.text.back() == '\t'))
                ln.text.pop_back();
        }
        if (!ln.text.empty() && !ln.words.empty()) out.push_back(std::move(ln));
    }
    finishLines(out);

    // KRC embedded [language:base64] translation & romanization
    if (isKrc && !out.empty()) {
        std::string_view all2 = s;
        while (!all2.empty()) {
            const auto nl = all2.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? all2 : all2.substr(0, nl);
            all2.remove_prefix((nl == std::string_view::npos) ? all2.size() : nl + 1u);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.starts_with("[language:") && line.ends_with("]")) {
                const auto encoded = line.substr(10, line.size() - 11);
                if (auto bytes = base64Decode(encoded)) {
                    const std::string_view jsonText(reinterpret_cast<const char*>(bytes->data()), bytes->size());
                    json_util::ParseOptions opts{};
                    opts.stripBom = true;
                    opts.maxDepth = 16;
                    if (auto doc = json_util::parseJson(jsonText, opts); doc && doc->isObject()) {
                        if (const auto* groupsVal = doc->find("content"); groupsVal && groupsVal->isArray()) {
                            for (const auto& gVal : groupsVal->asArray()) {
                                if (!gVal.isObject()) continue;
                                const auto* typeVal = gVal.find("type");
                                if (!typeVal || !typeVal->isNumber()) continue;
                                const double kindNum = typeVal->asNumber();
                                if (!std::isfinite(kindNum) || (kindNum != 0.0 && kindNum != 1.0)) continue;
                                const int kind = static_cast<int>(kindNum);
                                const auto* rowsVal = gVal.find("lyricContent");
                                if (!rowsVal || !rowsVal->isArray()) continue;
                                const auto& rows = rowsVal->asArray();
                                for (size_t i = 0; i < out.size() && i < rows.size(); ++i) {
                                    if (!rows[i].isArray()) continue;
                                    std::string joined;
                                    for (const auto& partVal : rows[i].asArray()) {
                                        if (!partVal.isString()) continue;
                                        const std::string& part = partVal.asString();
                                        if (kind == 0 && !joined.empty() && !part.empty() && joined.back() != ' ' &&
                                            part.front() != ' ') {
                                            joined.push_back(' ');
                                        }
                                        joined.append(part);
                                    }
                                    joined = trimAscii(joined);
                                    if (kind == 0)
                                        out[i].romanization = std::move(joined);
                                    else
                                        out[i].translation = std::move(joined);
                                }
                            }
                        }
                    }
                }
                break;
            }
        }
    }
    return out;
}

inline void attachSecondary(std::vector<LyricLine>& main, const std::vector<LyricLine>& extra, bool romanization) {
    if (main.empty() || extra.empty()) return;
    auto diff = [](uint64_t a, uint64_t b) noexcept { return a > b ? a - b : b - a; };
    size_t cursor = 0;
    for (const auto& e : extra) {
        while (cursor + 1u < main.size() && diff(main[cursor + 1u].at, e.at) <= diff(main[cursor].at, e.at)) {
            ++cursor;
        }
        if (diff(main[cursor].at, e.at) > 1500u) continue;
        std::string& target = romanization ? main[cursor].romanization : main[cursor].translation;
        if (target.empty()) target = e.text;
    }
}

inline void alignPreview(std::vector<LyricLine>& lines, uint64_t offset, uint64_t fullDur, uint64_t playDur) {
    if (offset == 0) return;
    const uint64_t end = offset + playDur;
    std::vector<uint64_t> starts;
    starts.reserve(lines.size());
    for (const auto& c : lines)
        starts.push_back(c.at);
    std::vector<LyricLine> kept;
    for (size_t i = 0; i < lines.size(); ++i) {
        auto& c = lines[i];
        const uint64_t lineEnd =
            !c.words.empty() ? c.words.back().until : (i + 1u < starts.size() ? starts[i + 1u] : fullDur);
        if (lineEnd <= offset || c.at >= end) continue;
        if (!c.words.empty()) {
            std::vector<WordSpan> wkept;
            std::string rebuilt;
            for (auto& w : c.words) {
                if (w.until <= offset || w.at >= end) continue;
                w.at = (w.at > offset) ? (w.at - offset) : 0u;
                w.until = std::min(w.until > offset ? w.until - offset : 0u, playDur);
                rebuilt.append(w.text);
                wkept.push_back(std::move(w));
            }
            if (wkept.empty()) continue;
            c.words = std::move(wkept);
            c.text = std::move(rebuilt);
        }
        c.at = (c.at > offset) ? (c.at - offset) : 0u;
        c.until = std::min(lineEnd > offset ? lineEnd - offset : 0u, playDur);
        kept.push_back(std::move(c));
    }
    lines = std::move(kept);
}

inline std::string formatMsTag(uint64_t ms, char openCh, char closeCh) {
    const uint64_t mins = ms / 60000u;
    const uint64_t secs = (ms % 60000u) / 1000u;
    const uint64_t rem = ms % 1000u;
    return std::format("{}{:02}:{:02}.{:03}{}", openCh, mins, secs, rem, closeCh);
}

inline std::string serializeToEnhancedLrc(const std::vector<LyricLine>& lines) {
    std::string out;
    out.reserve(lines.size() * 64u);
    for (const auto& ln : lines) {
        if (ln.text.empty()) continue;
        const std::string head = formatMsTag(ln.at, '[', ']');
        out.append(head);
        if (!ln.words.empty()) {
            for (const auto& w : ln.words) {
                out.append(formatMsTag(w.at, '<', '>'));
                out.append(w.text);
            }
            out.append(formatMsTag(ln.words.back().until, '<', '>'));
        } else {
            out.append(ln.text);
        }
        out.push_back('\n');
        if (!ln.translation.empty() && ln.translation != ln.text) {
            out.append(head);
            out.append(ln.translation);
            out.push_back('\n');
        }
    }
    return out;
}

inline std::string decodeKrcToEnhancedLrc(std::string_view rawBytes) {
    auto plain = decryptKrc(rawBytes);
    if (!plain || plain->empty()) return {};
    auto lines = parseWordLines(*plain, "Krc");
    return serializeToEnhancedLrc(lines);
}

} // namespace island::lyrics_codec
