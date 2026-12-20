#include "online_lyrics.h"
#include "handles.h"
#include "utf8_util.h"
#include "lyric_worker_mux.h"
#include "online_lyrics_hedger.h"
#include <windows.h>
#include <wincrypt.h>
#include <roapi.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

extern "C" {
void three_des_key_setup(const unsigned char key[], unsigned char schedule[][16][6], int mode);
void three_des_crypt(const unsigned char in[], unsigned char out[], const unsigned char key[][16][6]);
}
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <format>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace island {
namespace {

using namespace winrt::Windows::Data::Json;
constexpr size_t kMaxLyricBytes = 8 * 1024 * 1024;

std::string trimAscii(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return std::string(s);
}

std::string stripBom(std::string_view s) {
    if (s.size() >= 3 && static_cast<uint8_t>(s[0]) == 0xEF && static_cast<uint8_t>(s[1]) == 0xBB &&
        static_cast<uint8_t>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return std::string(s);
}

void replaceAll(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

std::optional<std::vector<uint8_t>> base64Decode(std::string_view input) {
    std::string cleaned;
    cleaned.reserve(input.size());
    for (char c : input) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') cleaned.push_back(c);
    }
    if (cleaned.empty()) return std::nullopt;
    DWORD len = 0;
    if (!CryptStringToBinaryA(cleaned.data(), static_cast<DWORD>(cleaned.size()), CRYPT_STRING_BASE64, nullptr, &len,
                              nullptr, nullptr)) {
        return std::nullopt;
    }
    if (len > kMaxLyricBytes * 2) return std::nullopt;
    std::vector<uint8_t> out(len);
    if (!CryptStringToBinaryA(cleaned.data(), static_cast<DWORD>(cleaned.size()), CRYPT_STRING_BASE64, out.data(), &len,
                              nullptr, nullptr)) {
        return std::nullopt;
    }
    out.resize(len);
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
        if (!ensure(n)) return 0xFFFFFFFFu;
        uint32_t v = buf & ((1u << n) - 1u);
        buf >>= n;
        bits -= n;
        return v;
    }
    void alignByte() {
        int drop = bits & 7;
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
        for (int len = 1; len < kMaxBits; ++len)
            offs[len + 1] = offs[len] + count[len];
        symbols.assign(num, 0);
        for (int sym = 0; sym < num; ++sym) {
            if (lengths[sym] != 0) symbols[offs[lengths[sym]]++] = sym;
        }
        return true;
    }

    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t b = br.read(1);
            if (b == 0xFFFFFFFFu) return -1;
            code |= static_cast<int>(b);
            int c = count[len];
            if (code - c < first) return symbols[index + (code - first)];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

std::optional<std::string> zlibInflate(const uint8_t* data, size_t size) {
    if (size < 6) return std::nullopt;
    uint8_t cmf = data[0], flg = data[1];
    if ((cmf & 0x0F) != 8 || (((static_cast<uint32_t>(cmf) << 8) | flg) % 31) != 0) return std::nullopt;
    size_t start = (flg & 0x20) ? 6 : 2;
    if (start >= size) return std::nullopt;

    BitReader br{data + start, size - start, 0, 0, 0};
    std::string out;
    out.reserve(std::min<size_t>(size * 4, kMaxLyricBytes));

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
        uint32_t bf = br.read(1);
        uint32_t btype = br.read(2);
        if (bf == 0xFFFFFFFFu || btype == 0xFFFFFFFFu || btype == 3) return std::nullopt;
        bfinal = (bf != 0);

        if (btype == 0) {
            br.alignByte();
            uint32_t len = br.read(16);
            uint32_t nlen = br.read(16);
            if (len == 0xFFFFFFFFu || nlen == 0xFFFFFFFFu || ((len ^ 0xFFFFu) & 0xFFFFu) != nlen) return std::nullopt;
            if (out.size() + len > kMaxLyricBytes) return std::nullopt;
            for (uint32_t i = 0; i < len; ++i) {
                uint32_t ch = br.read(8);
                if (ch == 0xFFFFFFFFu) return std::nullopt;
                out.push_back(static_cast<char>(ch));
            }
        } else {
            HuffTable litTable, distTable;
            if (btype == 1) {
                int litLen[288], distLen[32];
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
                uint32_t hlit = br.read(5);
                uint32_t hdist = br.read(5);
                uint32_t hclen = br.read(4);
                if (hlit == 0xFFFFFFFFu || hdist == 0xFFFFFFFFu || hclen == 0xFFFFFFFFu) return std::nullopt;
                int nlit = static_cast<int>(hlit) + 257;
                int ndist = static_cast<int>(hdist) + 1;
                int ncode = static_cast<int>(hclen) + 4;
                if (nlit > 286 || ndist > 30) return std::nullopt;
                int clen[19]{};
                for (int i = 0; i < ncode; ++i) {
                    uint32_t v = br.read(3);
                    if (v == 0xFFFFFFFFu) return std::nullopt;
                    clen[kOrder[i]] = static_cast<int>(v);
                }
                HuffTable codeTable;
                if (!codeTable.build(clen, 19)) return std::nullopt;
                std::vector<int> lengths(nlit + ndist, 0);
                int idx = 0;
                while (idx < nlit + ndist) {
                    int sym = codeTable.decode(br);
                    if (sym < 0) return std::nullopt;
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else {
                        int repeat = 0, val = 0;
                        if (sym == 16) {
                            if (idx == 0) return std::nullopt;
                            val = lengths[idx - 1];
                            uint32_t r = br.read(2);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 3 + static_cast<int>(r);
                        } else if (sym == 17) {
                            uint32_t r = br.read(3);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 3 + static_cast<int>(r);
                        } else if (sym == 18) {
                            uint32_t r = br.read(7);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 11 + static_cast<int>(r);
                        } else
                            return std::nullopt;
                        if (idx + repeat > nlit + ndist) return std::nullopt;
                        while (repeat-- > 0)
                            lengths[idx++] = val;
                    }
                }
                if (!litTable.build(lengths.data(), nlit) || !distTable.build(lengths.data() + nlit, ndist))
                    return std::nullopt;
            }
            for (;;) {
                int sym = litTable.decode(br);
                if (sym < 0) return std::nullopt;
                if (sym < 256) {
                    if (out.size() + 1 > kMaxLyricBytes) return std::nullopt;
                    out.push_back(static_cast<char>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li >= 29) return std::nullopt;
                    uint32_t le = br.read(kLenExtra[li]);
                    if (le == 0xFFFFFFFFu) return std::nullopt;
                    int length = kLenBase[li] + static_cast<int>(le);
                    int di = distTable.decode(br);
                    if (di < 0 || di >= 30) return std::nullopt;
                    uint32_t de = br.read(kDistExtra[di]);
                    if (de == 0xFFFFFFFFu) return std::nullopt;
                    size_t dist = static_cast<size_t>(kDistBase[di] + static_cast<int>(de));
                    if (dist == 0 || dist > out.size() || out.size() + length > kMaxLyricBytes) return std::nullopt;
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

std::optional<std::string> decryptKrc(std::string_view input) {
    if (input.empty() || input.size() > kMaxLyricBytes * 2) return std::nullopt;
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
    if (decoded.size() < 5 || std::memcmp(decoded.data(), "krc1", 4) != 0) return std::nullopt;
    static constexpr uint8_t kKey[16] = {64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105};
    std::vector<uint8_t> comp(decoded.size() - 4);
    for (size_t i = 0; i < comp.size(); ++i)
        comp[i] = decoded[4 + i] ^ kKey[i % 16];
    return zlibInflate(comp.data(), comp.size());
}

std::optional<std::string> decryptQrc(std::string_view hex) {
    if (hex.empty() || hex.size() > kMaxLyricBytes * 2 || (hex.size() % 16) != 0) return std::nullopt;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::vector<uint8_t> cipher(hex.size() / 2);
    for (size_t i = 0; i < cipher.size(); ++i) {
        int hi = hexVal(hex[2 * i]), lo = hexVal(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        cipher[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    static constexpr unsigned char kQrcKey[24] = {'!', '@', '#', ')', '(', '*', '$', '%', '1', '2', '3', 'Z',
                                                  'X', 'C', '!', '@', '!', '@', '#', ')', '(', 'N', 'H', 'L'};
    unsigned char schedule[3][16][6]{};
    three_des_key_setup(kQrcKey, schedule, 1 /* DES_DECRYPT */);
    std::vector<uint8_t> plain(cipher.size());
    for (size_t i = 0; i < cipher.size(); i += 8) {
        three_des_crypt(cipher.data() + i, plain.data() + i, schedule);
    }
    return zlibInflate(plain.data(), plain.size());
}

// ---------- 原版 taskbar_formats.rs 1:1 解析器 ----------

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

std::optional<uint64_t> parseStampMs(std::string_view s) {
    auto colon = s.find(':');
    if (colon == std::string_view::npos || colon == 0) return std::nullopt;
    uint64_t mins = 0;
    for (size_t i = 0; i < colon; ++i) {
        if (s[i] < '0' || s[i] > '9') return std::nullopt;
        mins = mins * 10 + static_cast<uint64_t>(s[i] - '0');
    }
    std::string_view secPart = s.substr(colon + 1);
    while (!secPart.empty() && (secPart.front() == ' ' || secPart.front() == '\t'))
        secPart.remove_prefix(1);
    if (secPart.empty()) return std::nullopt;
    char* endPtr = nullptr;
    std::string tmp(secPart);
    double secs = std::strtod(tmp.c_str(), &endPtr);
    if (endPtr == tmp.c_str() || !std::isfinite(secs)) return std::nullopt;
    double ms = (static_cast<double>(mins) * 60.0 + secs) * 1000.0 + 0.5;
    if (!std::isfinite(ms) || ms < 0.0 || ms > 864000000.0) return std::nullopt;
    return static_cast<uint64_t>(ms);
}

void finishLines(std::vector<LyricLine>& lines) {
    std::stable_sort(lines.begin(), lines.end(), [](const LyricLine& a, const LyricLine& b) { return a.at < b.at; });
    for (size_t i = 0; i < lines.size(); ++i) {
        uint64_t end = (i + 1 < lines.size()) ? lines[i + 1].at : (lines[i].at + 6000);
        uint64_t resolvedEnd = lines[i].until;
        if (!lines[i].words.empty()) {
            resolvedEnd = std::max(resolvedEnd, lines[i].words.back().until);
        } else if (resolvedEnd == 0) {
            resolvedEnd = end;
        }
        lines[i].until = std::max(resolvedEnd, lines[i].at + 1);
    }
}

std::vector<LyricLine> parseLrcLines(std::string_view input) {
    std::vector<LyricLine> out;
    std::string clean = stripBom(input);
    std::string_view restAll = clean;
    while (!restAll.empty()) {
        auto nl = restAll.find('\n');
        std::string_view raw = (nl == std::string_view::npos) ? restAll : restAll.substr(0, nl);
        restAll.remove_prefix((nl == std::string_view::npos) ? restAll.size() : nl + 1);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        std::vector<uint64_t> times;
        std::string_view r = raw;
        while (!r.empty() && r.front() == '[') {
            auto end = r.find(']');
            if (end == std::string_view::npos) break;
            auto ms = parseStampMs(r.substr(1, end - 1));
            if (!ms) {
                times.clear();
                break;
            }
            times.push_back(*ms);
            r.remove_prefix(end + 1);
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

std::string unwrapQrcXml(std::string s) {
    s = stripBom(s);
    if (s.contains("<Lyric_1")) {
        auto pos = s.find("LyricContent=\"");
        if (pos == std::string::npos) return {};
        pos += 14;
        auto end = s.find('"', pos);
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

std::vector<LyricLine> parseWordLines(std::string_view input, std::string_view fmt) {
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
        auto nl = all.find('\n');
        std::string_view raw = (nl == std::string_view::npos) ? all : all.substr(0, nl);
        all.remove_prefix((nl == std::string_view::npos) ? all.size() : nl + 1);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        if (isYrc) {
            while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
                raw.remove_prefix(1);
        }
        // 匹配行头 [at,length]
        uint64_t at = 0, length = 0;
        bool hasHead = false;
        std::string_view body;
        if (!raw.empty() && raw.front() == '[') {
            auto close = raw.find(']');
            if (close != std::string_view::npos) {
                std::string_view inside = raw.substr(1, close - 1);
                auto comma = inside.find(',');
                if (comma != std::string_view::npos) {
                    auto r1 = std::from_chars(inside.data(), inside.data() + comma, at);
                    auto r2 = std::from_chars(inside.data() + comma + 1, inside.data() + inside.size(), length);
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
                auto close = raw.find(']');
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

        // 解析逐字标签
        struct Tag {
            size_t start, end;
            int64_t t1, t2;
        };
        std::vector<Tag> tags;
        const char openCh = isKrc ? '<' : '(';
        const char closeCh = isKrc ? '>' : ')';
        for (size_t i = 0; i < body.size(); ++i) {
            if (body[i] != openCh) continue;
            auto end = body.find(closeCh, i + 1);
            if (end == std::string_view::npos) break;
            std::string_view inside = body.substr(i + 1, end - i - 1);
            auto c1 = inside.find(',');
            if (c1 == std::string_view::npos) continue;
            std::string_view s1 = inside.substr(0, c1);
            std::string_view rest2 = inside.substr(c1 + 1);
            auto c2 = rest2.find(',');
            if ((isYrc || isKrc) && c2 == std::string_view::npos) continue;
            if (isQrc && c2 != std::string_view::npos) continue;
            std::string_view s2 = (c2 == std::string_view::npos) ? rest2 : rest2.substr(0, c2);
            int64_t v1 = 0, v2 = 0;
            auto p1 = std::from_chars(s1.data(), s1.data() + s1.size(), v1);
            auto p2 = std::from_chars(s2.data(), s2.data() + s2.size(), v2);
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
            std::string_view token =
                isQrc ? body.substr(pos, tg.start - pos)
                      : body.substr(tg.end, (i + 1 < tags.size() ? tags[i + 1].start : body.size()) - tg.end);
            pos = isQrc ? tg.end : (i + 1 < tags.size() ? tags[i + 1].start : body.size());
            if (token.empty()) continue;
            uint64_t wStart = 0;
            if (isKrc) {
                int64_t sum = static_cast<int64_t>(at) + tg.t1;
                wStart = (sum > 0) ? static_cast<uint64_t>(sum) : 0;
            } else {
                wStart = (tg.t1 > 0) ? static_cast<uint64_t>(tg.t1) : 0;
            }
            uint64_t wDur = static_cast<uint64_t>(std::max<int64_t>(tg.t2, 1));
            ln.text.append(token);
            ln.words.push_back(WordSpan{wStart, wStart + wDur, std::string(token)});
        }

        if (ln.words.empty() && isKrc) {
            std::string cleaned;
            for (size_t i = 0; i < body.size();) {
                if (body[i] == '<') {
                    auto end = body.find('>', i + 1);
                    if (end == std::string_view::npos) break;
                    i = end + 1;
                } else {
                    cleaned.push_back(body[i++]);
                }
            }
            ln.text = trimAscii(cleaned);
            std::wstring wtext = utf8ToWide(ln.text);
            if (!wtext.empty()) {
                uint64_t total = std::max<uint64_t>(length, wtext.size() * 120);
                for (size_t i = 0; i < wtext.size(); ++i) {
                    uint64_t st = at + i * total / wtext.size();
                    uint64_t en = std::max(at + (i + 1) * total / wtext.size(), st + 1);
                    ln.words.push_back(WordSpan{st, en, wideToUtf8(std::wstring_view(&wtext[i], 1))});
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

    // KRC 内嵌 [language:base64] 翻译与音译
    if (isKrc && !out.empty()) {
        std::string_view all2 = s;
        while (!all2.empty()) {
            auto nl = all2.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? all2 : all2.substr(0, nl);
            all2.remove_prefix((nl == std::string_view::npos) ? all2.size() : nl + 1);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.starts_with("[language:") && line.ends_with("]")) {
                auto encoded = line.substr(10, line.size() - 11);
                if (auto bytes = base64Decode(encoded)) {
                    JsonObject doc{nullptr};
                    if (JsonObject::TryParse(
                            utf8ToWide(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size())),
                            doc) &&
                        doc) {
                        auto groupsVal = doc.TryLookup(L"content");
                        if (groupsVal && groupsVal.ValueType() == JsonValueType::Array) {
                            for (const auto& gVal : groupsVal.GetArray()) {
                                if (gVal.ValueType() != JsonValueType::Object) continue;
                                auto g = gVal.GetObject();
                                int kind = static_cast<int>(g.GetNamedNumber(L"type", -1));
                                if (kind != 0 && kind != 1) continue;
                                auto rowsVal = g.TryLookup(L"lyricContent");
                                if (!rowsVal || rowsVal.ValueType() != JsonValueType::Array) continue;
                                auto rows = rowsVal.GetArray();
                                for (uint32_t i = 0; i < out.size() && i < rows.Size(); ++i) {
                                    auto rowVal = rows.GetAt(i);
                                    if (rowVal.ValueType() != JsonValueType::Array) continue;
                                    std::string joined;
                                    for (const auto& partVal : rowVal.GetArray()) {
                                        if (partVal.ValueType() != JsonValueType::String) continue;
                                        std::string part = wideToUtf8(partVal.GetString());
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

void attachSecondary(std::vector<LyricLine>& main, const std::vector<LyricLine>& extra, bool romanization) {
    if (main.empty() || extra.empty()) return;
    auto diff = [](uint64_t a, uint64_t b) { return a > b ? a - b : b - a; };
    size_t cursor = 0;
    for (const auto& e : extra) {
        while (cursor + 1 < main.size() && diff(main[cursor + 1].at, e.at) <= diff(main[cursor].at, e.at)) {
            ++cursor;
        }
        if (diff(main[cursor].at, e.at) > 1500) continue;
        std::string& target = romanization ? main[cursor].romanization : main[cursor].translation;
        if (target.empty()) target = e.text;
    }
}

void alignPreview(std::vector<LyricLine>& lines, uint64_t offset, uint64_t fullDur, uint64_t playDur) {
    if (offset == 0) return;
    const uint64_t end = offset + playDur;
    std::vector<uint64_t> starts;
    starts.reserve(lines.size());
    for (const auto& c : lines)
        starts.push_back(c.at);
    std::vector<LyricLine> kept;
    for (size_t i = 0; i < lines.size(); ++i) {
        auto& c = lines[i];
        uint64_t lineEnd = !c.words.empty() ? c.words.back().until : (i + 1 < starts.size() ? starts[i + 1] : fullDur);
        if (lineEnd <= offset || c.at >= end) continue;
        if (!c.words.empty()) {
            std::vector<WordSpan> wkept;
            std::string rebuilt;
            for (auto& w : c.words) {
                if (w.until <= offset || w.at >= end) continue;
                w.at = (w.at > offset) ? (w.at - offset) : 0;
                w.until = std::min(w.until > offset ? w.until - offset : 0, playDur);
                rebuilt.append(w.text);
                wkept.push_back(std::move(w));
            }
            if (wkept.empty()) continue;
            c.words = std::move(wkept);
            c.text = std::move(rebuilt);
        }
        c.at = (c.at > offset) ? (c.at - offset) : 0;
        c.until = std::min(lineEnd > offset ? lineEnd - offset : 0, playDur);
        kept.push_back(std::move(c));
    }
    lines = std::move(kept);
}

std::string formatMsTag(uint64_t ms, char openCh, char closeCh) {
    uint64_t mins = ms / 60000;
    uint64_t secs = (ms % 60000) / 1000;
    uint64_t rem = ms % 1000;
    return std::format("{}{:02}:{:02}.{:03}{}", openCh, mins, secs, rem, closeCh);
}

std::string serializeToEnhancedLrc(const std::vector<LyricLine>& lines) {
    std::string out;
    out.reserve(lines.size() * 64);
    for (const auto& ln : lines) {
        if (ln.text.empty()) continue;
        std::string head = formatMsTag(ln.at, '[', ']');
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

// ---------- Go Lyrics Worker IPC 客户端（多路复用 + 阻塞读线程，协议 v1） ----------

class Win32WorkerTransport final : public WorkerTransport {
public:
    ~Win32WorkerTransport() override {
        closeForShutdown();
        terminate();
    }

    bool ensureStarted() override {
        {
            std::lock_guard lk(handleMtx);
            if (process && !closing.load(std::memory_order_acquire)) {
                DWORD code = 0;
                if (GetExitCodeProcess(process, &code) && code == STILL_ACTIVE) return true;
            }
        }
        terminate();
        auto exe = findCenterExe();
        if (exe.empty()) return false;

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        UniqueHandle inR, inW, outR, outW;
        if (!CreatePipe(inR.put(), inW.put(), &sa, 0)) return false;
        if (!CreatePipe(outR.put(), outW.put(), &sa, 0)) return false;
        SetHandleInformation(inW.get(), HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(outR.get(), HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inR.get();
        si.hStdOutput = outW.get();
        si.hStdError = nullptr;

        std::wstring cmd = L"\"" + exe.wstring() + L"\" --lyrics-worker";
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                 exe.parent_path().c_str(), &si, &pi);
        inR.reset();
        outW.reset();
        if (!ok) return false;
        UniqueHandle thread(pi.hThread);
        thread.reset();
        {
            std::lock_guard lk(handleMtx);
            closing.store(false, std::memory_order_release);
            process = pi.hProcess;
            stdinWrite = inW.release();
            stdoutRead = outR.release();
        }
        return true;
    }

    bool writeAll(std::string_view data) override {
        HANDLE h = nullptr;
        {
            std::lock_guard lk(handleMtx);
            if (closing.load(std::memory_order_acquire) || !stdinWrite) return false;
            h = stdinWrite;
            writeActive = true;
        }
        struct WriteGuard {
            Win32WorkerTransport* self;
            ~WriteGuard() {
                std::lock_guard lk(self->handleMtx);
                self->writeActive = false;
                self->ioCv.notify_all();
            }
        } guard{this};

        const char* ptr = data.data();
        std::size_t remaining = data.size();
        while (remaining > 0) {
            if (closing.load(std::memory_order_acquire)) return false;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 65536));
            DWORD written = 0;
            if (!WriteFile(h, ptr, chunk, &written, nullptr) || written == 0) {
                return false;
            }
            ptr += written;
            remaining -= written;
        }
        return true;
    }

    std::ptrdiff_t readSome(char* buf, std::size_t maxBytes) override {
        if (maxBytes == 0) return 0;
        HANDLE h = nullptr;
        {
            std::lock_guard lk(handleMtx);
            if (closing.load(std::memory_order_acquire) || !stdoutRead) return 0;
            h = stdoutRead;
            readActive = true;
        }
        struct ReadGuard {
            Win32WorkerTransport* self;
            ~ReadGuard() {
                std::lock_guard lk(self->handleMtx);
                self->readActive = false;
                self->ioCv.notify_all();
            }
        } guard{this};

        const DWORD toRead = static_cast<DWORD>(std::min<std::size_t>(maxBytes, 65536));
        DWORD got = 0;
        if (!ReadFile(h, buf, toRead, &got, nullptr) || got == 0) {
            return 0;
        }
        return static_cast<std::ptrdiff_t>(got);
    }

    void closeForShutdown() override {
        HANDLE hIn = nullptr;
        HANDLE hOut = nullptr;
        HANDLE hProc = nullptr;
        {
            std::lock_guard lk(handleMtx);
            closing.store(true, std::memory_order_release);
            hIn = stdinWrite;
            hOut = stdoutRead;
            hProc = process;
        }
        if (hIn) {
            CancelIoEx(hIn, nullptr);
        }
        if (hOut) {
            CancelIoEx(hOut, nullptr);
        }
        if (hProc) {
            // Terminating the worker closes its stdout write pipe handle; combined with
            // CancelIoEx(stdoutRead, nullptr) this unblocks ReadFile even if TerminateProcess
            // is delayed or a grandchild inherited the pipe.
            TerminateProcess(hProc, 0);
            WaitForSingleObject(hProc, 300);
        }
        // Re-issue CancelIoEx with bounded wait if reader/writer thread entered I/O right before the first cancel.
        std::unique_lock lk(handleMtx);
        for (int attempt = 0; attempt < 20 && (readActive || writeActive); ++attempt) {
            const HANDLE retryIn = writeActive ? stdinWrite : nullptr;
            const HANDLE retryOut = readActive ? stdoutRead : nullptr;
            lk.unlock();
            if (retryIn) CancelIoEx(retryIn, nullptr);
            if (retryOut) CancelIoEx(retryOut, nullptr);
            lk.lock();
            if (ioCv.wait_for(lk, std::chrono::milliseconds(50), [&]() { return !readActive && !writeActive; })) {
                break;
            }
        }
        if (!writeActive && stdinWrite) {
            HANDLE toClose = std::exchange(stdinWrite, nullptr);
            lk.unlock();
            CloseHandle(toClose);
        }
    }

    void terminate() override {
        closeForShutdown();
        HANDLE hIn = nullptr;
        HANDLE hOut = nullptr;
        HANDLE hProc = nullptr;
        {
            std::unique_lock lk(handleMtx);
            ioCv.wait_for(lk, std::chrono::milliseconds(500), [&]() { return !readActive && !writeActive; });
            if (!writeActive) hIn = std::exchange(stdinWrite, nullptr);
            if (!readActive) hOut = std::exchange(stdoutRead, nullptr);
            hProc = std::exchange(process, nullptr);
        }
        if (hIn) CloseHandle(hIn);
        if (hOut) CloseHandle(hOut);
        if (hProc) {
            TerminateProcess(hProc, 0);
            WaitForSingleObject(hProc, 300);
            CloseHandle(hProc);
        }
    }

private:
    std::mutex handleMtx;
    std::condition_variable ioCv;
    std::atomic<bool> closing{false};
    bool readActive = false;
    bool writeActive = false;
    HANDLE process = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;

    static std::filesystem::path findCenterExe() {
        wchar_t modPath[32768]{};
        DWORD len = GetModuleFileNameW(nullptr, modPath, ARRAYSIZE(modPath));
        if (len == 0 || len >= ARRAYSIZE(modPath)) return {};
        std::filesystem::path dir = std::filesystem::path(modPath, modPath + len).parent_path();
        std::error_code ec;
        auto direct = dir / L"LyricIsland.Center.exe";
        if (std::filesystem::is_regular_file(direct, ec)) return direct;
        return {};
    }
};

class LyricWorkerClient {
public:
    static LyricWorkerClient& instance() {
        static LyricWorkerClient inst;
        return inst;
    }

    JsonObject call(const JsonObject& req, std::stop_token stop, int timeoutMs = 12000) {
        if (stop.stop_requested()) return JsonObject{nullptr};
        const uint64_t id = mux_.allocateId();
        req.Insert(L"ID", JsonValue::CreateNumberValue(static_cast<double>(id)));
        req.Insert(L"Version", JsonValue::CreateNumberValue(1));
        req.Insert(L"TimeoutMS", JsonValue::CreateNumberValue(timeoutMs));

        std::string line = wideToUtf8(req.Stringify());
        line.push_back('\n');

        auto respLine = mux_.call(id, line, stop, timeoutMs);
        if (!respLine) return JsonObject{nullptr};

        JsonObject env{nullptr};
        if (!JsonObject::TryParse(utf8ToWide(*respLine), env) || !env) {
            return JsonObject{nullptr};
        }
        auto errVal = env.TryLookup(L"Error");
        if (errVal && errVal.ValueType() == JsonValueType::String && !errVal.GetString().empty()) {
            return JsonObject{nullptr};
        }
        return env;
    }

private:
    LyricWorkerClient() : mux_(std::make_unique<Win32WorkerTransport>()) {}
    WorkerMux mux_;
};

// ---------- 原版 taskbar.rs Engine 1:1 顺序多源引擎 ----------

std::wstring detectOfficialPlayer(std::wstring_view source) {
    std::wstring low(source);
    for (auto& ch : low)
        ch = static_cast<wchar_t>(std::towlower(ch));
    if (low.contains(L"cloudmusic") || low.contains(L"netease")) return L"Netease";
    if (low.contains(L"qqmusic")) return L"QQMusic";
    if (low.contains(L"soda") || low.contains(L"qishui")) return L"SodaMusic";
    return {};
}

std::string jsonStr(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return {};
    auto v = obj.TryLookup(key);
    return (v && v.ValueType() == JsonValueType::String) ? wideToUtf8(v.GetString()) : std::string{};
}

std::string jsonExtra(const JsonObject& hit, std::wstring_view key) {
    if (!hit) return {};
    auto ex = hit.TryLookup(L"Extra");
    if (!ex || ex.ValueType() != JsonValueType::Object) return {};
    return jsonStr(ex.GetObject(), key);
}

std::vector<JsonObject> hitsFrom(const JsonObject& resp) {
    std::vector<JsonObject> out;
    if (!resp) return out;
    auto h = resp.TryLookup(L"Hits");
    if (!h || h.ValueType() != JsonValueType::Array) return out;
    for (const auto& item : h.GetArray()) {
        if (item.ValueType() == JsonValueType::Object) out.push_back(item.GetObject());
    }
    return out;
}

std::vector<LyricLine> decodePayload(const JsonObject& payload, std::wstring_view source, const JsonObject& hit,
                                     uint64_t trackDurMs) {
    auto jsonUint = [](const JsonObject& obj, std::wstring_view key) -> uint64_t {
        if (!obj) return 0;
        auto v = obj.TryLookup(key);
        if (!v || v.ValueType() != JsonValueType::Number) return 0;
        const double n = v.GetNumber();
        if (!std::isfinite(n) || n <= 0.0) return 0;
        return static_cast<uint64_t>(n);
    };

    std::vector<LyricLine> lines;
    auto docVal = payload.TryLookup(L"Document");
    if (docVal && docVal.ValueType() == JsonValueType::Object) {
        auto arrVal = docVal.GetObject().TryLookup(L"lines");
        if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
            for (const auto& itemVal : arrVal.GetArray()) {
                if (itemVal.ValueType() != JsonValueType::Object) continue;
                auto item = itemVal.GetObject();
                LyricLine ln;
                ln.at = jsonUint(item, L"at");
                ln.until = jsonUint(item, L"until");
                ln.text = jsonStr(item, L"text");
                ln.translation = jsonStr(item, L"translation");
                ln.romanization = jsonStr(item, L"romanization");
                auto wordsVal = item.TryLookup(L"words");
                if (wordsVal && wordsVal.ValueType() == JsonValueType::Array) {
                    for (const auto& wordVal : wordsVal.GetArray()) {
                        if (wordVal.ValueType() != JsonValueType::Object) continue;
                        auto wObj = wordVal.GetObject();
                        std::string wText = jsonStr(wObj, L"text");
                        if (wText.empty()) continue;
                        uint64_t wAt = jsonUint(wObj, L"at");
                        uint64_t wUntil = jsonUint(wObj, L"until");
                        if (wUntil < wAt) wUntil = wAt;
                        ln.words.push_back(WordSpan{wAt, wUntil, std::move(wText)});
                    }
                }
                if (ln.text.empty() && !ln.words.empty()) {
                    for (const auto& w : ln.words)
                        ln.text.append(w.text);
                }
                if (!ln.text.empty()) lines.push_back(std::move(ln));
            }
            if (!lines.empty()) finishLines(lines);
        }
    }
    const std::string fmt = jsonStr(payload, L"Format");
    const std::string orig = jsonStr(payload, L"Original");
    const std::string fallback = jsonStr(payload, L"Fallback");
    const std::string trans = jsonStr(payload, L"Translation");
    const std::string roma = jsonStr(payload, L"Romanization");

    if (lines.empty()) {
        if (fmt == "Qrc") {
            if (auto txt = decryptQrc(orig)) lines = parseWordLines(*txt, "Qrc");
        } else if (fmt == "Krc") {
            std::string txt;
            std::string trimmed = stripBom(orig);
            bool alreadyPlain = false;
            if (!trimmed.empty() && trimmed.front() == '[') {
                auto end = trimmed.find(']');
                if (end != std::string::npos && trimmed.substr(0, end).contains(',')) alreadyPlain = true;
            }
            if (alreadyPlain)
                txt = std::move(trimmed);
            else if (auto dec = decryptKrc(orig))
                txt = std::move(*dec);
            if (!txt.empty()) lines = parseWordLines(txt, "Krc");
        } else if (fmt == "Yrc") {
            lines = parseWordLines(orig, "Yrc");
            if (lines.empty() && !fallback.empty()) lines = parseLrcLines(fallback);
        } else {
            lines = parseLrcLines(orig);
        }
    }
    if (lines.empty()) return {};

    for (auto [secText, isRoma] :
         {std::pair<const std::string&, bool>(trans, false), std::pair<const std::string&, bool>(roma, true)}) {
        if (secText.empty()) continue;
        auto extra = parseWordLines(secText, "Yrc");
        if (extra.empty()) extra = parseLrcLines(secText);
        attachSecondary(lines, extra, isRoma);
    }

    if (source == L"SodaMusic") {
        uint64_t off = 0, full = 0;
        std::string offStr = jsonExtra(hit, L"previewOffsetMs");
        std::string fullStr = jsonExtra(hit, L"fullDurationMs");
        if (!offStr.empty()) std::from_chars(offStr.data(), offStr.data() + offStr.size(), off);
        if (!fullStr.empty()) std::from_chars(fullStr.data(), fullStr.data() + fullStr.size(), full);
        if (off > 0) alignPreview(lines, off, full, trackDurMs);
    }
    return lines;
}

struct TaskbarEngine {
    struct RoThreadGuard {
        HRESULT hr = E_FAIL;
        RoThreadGuard() : hr(RoInitialize(RO_INIT_MULTITHREADED)) {}
        ~RoThreadGuard() {
            if (SUCCEEDED(hr)) RoUninitialize();
        }
    };

    struct FetchResult {
        std::vector<LyricLine> lines;
        double durationSec = 0.0;
    };

    enum class SecondaryKind { None, KugouQqBackfill, QrcQqBackfill };

    struct OnlineOutcome {
        std::vector<LyricLine> lines;
        double durationSec = 0.0;
        SecondaryKind secondaryKind = SecondaryKind::None;
        std::wstring qqHitJson;
    };

    std::wstring title, artist, album, sourceApp, songId;
    uint64_t durationMs = 0;
    std::stop_token stop;
    std::vector<std::wstring> variantJsons;
    std::mutex qqCacheMutex;
    std::wstring cachedQqHitJson;

    JsonObject invoke(const JsonObject& req, std::stop_token token) const {
        req.Insert(L"Title", JsonValue::CreateStringValue(title));
        req.Insert(L"Artist", JsonValue::CreateStringValue(artist));
        req.Insert(L"Album", JsonValue::CreateStringValue(album));
        req.Insert(L"DurationMS", JsonValue::CreateNumberValue(static_cast<double>(durationMs)));
        return LyricWorkerClient::instance().call(req, token);
    }

    std::vector<JsonObject> plan(std::stop_token token) const {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-plan"));
        return hitsFrom(invoke(req, token));
    }

    std::vector<JsonObject> search(const std::wstring& source, const JsonObject& variant, std::stop_token token) const {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-search"));
        req.Insert(L"Source", JsonValue::CreateStringValue(source));
        req.Insert(L"Hit", variant);
        return hitsFrom(invoke(req, token));
    }

    FetchResult fetch(const std::wstring& source, const JsonObject& hit, bool qrc, std::stop_token token) const {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(qrc ? L"taskbar-qrc" : L"taskbar-fetch"));
        req.Insert(L"Source", JsonValue::CreateStringValue(source));
        req.Insert(L"Hit", hit);
        auto resp = invoke(req, token);
        if (!resp) return {};
        auto pVal = resp.TryLookup(L"Payload");
        if (!pVal || pVal.ValueType() != JsonValueType::Object) return {};
        FetchResult out;
        out.lines = decodePayload(pVal.GetObject(), source, hit, durationMs);
        if (!out.lines.empty() && hit) {
            double dm = hit.GetNamedNumber(L"DurationMS", 0);
            if (dm > 0) out.durationSec = dm / 1000.0;
        }
        return out;
    }

    void qqSecondary(const JsonObject& hit, std::vector<LyricLine>& content, std::stop_token token) const {
        auto res = fetch(L"QQMusic", hit, false, token);
        if (res.lines.empty()) return;
        std::vector<LyricLine> trans, roma;
        for (const auto& c : res.lines) {
            if (!c.translation.empty()) trans.push_back(LyricLine{c.at, c.until, c.translation, {}, {}, {}});
            if (!c.romanization.empty()) roma.push_back(LyricLine{c.at, c.until, c.romanization, {}, {}, {}});
        }
        attachSecondary(content, trans, false);
        attachSecondary(content, roma, true);
    }

    static std::vector<JsonObject> parseVariants(const std::vector<std::wstring>& serialized) {
        std::vector<JsonObject> out;
        out.reserve(serialized.size());
        for (const auto& raw : serialized) {
            JsonObject obj{nullptr};
            if (JsonObject::TryParse(raw, obj) && obj) out.push_back(std::move(obj));
        }
        return out;
    }

    std::optional<OnlineOutcome> metadata(const std::wstring& source,
                                          const std::vector<std::wstring>& serializedVariants,
                                          std::stop_token token) const {
        auto variants = parseVariants(serializedVariants);
        std::set<std::string> searched, attempted;
        for (const auto& variant : variants) {
            if (token.stop_requested()) return std::nullopt;
            std::string q = jsonExtra(variant, L"query");
            if (!searched.insert(q).second) continue;
            auto ranked = search(source, variant, token);
            size_t limit = (source == L"SodaMusic") ? 3 : ranked.size();
            size_t tried = 0;
            for (const auto& hit : ranked) {
                if (tried >= limit || token.stop_requested()) break;
                std::string id = jsonStr(hit, L"ID");
                if (!attempted.insert(id).second) continue;
                ++tried;
                auto res = fetch(source, hit, false, token);
                if (!res.lines.empty()) {
                    return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
                }
            }
        }
        return std::nullopt;
    }

    void runSecondaryBackfill(const OnlineOutcome& outcome, std::vector<LyricLine>& lines, std::stop_token token) {
        if (token.stop_requested() || lines.empty()) return;
        if (outcome.secondaryKind == SecondaryKind::QrcQqBackfill) {
            JsonObject hit{nullptr};
            if (!outcome.qqHitJson.empty() && JsonObject::TryParse(outcome.qqHitJson, hit) && hit) {
                qqSecondary(hit, lines, token);
            }
            return;
        }
        if (outcome.secondaryKind == SecondaryKind::KugouQqBackfill) {
            std::wstring cachedHit;
            {
                std::lock_guard lk(qqCacheMutex);
                cachedHit = cachedQqHitJson;
            }
            if (!cachedHit.empty()) {
                JsonObject hit{nullptr};
                if (JsonObject::TryParse(cachedHit, hit) && hit) {
                    qqSecondary(hit, lines, token);
                    return;
                }
            }
            auto variants = parseVariants(variantJsons);
            for (const auto& v : variants) {
                if (token.stop_requested()) return;
                auto qqHits = search(L"QQMusic", v, token);
                if (!qqHits.empty()) {
                    qqSecondary(qqHits.front(), lines, token);
                    return;
                }
            }
        }
    }

    std::optional<OnlineOutcome> runOnline() {
        if (title.empty() || stop.stop_requested()) return std::nullopt;
        auto variants = plan(stop);
        variantJsons.clear();
        variantJsons.reserve(variants.size());
        for (const auto& v : variants) {
            variantJsons.emplace_back(v.Stringify().c_str());
        }
        const std::wstring& player = sourceApp;

        // 1. 网易云精准 song_id 直取（100% 不串歌，严格串行优先）
        if (player == L"Netease" && !songId.empty()) {
            JsonObject hit;
            hit.Insert(L"ID", JsonValue::CreateStringValue(songId));
            auto res = fetch(L"Netease", hit, false, stop);
            if (!res.lines.empty()) {
                return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
            }
        }
        // 2. QQ 音乐精准 qq:/qqid: 直取（严格串行优先）
        if (player == L"QQMusic" && !songId.empty()) {
            if (songId.starts_with(L"qq:") && songId.size() >= 11 && songId.size() <= 35) {
                JsonObject hit, extra;
                extra.Insert(L"mid", JsonValue::CreateStringValue(songId.substr(3)));
                hit.Insert(L"Extra", extra);
                auto res = fetch(L"QQMusic", hit, false, stop);
                if (!res.lines.empty()) {
                    return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
                }
            } else if (songId.starts_with(L"qqid:") && songId.size() > 5 && songId.size() <= 21) {
                JsonObject hit;
                hit.Insert(L"ID", JsonValue::CreateStringValue(songId.substr(5)));
                auto res = fetch(L"QQMusic", hit, true, stop);
                if (!res.lines.empty()) {
                    return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::QrcQqBackfill,
                                         std::wstring(hit.Stringify().c_str())};
                }
            }
        }

        // Tiers 3..9: 有界对冲并发（最多 4 路并发，按既有层级优先级裁决，低优先级立即 cancel）
        std::vector<std::function<std::optional<OnlineOutcome>(std::stop_token)>> tiers;
        tiers.reserve(6);

        // 3. 汽水音乐优先
        if (player == L"SodaMusic") {
            tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
                RoThreadGuard ro;
                return metadata(L"SodaMusic", variantJsons, token);
            });
        }

        // 4. Kugou（逐字 KRC 主歌词立即返回；QQ 补译文异步回填）
        tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
            RoThreadGuard ro;
            auto localVariants = parseVariants(variantJsons);
            for (const auto& variant : localVariants) {
                if (token.stop_requested()) return std::nullopt;
                auto ranked = search(L"Kugou", variant, token);
                for (const auto& hit : ranked) {
                    if (token.stop_requested()) return std::nullopt;
                    uint64_t dur = durationMs;
                    if (dur == 0) {
                        double dm = hit.GetNamedNumber(L"DurationMS", 0);
                        if (dm > 0) dur = static_cast<uint64_t>(dm);
                    }
                    JsonObject candReq;
                    candReq.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-kugou-candidates"));
                    candReq.Insert(L"Source", JsonValue::CreateStringValue(L"Kugou"));
                    candReq.Insert(L"Hit", hit);
                    candReq.Insert(L"DurationMS", JsonValue::CreateNumberValue(static_cast<double>(dur)));
                    auto cands = hitsFrom(LyricWorkerClient::instance().call(candReq, token));
                    for (const auto& cand : cands) {
                        if (token.stop_requested()) return std::nullopt;
                        auto res = fetch(L"Kugou", cand, false, token);
                        if (!res.lines.empty()) {
                            double resolvedDur = res.durationSec;
                            if (resolvedDur <= 0.0) {
                                double dm = hit.GetNamedNumber(L"DurationMS", 0);
                                if (dm > 0) resolvedDur = dm / 1000.0;
                            }
                            return OnlineOutcome{std::move(res.lines), resolvedDur, SecondaryKind::KugouQqBackfill, {}};
                        }
                    }
                }
            }
            return std::nullopt;
        });

        // 5 & 6. QQMusic QRC（主歌词立即返回，译文异步回填）+ 复用候选列表的 QQMusic LRC
        tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
            RoThreadGuard ro;
            auto localVariants = parseVariants(variantJsons);
            std::vector<std::vector<JsonObject>> qqSaved;
            for (const auto& variant : localVariants) {
                if (token.stop_requested()) return std::nullopt;
                auto cands = search(L"QQMusic", variant, token);
                if (!cands.empty()) {
                    std::lock_guard lk(qqCacheMutex);
                    if (cachedQqHitJson.empty()) {
                        cachedQqHitJson = cands.front().Stringify().c_str();
                    }
                }
                for (const auto& hit : cands) {
                    if (token.stop_requested()) return std::nullopt;
                    if (jsonStr(hit, L"ID").empty()) continue;
                    auto res = fetch(L"QQMusic", hit, true, token);
                    if (!res.lines.empty()) {
                        return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::QrcQqBackfill,
                                             std::wstring(hit.Stringify().c_str())};
                    }
                }
                qqSaved.push_back(std::move(cands));
            }
            for (const auto& cands : qqSaved) {
                for (const auto& hit : cands) {
                    if (token.stop_requested()) return std::nullopt;
                    auto res = fetch(L"QQMusic", hit, false, token);
                    if (!res.lines.empty()) {
                        return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
                    }
                }
            }
            return std::nullopt;
        });

        // 7. LRCLIB（原文 + 简体，串行遵守 Go worker tbLrclib 冷却）
        tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
            RoThreadGuard ro;
            for (bool structured : {false, true}) {
                if (token.stop_requested()) return std::nullopt;
                JsonObject req;
                req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-fetch"));
                req.Insert(L"Source", JsonValue::CreateStringValue(L"LRCLIB"));
                req.Insert(L"Structured", JsonValue::CreateBooleanValue(structured));
                auto resp = invoke(req, token);
                if (resp) {
                    auto pVal = resp.TryLookup(L"Payload");
                    if (pVal && pVal.ValueType() == JsonValueType::Object) {
                        auto lines = decodePayload(pVal.GetObject(), L"LRCLIB", JsonObject{}, durationMs);
                        if (!lines.empty()) {
                            return OnlineOutcome{std::move(lines), 0.0, SecondaryKind::None, {}};
                        }
                    }
                }
            }
            return std::nullopt;
        });

        // 8. 非网易云时尝试网易云元数据搜索
        if (player != L"Netease") {
            tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
                RoThreadGuard ro;
                return metadata(L"Netease", variantJsons, token);
            });
        }

        // 9. 非汽水时尝试汽水元数据搜索
        if (player != L"SodaMusic") {
            tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
                RoThreadGuard ro;
                return metadata(L"SodaMusic", variantJsons, token);
            });
        }

        return runHedgedTiers<OnlineOutcome>(tiers, stop, /*maxInFlight=*/4, std::chrono::milliseconds(40));
    }
};

std::wstring makeCacheName(const std::wstring& source, const std::wstring& songId, const std::wstring& artist,
                           const std::wstring& title) {
    std::wstring base = !songId.empty() ? (L"v2_" + source + L"_" + songId) : (L"v2_" + artist + L" - " + title);
    std::wstring clean;
    for (wchar_t ch : base) {
        if (ch < 32 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' || ch == L'"' ||
            ch == L'<' || ch == L'>' || ch == L'|')
            clean.push_back(L'_');
        else
            clean.push_back(ch);
    }
    if (clean.size() > 140) clean.resize(140);
    return clean + L".lrc";
}

} // namespace

OnlineLyrics::~OnlineLyrics() {
    cancel();
}

void OnlineLyrics::cancel() {
    activeGen.store(0, std::memory_order_release);
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    std::lock_guard guard(lock);
    completed.reset();
}

std::shared_ptr<const OnlineLyrics::Result> OnlineLyrics::poll(uint64_t expectedGeneration) {
    std::lock_guard guard(lock);
    if (completed && completed->generation == expectedGeneration) return completed;
    return {};
}

std::wstring OnlineLyrics::urlEncodeUtf8(std::wstring_view input) {
    std::string utf8 = wideToUtf8(input);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::string OnlineLyrics::mergeTranslatedLrc(std::string_view original, std::string_view translation) {
    auto main = parseLrcLines(original);
    if (main.empty()) return std::string(original);
    if (!translation.empty()) {
        auto extra = parseLrcLines(translation);
        attachSecondary(main, extra, false);
    }
    return serializeToEnhancedLrc(main);
}

std::string OnlineLyrics::parseWordToEnhancedLrc(std::string_view raw, std::string_view format,
                                                 std::string_view translation, std::string_view fallback) {
    auto lines = parseWordLines(raw, format);
    if (lines.empty() && !fallback.empty()) lines = parseLrcLines(fallback);
    if (!lines.empty() && !translation.empty()) {
        auto extra = parseWordLines(translation, "Yrc");
        if (extra.empty()) extra = parseLrcLines(translation);
        attachSecondary(lines, extra, false);
    }
    return serializeToEnhancedLrc(lines);
}

std::string OnlineLyrics::decodeKrcToEnhancedLrc(std::string_view rawBytes) {
    auto plain = decryptKrc(rawBytes);
    if (!plain || plain->empty()) return {};
    auto lines = parseWordLines(*plain, "Krc");
    return serializeToEnhancedLrc(lines);
}

void OnlineLyrics::request(uint64_t generation, const std::wstring& key, const std::wstring& source,
                           const std::wstring& artist, const std::wstring& title, const std::wstring& album,
                           const std::wstring& songId, double durationSeconds, const std::filesystem::path& cacheDir) {
    cancel();
    if (title.empty()) return;
    activeGen.store(generation, std::memory_order_release);

    worker = std::jthread(
        [this, generation, key, source, artist, title, album, songId, durationSeconds, cacheDir](std::stop_token stop) {
            const HRESULT hrInit = RoInitialize(RO_INIT_MULTITHREADED);

            auto isActive = [&]() -> bool {
                return !stop.stop_requested() && activeGen.load(std::memory_order_acquire) == generation;
            };

            std::wstring player = detectOfficialPlayer(source);
            std::filesystem::path cacheFile;
            if (!cacheDir.empty()) {
                cacheFile = cacheDir / L"OnlineCache" / makeCacheName(player, songId, artist, title);
            }

            auto publish = [&](uint64_t revision, const std::string& lrc, double durationSec, bool writeCache) {
                if (!isActive() || lrc.empty()) return;
                auto res = std::make_shared<Result>();
                res->generation = generation;
                res->revision = revision;
                res->key = key;
                res->lrc = lrc;
                res->durationSeconds = durationSec;
                res->ready = true;
                {
                    std::lock_guard guard(lock);
                    if (activeGen.load(std::memory_order_acquire) != generation) return;
                    if (!completed || completed->generation != generation || revision > completed->revision) {
                        completed = std::move(res);
                    }
                }
                if (writeCache && !cacheFile.empty()) {
                    writeCacheAtomicallyIfActive(cacheFile, lrc, generation, revision, isActive);
                }
            };

            bool loadedFromCache = false;
            if (!cacheFile.empty()) {
                std::error_code ec;
                if (std::filesystem::is_regular_file(cacheFile, ec)) {
                    auto sz = std::filesystem::file_size(cacheFile, ec);
                    if (!ec && sz > 0 && sz <= kMaxLyricBytes) {
                        std::ifstream f(cacheFile, std::ios::binary);
                        std::string cached(static_cast<size_t>(sz), '\0');
                        if (f.read(cached.data(), static_cast<std::streamsize>(sz)) && !cached.empty()) {
                            publish(1, cached, 0.0, false);
                            loadedFromCache = true;
                        }
                    }
                }
            }

            if (!loadedFromCache && isActive()) {
                TaskbarEngine engine;
                engine.title = title;
                engine.artist = artist;
                engine.album = album;
                engine.sourceApp = player;
                engine.songId = songId;
                engine.durationMs = (durationSeconds > 0.0 && std::isfinite(durationSeconds))
                                        ? static_cast<uint64_t>(std::llround(durationSeconds * 1000.0))
                                        : 0;
                engine.stop = stop;

                if (auto outcome = engine.runOnline(); outcome && !outcome->lines.empty() && isActive()) {
                    std::string primaryLrc = serializeToEnhancedLrc(outcome->lines);
                    publish(1, primaryLrc, outcome->durationSec, true);

                    if (outcome->secondaryKind != TaskbarEngine::SecondaryKind::None && isActive()) {
                        engine.runSecondaryBackfill(*outcome, outcome->lines, stop);
                        if (isActive()) {
                            std::string enrichedLrc = serializeToEnhancedLrc(outcome->lines);
                            if (!enrichedLrc.empty() && enrichedLrc != primaryLrc) {
                                publish(2, enrichedLrc, outcome->durationSec, true);
                            }
                        }
                    }
                }
            }

            if (SUCCEEDED(hrInit)) RoUninitialize();
        });
}

} // namespace island
