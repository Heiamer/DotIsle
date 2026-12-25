#pragma once

#include "online_lyrics_parse.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
void three_des_key_setup(const unsigned char key[], unsigned char schedule[][16][6], int mode);
void three_des_crypt(const unsigned char in[], unsigned char out[], const unsigned char key[][16][6]);
}

namespace island::lyrics_codec {

using island::lyrics_parse::kMaxLyricBytes;
using island::lyrics_parse::stripBom;
using island::lyrics_parse::trimAscii;

inline std::optional<std::vector<uint8_t>> base64DecodeBounded(
    std::string_view input,
    size_t maxDecodedBytes = kMaxLyricBytes * 2) {
    static constexpr std::array<int8_t, 256> kTable = []() {
        std::array<int8_t, 256> t{};
        t.fill(-1);
        for (int c = 'A'; c <= 'Z'; ++c) t[static_cast<size_t>(c)] = static_cast<int8_t>(c - 'A');
        for (int c = 'a'; c <= 'z'; ++c) t[static_cast<size_t>(c)] = static_cast<int8_t>(26 + (c - 'a'));
        for (int c = '0'; c <= '9'; ++c) t[static_cast<size_t>(c)] = static_cast<int8_t>(52 + (c - '0'));
        t[static_cast<size_t>('+')] = 62;
        t[static_cast<size_t>('/')] = 63;
        return t;
    }();

    std::string cleaned;
    cleaned.reserve(std::min<size_t>(input.size(), maxDecodedBytes * 2));
    for (char ch : input) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
        cleaned.push_back(ch);
        if ((cleaned.size() / 4) * 3 > maxDecodedBytes + 3) {
            return std::nullopt;
        }
    }
    if (cleaned.empty() || (cleaned.size() % 4) != 0) {
        return std::nullopt;
    }

    const size_t groups = cleaned.size() / 4;
    std::vector<uint8_t> out;
    out.reserve(std::min<size_t>(groups * 3, maxDecodedBytes));

    for (size_t g = 0; g < groups; ++g) {
        const size_t i = g * 4;
        const unsigned char c0 = static_cast<unsigned char>(cleaned[i]);
        const unsigned char c1 = static_cast<unsigned char>(cleaned[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(cleaned[i + 2]);
        const unsigned char c3 = static_cast<unsigned char>(cleaned[i + 3]);

        const int8_t v0 = kTable[c0];
        const int8_t v1 = kTable[c1];
        if (v0 < 0 || v1 < 0) return std::nullopt;

        const bool pad2 = (c2 == '=');
        const bool pad3 = (c3 == '=');
        if (pad2 && !pad3) return std::nullopt;
        if ((pad2 || pad3) && g + 1 != groups) return std::nullopt;

        const int8_t v2 = pad2 ? 0 : kTable[c2];
        const int8_t v3 = pad3 ? 0 : kTable[c3];
        if (v2 < 0 || v3 < 0) return std::nullopt;

        const uint32_t triple =
            (static_cast<uint32_t>(v0) << 18) |
            (static_cast<uint32_t>(v1) << 12) |
            (static_cast<uint32_t>(v2) << 6) |
            static_cast<uint32_t>(v3);

        const size_t emitCount = pad2 ? 1u : (pad3 ? 2u : 3u);
        if (out.size() + emitCount > maxDecodedBytes) return std::nullopt;

        out.push_back(static_cast<uint8_t>((triple >> 16) & 0xFFu));
        if (!pad2) out.push_back(static_cast<uint8_t>((triple >> 8) & 0xFFu));
        if (!pad3) out.push_back(static_cast<uint8_t>(triple & 0xFFu));
    }
    return out;
}

// ---------- 纯 C++23 RFC1950 / RFC1951 Zlib Inflate（用于 KRC 与 QRC 解压） ----------

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint32_t buf = 0;
    int bits = 0;

    bool ensure(int n) {
        while (bits < n) {
            if (pos >= size) return false;
            buf |= static_cast<uint32_t>(data[pos++]) << bits;
            bits += 8;
        }
        return true;
    }
    uint32_t read(int n) {
        if (n == 0) return 0;
        if (n < 0 || n > 24) return 0xFFFFFFFFu;
        if (!ensure(n)) return 0xFFFFFFFFu;
        const uint32_t v = buf & ((1u << n) - 1u);
        buf >>= n;
        bits -= n;
        return v;
    }
    void alignByte() {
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
        if (!lengths || num <= 0 || num > 320) return false;
        count.fill(0);
        for (int i = 0; i < num; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
            ++count[lengths[i]];
        }
        if (count[0] == num) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        for (int len = 1; len < kMaxBits; ++len) {
            offs[len + 1] = offs[len] + count[len];
        }
        symbols.assign(static_cast<size_t>(num), 0);
        for (int sym = 0; sym < num; ++sym) {
            if (lengths[sym] != 0) {
                const int slot = offs[lengths[sym]]++;
                if (slot < 0 || static_cast<size_t>(slot) >= symbols.size()) return false;
                symbols[static_cast<size_t>(slot)] = sym;
            }
        }
        return true;
    }

    int decode(BitReader& br) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            const uint32_t b = br.read(1);
            if (b == 0xFFFFFFFFu) return -1;
            code |= static_cast<int>(b);
            const int c = count[len];
            if (code - c < first) {
                const int pos = index + (code - first);
                if (pos < 0 || static_cast<size_t>(pos) >= symbols.size()) return -1;
                return symbols[static_cast<size_t>(pos)];
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

inline std::optional<std::string> zlibInflate(
    const uint8_t* data,
    size_t size,
    size_t maxOutputBytes = kMaxLyricBytes) {
    if (!data || size < 6 || size > kMaxLyricBytes * 2) return std::nullopt;
    const uint8_t cmf = data[0];
    const uint8_t flg = data[1];
    if ((cmf & 0x0Fu) != 8u || (((static_cast<uint32_t>(cmf) << 8) | flg) % 31u) != 0u) {
        return std::nullopt;
    }
    const size_t start = (flg & 0x20u) ? 6u : 2u;
    if (start >= size) return std::nullopt;

    BitReader br{data + start, size - start, 0, 0, 0};
    std::string out;
    out.reserve(std::min<size_t>(size * 4, maxOutputBytes));

    static constexpr int kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr int kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr int kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr int kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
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
            if (len == 0xFFFFFFFFu || nlen == 0xFFFFFFFFu || ((len ^ 0xFFFFu) & 0xFFFFu) != nlen) {
                return std::nullopt;
            }
            if (len > maxOutputBytes || out.size() > maxOutputBytes - len) return std::nullopt;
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
                for (int i = 0; i <= 143; ++i) litLen[i] = 8;
                for (int i = 144; i <= 255; ++i) litLen[i] = 9;
                for (int i = 256; i <= 279; ++i) litLen[i] = 7;
                for (int i = 280; i <= 287; ++i) litLen[i] = 8;
                for (int i = 0; i < 32; ++i) distLen[i] = 5;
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
                        while (repeat-- > 0) lengths[static_cast<size_t>(idx++)] = val;
                    }
                }
                if (!litTable.build(lengths.data(), nlit) ||
                    !distTable.build(lengths.data() + nlit, ndist)) {
                    return std::nullopt;
                }
            }
            for (;;) {
                const int sym = litTable.decode(br);
                if (sym < 0) return std::nullopt;
                if (sym < 256) {
                    if (out.size() >= maxOutputBytes) return std::nullopt;
                    out.push_back(static_cast<char>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int li = sym - 257;
                    if (li < 0 || li >= 29) return std::nullopt;
                    const uint32_t le = br.read(kLenExtra[li]);
                    if (le == 0xFFFFFFFFu) return std::nullopt;
                    const int length = kLenBase[li] + static_cast<int>(le);
                    const int di = distTable.decode(br);
                    if (di < 0 || di >= 30) return std::nullopt;
                    const uint32_t de = br.read(kDistExtra[di]);
                    if (de == 0xFFFFFFFFu) return std::nullopt;
                    const size_t dist = static_cast<size_t>(kDistBase[di] + static_cast<int>(de));
                    if (dist == 0 || dist > out.size() ||
                        static_cast<size_t>(length) > maxOutputBytes ||
                        out.size() > maxOutputBytes - static_cast<size_t>(length)) {
                        return std::nullopt;
                    }
                    for (int k = 0; k < length; ++k) {
                        out.push_back(out[out.size() - dist]);
                    }
                }
            }
        }
    }
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return stripBom(out);
}

inline std::optional<std::string> decryptKrc(std::string_view input) {
    if (input.empty() || input.size() > kMaxLyricBytes * 2) return std::nullopt;
    std::string trimmed = trimAscii(input);
    if (!trimmed.empty() && trimmed.front() == '[') return stripBom(trimmed);
    std::vector<uint8_t> decoded;
    if (input.starts_with("krc1")) {
        decoded.assign(input.begin(), input.end());
    } else {
        auto b = base64DecodeBounded(trimmed);
        if (!b) return std::nullopt;
        decoded = std::move(*b);
    }
    if (decoded.size() < 5 || std::memcmp(decoded.data(), "krc1", 4) != 0) return std::nullopt;
    static constexpr uint8_t kKey[16] = {
        64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105
    };
    std::vector<uint8_t> comp(decoded.size() - 4);
    for (size_t i = 0; i < comp.size(); ++i) {
        comp[i] = decoded[4 + i] ^ kKey[i % 16];
    }
    return zlibInflate(comp.data(), comp.size());
}

inline std::optional<std::string> decryptQrc(std::string_view hex) {
    if (hex.empty() || hex.size() > kMaxLyricBytes * 2 || (hex.size() % 16) != 0) return std::nullopt;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::vector<uint8_t> cipher(hex.size() / 2);
    for (size_t i = 0; i < cipher.size(); ++i) {
        const int hi = hexVal(hex[2 * i]);
        const int lo = hexVal(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        cipher[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    static constexpr unsigned char kQrcKey[24] = {
        '!', '@', '#', ')', '(', '*', '$', '%', '1', '2', '3', 'Z',
        'X', 'C', '!', '@', '!', '@', '#', ')', '(', 'N', 'H', 'L'
    };
    unsigned char schedule[3][16][6]{};
    three_des_key_setup(kQrcKey, schedule, 1 /* DES_DECRYPT */);
    std::vector<uint8_t> plain(cipher.size());
    for (size_t i = 0; i < cipher.size(); i += 8) {
        three_des_crypt(cipher.data() + i, plain.data() + i, schedule);
    }
    return zlibInflate(plain.data(), plain.size());
}

} // namespace island::lyrics_codec
