#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::lyrics_parse {

inline constexpr size_t kMaxLyricBytes = 8 * 1024 * 1024;
inline constexpr size_t kMaxLrcTimestampsPerLine = 32;
inline constexpr size_t kMaxLrcLineTextBytes = 4096;
inline constexpr size_t kMaxOutputLines = 8192;
inline constexpr size_t kMaxTotalOutputChars = 2 * 1024 * 1024;
inline constexpr size_t kMaxWordsPerLine = 1024;
inline constexpr uint64_t kMaxLyricTimestampMs = 864000000ULL; // 240 小时
inline constexpr double kMaxSafeDoubleU64 = 9007199254740991.0; // 2^53 - 1，IEEE-754 精确整数安全上限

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

inline std::string_view stripBomView(std::string_view s) {
    if (s.size() >= 3 &&
        static_cast<uint8_t>(s[0]) == 0xEF &&
        static_cast<uint8_t>(s[1]) == 0xBB &&
        static_cast<uint8_t>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return s;
}

inline std::string stripBom(std::string_view s) {
    return std::string(stripBomView(s));
}

inline std::string trimAscii(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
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

/// 按 RFC 3629 校验 s[pos...] 是否为完整合法的 UTF-8 码点，合法返回字节数（1..4），否则返回 0。
inline size_t utf8ValidSeqLen(std::string_view s, size_t pos) {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 <= 0x7Fu) {
        return 1;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (pos + 2 > s.size()) return 0;
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        return ((b1 & 0xC0u) == 0x80u) ? 2 : 0;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        if (pos + 3 > s.size()) return 0;
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0;
        if (b0 == 0xE0u && b1 < 0xA0u) return 0;  // 拒绝 overlong
        if (b0 == 0xEDu && b1 >= 0xA0u) return 0; // 拒绝 UTF-16 代理区 U+D800..U+DFFF
        return 3;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        if (pos + 4 > s.size()) return 0;
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0;
        if (b0 == 0xF0u && b1 < 0x90u) return 0;  // 拒绝 overlong
        if (b0 == 0xF4u && b1 >= 0x90u) return 0; // 拒绝超出 U+10FFFF
        return 4;
    }
    return 0;
}

/// 校验整段字符串是否严格符合 RFC 3629 UTF-8 编码。
inline bool isValidUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const size_t step = utf8ValidSeqLen(s, i);
        if (step == 0) return false;
        i += step;
    }
    return true;
}

/// 仅在超长原始输入截断边界处回退，避免拦腰切断边界处的合法多字节 UTF-8 字符。
inline std::string_view clampUtf8Boundary(std::string_view s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t len = maxBytes;
    while (len > 0 && (static_cast<uint8_t>(s[len]) & 0xC0u) == 0x80u) {
        --len;
    }
    return s.substr(0, len);
}

/// 按 RFC 3629 UTF-8 字符边界安全截断：从头逐码点校验至不超过 maxBytes，
/// 遇到任何非法字节或残缺序列立即停止，保证返回的 string_view 整体为合法 UTF-8。
inline std::string_view truncateUtf8(std::string_view s, size_t maxBytes) {
    const size_t limit = std::min(s.size(), maxBytes);
    const std::string_view prefix = s.substr(0, limit);
    size_t i = 0;
    while (i < limit) {
        const size_t step = utf8ValidSeqLen(prefix, i);
        if (step == 0) break;
        i += step;
    }
    return prefix.substr(0, i);
}

/// 按 RFC 3629 逐码点净化 UTF-8 文本：跳过所有内嵌及尾部非法字节序列（含紧随续字节），
/// 并在不超过 maxBytes 的完整码点边界处截断，保证返回值整体为合法 UTF-8。
inline std::string sanitizeUtf8(std::string_view s, size_t maxBytes = std::string_view::npos) {
    std::string out;
    out.reserve(std::min(s.size(), maxBytes));
    for (size_t i = 0; i < s.size();) {
        const size_t charLen = utf8ValidSeqLen(s, i);
        if (charLen == 0) {
            ++i;
            while (i < s.size() && (static_cast<uint8_t>(s[i]) & 0xC0u) == 0x80u) {
                ++i;
            }
            continue;
        }
        if (charLen > maxBytes - out.size()) break;
        out.append(s.substr(i, charLen));
        i += charLen;
    }
    return out;
}

/// 纯 C++23 UTF-8 码点切分，替代 Win32 MultiByteToWideChar/WideCharToMultiByte。
inline std::vector<std::string_view> splitUtf8Codepoints(std::string_view s) {
    std::vector<std::string_view> out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        size_t step = utf8ValidSeqLen(s, i);
        if (step == 0) step = 1;
        out.push_back(s.substr(i, step));
        i += step;
    }
    return out;
}

/// 安全 double -> uint64_t 转换，彻底避免 NaN/Inf/负数/越界值强转 UB。
inline std::optional<uint64_t> safeDoubleToU64(double v, double maxSafeDouble = kMaxSafeDoubleU64) {
    const double upper = (std::isfinite(maxSafeDouble) && maxSafeDouble >= 0.0)
        ? std::min(maxSafeDouble, kMaxSafeDoubleU64)
        : kMaxSafeDoubleU64;
    if (!std::isfinite(v) || v < 0.0 || v > upper) return std::nullopt;
    return static_cast<uint64_t>(v);
}

inline std::optional<uint64_t> checkedAddU64(uint64_t a, uint64_t b) {
    if (b > std::numeric_limits<uint64_t>::max() - a) return std::nullopt;
    return a + b;
}

inline uint64_t saturatingAddU64(uint64_t a, uint64_t b) {
    if (b > std::numeric_limits<uint64_t>::max() - a) return std::numeric_limits<uint64_t>::max();
    return a + b;
}

inline std::optional<uint64_t> checkedMulU64(uint64_t a, uint64_t b) {
    if (a == 0 || b == 0) return 0ULL;
    if (a > std::numeric_limits<uint64_t>::max() / b) return std::nullopt;
    return a * b;
}

/// 无 UB 的无符号基准时间与有符号偏移相加，支持 INT64_MIN 与超大值校验。
inline std::optional<uint64_t> checkedAddSignedOffset(uint64_t base, int64_t delta,
                                                      uint64_t maxVal = kMaxLyricTimestampMs) {
    if (base > maxVal) return std::nullopt;
    if (delta >= 0) {
        const uint64_t udelta = static_cast<uint64_t>(delta);
        if (udelta > maxVal - base) return std::nullopt;
        return base + udelta;
    }
    // 避免对 INT64_MIN 直接取负触发有符号溢出 UB
    const uint64_t mag = static_cast<uint64_t>(-(delta + 1)) + 1ULL;
    return (mag >= base) ? 0ULL : (base - mag);
}

/// 无溢出计算 index * total / count，乘法可能回绕时返回 std::nullopt。
inline std::optional<uint64_t> safeScaledOffset(uint64_t index, uint64_t total, uint64_t count) {
    if (count == 0) return std::nullopt;
    auto prod = checkedMulU64(index, total);
    if (!prod) return std::nullopt;
    return *prod / count;
}

inline std::optional<uint64_t> parseStampMs(std::string_view s) {
    const auto colon = s.find(':');
    if (colon == std::string_view::npos || colon == 0) return std::nullopt;
    uint64_t mins = 0;
    for (size_t i = 0; i < colon; ++i) {
        if (s[i] < '0' || s[i] > '9') return std::nullopt;
        // 超过 240 小时（14400 分钟）直接拒绝，防止 mins * 10 溢出回绕
        if (mins > kMaxLyricTimestampMs / 60000ULL) return std::nullopt;
        mins = mins * 10ULL + static_cast<uint64_t>(s[i] - '0');
    }
    std::string_view secPart = s.substr(colon + 1);
    while (!secPart.empty() && (secPart.front() == ' ' || secPart.front() == '\t')) secPart.remove_prefix(1);
    if (secPart.empty() || secPart.size() > 32) return std::nullopt;
    char* endPtr = nullptr;
    std::string tmp(secPart);
    const double secs = std::strtod(tmp.c_str(), &endPtr);
    if (endPtr == tmp.c_str() || !std::isfinite(secs) || secs < 0.0) return std::nullopt;
    const double ms = (static_cast<double>(mins) * 60.0 + secs) * 1000.0 + 0.5;
    return safeDoubleToU64(ms, static_cast<double>(kMaxLyricTimestampMs));
}

inline void finishLines(std::vector<LyricLine>& lines) {
    std::stable_sort(lines.begin(), lines.end(), [](const LyricLine& a, const LyricLine& b) {
        return a.at < b.at;
    });
    for (size_t i = 0; i < lines.size(); ++i) {
        const uint64_t end = (i + 1 < lines.size()) ? lines[i + 1].at : saturatingAddU64(lines[i].at, 6000ULL);
        const uint64_t wordEnd = lines[i].words.empty() ? end : lines[i].words.back().until;
        lines[i].until = std::max(wordEnd, saturatingAddU64(lines[i].at, 1ULL));
    }
}

inline std::vector<LyricLine> parseLrcLines(std::string_view input) {
    std::vector<LyricLine> out;
    if (input.size() > kMaxLyricBytes) {
        input = clampUtf8Boundary(input, kMaxLyricBytes);
    }
    std::string_view restAll = stripBomView(input);
    size_t totalOutputChars = 0;

    while (!restAll.empty() && out.size() < kMaxOutputLines && totalOutputChars < kMaxTotalOutputChars) {
        const auto nl = restAll.find('\n');
        std::string_view raw = (nl == std::string_view::npos) ? restAll : restAll.substr(0, nl);
        restAll.remove_prefix((nl == std::string_view::npos) ? restAll.size() : nl + 1);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);

        std::vector<uint64_t> times;
        std::string_view r = raw;
        while (!r.empty() && r.front() == '[') {
            const auto end = r.find(']');
            if (end == std::string_view::npos) break;
            const auto ms = parseStampMs(r.substr(1, end - 1));
            if (!ms) {
                times.clear();
                break;
            }
            if (times.size() < kMaxLrcTimestampsPerLine) {
                times.push_back(*ms);
            }
            r.remove_prefix(end + 1);
        }
        while (!r.empty() && (r.front() == ' ' || r.front() == '\t')) r.remove_prefix(1);
        while (!r.empty() && (r.back() == ' ' || r.back() == '\t')) r.remove_suffix(1);
        if (r.empty() || times.empty()) continue;

        std::string cleanText = trimAscii(sanitizeUtf8(r, kMaxLrcLineTextBytes));
        if (cleanText.empty()) continue;

        for (uint64_t at : times) {
            if (out.size() >= kMaxOutputLines) break;
            if (cleanText.size() > kMaxTotalOutputChars - totalOutputChars) break;
            LyricLine ln;
            ln.at = at;
            ln.text = cleanText;
            totalOutputChars += ln.text.size();
            out.push_back(std::move(ln));
        }
    }
    finishLines(out);
    return out;
}

inline std::string unwrapQrcXml(std::string_view input) {
    std::string s = stripBom(input);
    if (s.find("<Lyric_1") != std::string::npos) {
        auto pos = s.find("LyricContent=\"");
        if (pos == std::string::npos) return {};
        pos += 14;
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

inline std::vector<LyricLine> parseWordLines(std::string_view input, std::string_view fmt) {
    const bool isQrc = (fmt == "Qrc");
    const bool isKrc = (fmt == "Krc");
    const bool isYrc = (fmt == "Yrc");
    if (input.size() > kMaxLyricBytes) {
        input = clampUtf8Boundary(input, kMaxLyricBytes);
    }

    std::string owned;
    std::string_view all;
    if (isQrc) {
        owned = unwrapQrcXml(input);
        all = owned;
    } else if (isKrc) {
        owned = stripBom(input);
        replaceAll(owned, "&apos;", "'");
        replaceAll(owned, "&quot;", "\"");
        replaceAll(owned, "&amp;", "&");
        all = owned;
    } else {
        all = stripBomView(input);
    }

    std::vector<LyricLine> out;
    size_t totalOutputChars = 0;

    while (!all.empty() && out.size() < kMaxOutputLines && totalOutputChars < kMaxTotalOutputChars) {
        const auto nl = all.find('\n');
        std::string_view raw = (nl == std::string_view::npos) ? all : all.substr(0, nl);
        all.remove_prefix((nl == std::string_view::npos) ? all.size() : nl + 1);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        if (isYrc) {
            while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) raw.remove_prefix(1);
        }

        // 匹配行头 [at,length]
        uint64_t at = 0, length = 0;
        bool hasHead = false;
        std::string_view body;
        if (!raw.empty() && raw.front() == '[') {
            const auto close = raw.find(']');
            if (close != std::string_view::npos) {
                std::string_view inside = raw.substr(1, close - 1);
                const auto comma = inside.find(',');
                if (comma != std::string_view::npos) {
                    const auto r1 = std::from_chars(inside.data(), inside.data() + comma, at);
                    const auto r2 = std::from_chars(inside.data() + comma + 1, inside.data() + inside.size(), length);
                    if (r1.ec == std::errc{} && r1.ptr == inside.data() + comma &&
                        r2.ec == std::errc{} && r2.ptr == inside.data() + inside.size()) {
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
                        while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) t.remove_suffix(1);
                        std::string cleanT = sanitizeUtf8(t, kMaxLrcLineTextBytes);
                        while (!cleanT.empty() && (cleanT.back() == ' ' || cleanT.back() == '\t')) cleanT.pop_back();
                        if (!cleanT.empty() && cleanT.size() <= kMaxTotalOutputChars - totalOutputChars) {
                            LyricLine ln;
                            ln.at = *ms;
                            ln.text = std::move(cleanT);
                            totalOutputChars += ln.text.size();
                            out.push_back(std::move(ln));
                        }
                    }
                }
            }
            continue;
        }

        // 严格范围校验：拒绝超出合理时间范围的行头时间戳或时长，防止后续溢出 UB
        if (at > kMaxLyricTimestampMs || length > kMaxLyricTimestampMs) {
            continue;
        }

        // 解析逐字标签
        struct Tag {
            size_t start, end;
            int64_t t1, t2;
        };
        std::vector<Tag> tags;
        size_t lastTokenEnd = body.size();
        const char openCh = isKrc ? '<' : '(';
        const char closeCh = isKrc ? '>' : ')';
        constexpr size_t kMaxWordTagInnerBytes = 64;
        for (size_t i = 0; i < body.size(); ++i) {
            if (tags.size() >= kMaxWordsPerLine) {
                if (isQrc) break;
                // KRC/YRC 达到词数上限后继续定位下一个真实标签起点，避免将后续原始标签混入最后一词正文；
                // 最多向后扫描 kMaxLrcLineTextBytes + 4 字节，防止恶意超长行导致无界扫描。
                if (i >= tags.back().end + kMaxLrcLineTextBytes + 4) {
                    lastTokenEnd = tags.back().end + kMaxLrcLineTextBytes + 4;
                    break;
                }
            }
            if (body[i] != openCh) continue;
            // 有界扫描窗口：仅在 kMaxWordTagInnerBytes 字节内查找闭括号；
            // 若先遇到新的开括号则立即快进至该位置重新判定，消除畸形长行的 O(N^2) 退化。
            const size_t scanLimit = std::min(body.size(), i + 1 + kMaxWordTagInnerBytes + 1);
            size_t end = std::string_view::npos;
            size_t nestedOpen = std::string_view::npos;
            for (size_t j = i + 1; j < scanLimit; ++j) {
                const char ch = body[j];
                if (ch == openCh) {
                    nestedOpen = j;
                    break;
                }
                if (ch == closeCh) {
                    end = j;
                    break;
                }
            }
            if (nestedOpen != std::string_view::npos) {
                i = nestedOpen - 1;
                continue;
            }
            if (end == std::string_view::npos) {
                i = scanLimit - 1;
                continue;
            }
            std::string_view inside = body.substr(i + 1, end - i - 1);
            const auto c1 = inside.find(',');
            if (c1 == std::string_view::npos) { i = end; continue; }
            std::string_view s1 = inside.substr(0, c1);
            std::string_view rest2 = inside.substr(c1 + 1);
            const auto c2 = rest2.find(',');
            if ((isYrc || isKrc) && c2 == std::string_view::npos) { i = end; continue; }
            if (isQrc && c2 != std::string_view::npos) { i = end; continue; }
            std::string_view s2 = (c2 == std::string_view::npos) ? rest2 : rest2.substr(0, c2);
            int64_t v1 = 0, v2 = 0;
            const auto p1 = std::from_chars(s1.data(), s1.data() + s1.size(), v1);
            const auto p2 = std::from_chars(s2.data(), s2.data() + s2.size(), v2);
            if (p1.ec == std::errc{} && p1.ptr == s1.data() + s1.size() &&
                p2.ec == std::errc{} && p2.ptr == s2.data() + s2.size()) {
                if (isQrc && (v1 < 0 || v2 < 0)) { i = end; continue; }
                if (tags.size() >= kMaxWordsPerLine) {
                    lastTokenEnd = i;
                    break;
                }
                tags.push_back({i, end + 1, v1, v2});
            }
            i = end;
        }

        LyricLine ln;
        ln.at = at;
        size_t pos = 0;
        for (size_t i = 0; i < tags.size(); ++i) {
            const auto& tg = tags[i];
            if (!isQrc && tg.start != pos) break;
            const size_t nextStart = (i + 1 < tags.size()) ? tags[i + 1].start : lastTokenEnd;
            std::string_view token = isQrc
                ? body.substr(pos, tg.start - pos)
                : body.substr(tg.end, nextStart - tg.end);
            pos = isQrc ? tg.end : nextStart;
            if (token.empty()) continue;

            uint64_t wStart = 0;
            if (isKrc) {
                auto wStartOpt = checkedAddSignedOffset(at, tg.t1, kMaxLyricTimestampMs);
                if (!wStartOpt) continue;
                wStart = *wStartOpt;
            } else {
                if (tg.t1 > static_cast<int64_t>(kMaxLyricTimestampMs)) continue;
                wStart = (tg.t1 > 0) ? static_cast<uint64_t>(tg.t1) : 0ULL;
            }
            const uint64_t wDur = (tg.t2 > 1) ? static_cast<uint64_t>(tg.t2) : 1ULL;
            if (wDur > kMaxLyricTimestampMs) continue;
            auto wEndOpt = checkedAddU64(wStart, wDur);
            if (!wEndOpt || *wEndOpt > kMaxLyricTimestampMs + 6000ULL) continue;

            if (ln.text.size() >= kMaxLrcLineTextBytes) break;
            const size_t remaining = kMaxLrcLineTextBytes - ln.text.size();
            std::string cleanToken = sanitizeUtf8(token, remaining);
            if (cleanToken.empty()) {
                if (remaining < 4) break;
                continue;
            }
            ln.text.append(cleanToken);
            ln.words.push_back(WordSpan{wStart, *wEndOpt, std::move(cleanToken)});
        }

        if (ln.words.empty() && isKrc) {
            std::string cleaned;
            for (size_t i = 0; i < body.size();) {
                if (body[i] == '<') {
                    const auto end = body.find('>', i + 1);
                    if (end == std::string_view::npos) break;
                    i = end + 1;
                    continue;
                }
                const size_t charLen = utf8ValidSeqLen(body, i);
                if (charLen == 0) {
                    // 按 RFC 3629 整段跳过非法序列（非法首字节及紧随的续字节）
                    ++i;
                    while (i < body.size() && (static_cast<uint8_t>(body[i]) & 0xC0u) == 0x80u) {
                        ++i;
                    }
                    continue;
                }
                if (cleaned.size() + charLen > kMaxLrcLineTextBytes) break;
                cleaned.append(body.substr(i, charLen));
                i += charLen;
            }
            ln.text = trimAscii(cleaned);
            auto cps = splitUtf8Codepoints(ln.text);
            if (cps.size() > kMaxWordsPerLine) {
                const size_t cutBytes = static_cast<size_t>(
                    (cps[kMaxWordsPerLine - 1].data() + cps[kMaxWordsPerLine - 1].size()) - ln.text.data());
                ln.text.resize(cutBytes);
                while (!ln.text.empty() && (ln.text.back() == ' ' || ln.text.back() == '\t')) {
                    ln.text.pop_back();
                }
                cps = splitUtf8Codepoints(ln.text);
            }
            const size_t cpCount = cps.size();
            if (cpCount > 0) {
                const auto minTotalOpt = checkedMulU64(static_cast<uint64_t>(cpCount), 120ULL);
                if (minTotalOpt) {
                    const uint64_t total = std::max<uint64_t>(length, *minTotalOpt);
                    for (size_t i = 0; i < cpCount; ++i) {
                        const auto offSt = safeScaledOffset(static_cast<uint64_t>(i), total, static_cast<uint64_t>(cpCount));
                        const auto offEn = safeScaledOffset(static_cast<uint64_t>(i + 1), total, static_cast<uint64_t>(cpCount));
                        if (!offSt || !offEn) {
                            ln.words.clear();
                            break;
                        }
                        const auto stOpt = checkedAddU64(at, *offSt);
                        const auto rawEnOpt = checkedAddU64(at, *offEn);
                        if (!stOpt || !rawEnOpt) {
                            ln.words.clear();
                            break;
                        }
                        const uint64_t st = *stOpt;
                        const uint64_t en = std::max(*rawEnOpt, saturatingAddU64(st, 1ULL));
                        ln.words.push_back(WordSpan{st, en, std::string(cps[i])});
                    }
                }
            }
        }
        if (!isQrc) {
            while (!ln.text.empty() && (ln.text.back() == ' ' || ln.text.back() == '\t')) ln.text.pop_back();
        }
        if (!ln.text.empty() && !ln.words.empty()) {
            if (ln.text.size() > kMaxTotalOutputChars - totalOutputChars) break;
            totalOutputChars += ln.text.size();
            out.push_back(std::move(ln));
        }
    }
    finishLines(out);
    return out;
}

inline void attachSecondary(std::vector<LyricLine>& main, const std::vector<LyricLine>& extra, bool romanization) {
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

inline void alignPreview(std::vector<LyricLine>& lines, uint64_t offset, uint64_t fullDur, uint64_t playDur) {
    if (offset == 0) return;
    const uint64_t end = saturatingAddU64(offset, playDur);
    std::vector<uint64_t> starts;
    starts.reserve(lines.size());
    for (const auto& c : lines) starts.push_back(c.at);
    std::vector<LyricLine> kept;
    for (size_t i = 0; i < lines.size(); ++i) {
        auto& c = lines[i];
        const uint64_t lineEnd = !c.words.empty()
            ? c.words.back().until
            : (i + 1 < starts.size() ? starts[i + 1] : fullDur);
        if (lineEnd <= offset || c.at >= end) continue;
        if (!c.words.empty()) {
            std::vector<WordSpan> wkept;
            std::string rebuilt;
            for (auto& w : c.words) {
                if (w.until <= offset || w.at >= end) continue;
                w.at = (w.at > offset) ? (w.at - offset) : uint64_t{0};
                w.until = std::min<uint64_t>(w.until > offset ? w.until - offset : uint64_t{0}, playDur);
                rebuilt.append(w.text);
                wkept.push_back(std::move(w));
            }
            if (wkept.empty()) continue;
            c.words = std::move(wkept);
            c.text = std::move(rebuilt);
        }
        c.at = (c.at > offset) ? (c.at - offset) : uint64_t{0};
        c.until = std::min<uint64_t>(lineEnd > offset ? lineEnd - offset : uint64_t{0}, playDur);
        kept.push_back(std::move(c));
    }
    lines = std::move(kept);
}

inline std::string formatMsTag(uint64_t ms, char openCh, char closeCh) {
    const unsigned long long mins = static_cast<unsigned long long>(ms / 60000ULL);
    const unsigned long long secs = static_cast<unsigned long long>((ms % 60000ULL) / 1000ULL);
    const unsigned long long rem = static_cast<unsigned long long>(ms % 1000ULL);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%c%02llu:%02llu.%03llu%c", openCh, mins, secs, rem, closeCh);
    return buf;
}

inline std::string serializeToEnhancedLrc(const std::vector<LyricLine>& lines) {
    std::string out;
    out.reserve(std::min<size_t>(lines.size() * 64, kMaxTotalOutputChars));
    auto appendClean = [&out](std::string_view sv) {
        if (isValidUtf8(sv)) {
            out.append(sv);
        } else {
            out.append(sanitizeUtf8(sv));
        }
    };
    for (const auto& ln : lines) {
        if (ln.text.empty()) continue;
        std::string head = formatMsTag(ln.at, '[', ']');
        out.append(head);
        if (!ln.words.empty()) {
            for (const auto& w : ln.words) {
                out.append(formatMsTag(w.at, '<', '>'));
                appendClean(w.text);
            }
            out.append(formatMsTag(ln.words.back().until, '<', '>'));
        } else {
            appendClean(ln.text);
        }
        out.push_back('\n');
        if (!ln.translation.empty() && ln.translation != ln.text) {
            out.append(head);
            appendClean(ln.translation);
            out.push_back('\n');
        }
    }
    return out;
}

} // namespace island::lyrics_parse
