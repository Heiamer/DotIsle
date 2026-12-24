#pragma once

#include "online_lyrics_parse.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace island::apple_ttml {

namespace detail {

inline std::optional<double> parseStrictNonNegDouble(std::string_view s) {
    if (s.empty() || s.size() > 64) return std::nullopt;
    const unsigned char first = static_cast<unsigned char>(s.front());
    const bool startsNum = (first >= '0' && first <= '9') || first == '.';
    const bool startsPlusNum =
        first == '+' && s.size() > 1 &&
        ((s[1] >= '0' && s[1] <= '9') || s[1] == '.');
    if (!startsNum && !startsPlusNum) return std::nullopt;
    // Reject hexadecimal floating-point literals (e.g. "0x1p2").
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return std::nullopt;
    if (s.size() >= 3 && s[0] == '+' && s[1] == '0' && (s[2] == 'x' || s[2] == 'X')) return std::nullopt;

    std::string tmp(s);
    char* endPtr = nullptr;
    const double v = std::strtod(tmp.c_str(), &endPtr);
    if (endPtr != tmp.c_str() + tmp.size() || !std::isfinite(v) || v < 0.0) {
        return std::nullopt;
    }
    return v;
}

inline std::optional<uint16_t> parseHex4(std::string_view s, size_t offset) {
    if (offset + 4 > s.size()) return std::nullopt;
    uint16_t code = 0;
    for (size_t k = 0; k < 4; ++k) {
        const char h = s[offset + k];
        uint16_t nibble = 0;
        if (h >= '0' && h <= '9') {
            nibble = static_cast<uint16_t>(h - '0');
        } else if (h >= 'a' && h <= 'f') {
            nibble = static_cast<uint16_t>(h - 'a' + 10);
        } else if (h >= 'A' && h <= 'F') {
            nibble = static_cast<uint16_t>(h - 'A' + 10);
        } else {
            return std::nullopt;
        }
        code = static_cast<uint16_t>((code << 4) | nibble);
    }
    return code;
}

inline void appendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        cp = 0xFFFDu;
    }
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

} // namespace detail

inline std::optional<uint64_t> parseTtmlTimeMs(std::string_view s) {
    using island::lyrics_parse::kMaxLyricTimestampMs;
    using island::lyrics_parse::safeDoubleToU64;

    auto isXmlSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && isXmlSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isXmlSpace(s.back())) s.remove_suffix(1);
    if (s.empty()) return std::nullopt;

    const double maxMs = static_cast<double>(kMaxLyricTimestampMs);
    // Match "ms" before "s" so the trailing 's' in "ms" is not consumed as seconds.
    double unitMs = 0.0;
    if (s.ends_with("ms")) {
        s.remove_suffix(2);
        unitMs = 1.0;
    } else if (s.ends_with('s')) {
        s.remove_suffix(1);
        unitMs = 1000.0;
    } else if (s.ends_with('m')) {
        s.remove_suffix(1);
        unitMs = 60000.0;
    } else if (s.ends_with('h')) {
        s.remove_suffix(1);
        unitMs = 3600000.0;
    }
    if (unitMs > 0.0) {
        const auto v = detail::parseStrictNonNegDouble(s);
        if (!v) return std::nullopt;
        return safeDoubleToU64(std::round(*v * unitMs), maxMs);
    }

    double total = 0.0;
    size_t parts = 0;
    while (true) {
        if (parts >= 4) return std::nullopt;
        const auto colon = s.find(':');
        const std::string_view seg = (colon == std::string_view::npos) ? s : s.substr(0, colon);
        const auto v = detail::parseStrictNonNegDouble(seg);
        if (!v) return std::nullopt;
        total = total * 60.0 + *v;
        if (!std::isfinite(total) || total > maxMs) return std::nullopt;
        ++parts;
        if (colon == std::string_view::npos) break;
        s.remove_prefix(colon + 1);
        if (s.empty()) return std::nullopt;
    }
    return safeDoubleToU64(std::round(total * 1000.0), maxMs);
}

inline std::string unescapeXml(std::string s) {
    auto rep = [&](std::string_view a, std::string_view b) {
        size_t p = 0;
        while ((p = s.find(a, p)) != std::string::npos) {
            s.replace(p, a.size(), b);
            p += b.size();
        }
    };
    rep("&quot;", "\"");
    rep("&apos;", "'");
    rep("&lt;", "<");
    rep("&gt;", ">");
    rep("&amp;", "&");
    return s;
}

inline std::string jsonUnescapeField(std::string_view json, std::string_view key) {
    std::string needle = "\"";
    needle.append(key);
    needle.append("\"");
    auto pos = json.find(needle);
    if (pos == std::string_view::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string_view::npos) return {};
    ++pos;

    std::string out;
    for (size_t i = pos; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"') break;
        if (c == '\\') {
            if (i + 1 >= json.size()) break;
            const char n = json[++i];
            if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else if (n == 't') out.push_back('\t');
            else if (n == 'b') out.push_back('\b');
            else if (n == 'f') out.push_back('\f');
            else if (n == '"' || n == '\\' || n == '/') out.push_back(n);
            else if (n == 'u') {
                const auto hi = detail::parseHex4(json, i + 1);
                if (!hi) {
                    // Maximal-subpart-style recovery: replace the invalid \u sequence with one
                    // U+FFFD and consume only through 'u' (loop ++i moves past 'u'). Following
                    // characters (digits, letters, closing quote, or next backslash) are
                    // reprocessed normally, so no recoverable text or delimiter is swallowed.
                    detail::appendUtf8Codepoint(out, 0xFFFDu);
                    continue;
                }
                i += 4;
                if (*hi >= 0xD800u && *hi <= 0xDBFFu) {
                    if (i + 6 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u') {
                        const auto lo = detail::parseHex4(json, i + 3);
                        if (lo && *lo >= 0xDC00u && *lo <= 0xDFFFu) {
                            const uint32_t cp =
                                0x10000u +
                                ((static_cast<uint32_t>(*hi - 0xD800u) << 10) |
                                 static_cast<uint32_t>(*lo - 0xDC00u));
                            detail::appendUtf8Codepoint(out, cp);
                            i += 6;
                            continue;
                        }
                    }
                    // Unpaired high surrogate -> U+FFFD
                    detail::appendUtf8Codepoint(out, 0xFFFDu);
                } else if (*hi >= 0xDC00u && *hi <= 0xDFFFu) {
                    // Unpaired low surrogate -> U+FFFD
                    detail::appendUtf8Codepoint(out, 0xFFFDu);
                } else {
                    detail::appendUtf8Codepoint(out, *hi);
                }
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline std::string xmlAttr(std::string_view tag, std::string_view name) {
    std::string needle = " ";
    needle.append(name);
    needle.append("=\"");
    auto p = tag.find(needle);
    if (p == std::string_view::npos) return {};
    p += needle.size();
    const auto e = tag.find('"', p);
    return (e == std::string_view::npos) ? std::string{} : std::string(tag.substr(p, e - p));
}

inline std::string formatLrcStamp(uint64_t ms, char openCh, char closeCh) {
    const unsigned long long m = static_cast<unsigned long long>(ms / 60000ULL);
    const unsigned long long s = static_cast<unsigned long long>((ms % 60000ULL) / 1000ULL);
    const unsigned long long r = static_cast<unsigned long long>(ms % 1000ULL);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%c%02llu:%02llu.%03llu%c", openCh, m, s, r, closeCh);
    return buf;
}

inline std::string parseAppleTtmlToLrc(std::string_view jsonBytes, double durationSeconds) {
    using island::lyrics_parse::kMaxLyricTimestampMs;
    using island::lyrics_parse::safeDoubleToU64;
    using island::lyrics_parse::sanitizeUtf8;
    using island::lyrics_parse::saturatingAddU64;
    using island::lyrics_parse::stripBomView;

    jsonBytes = stripBomView(jsonBytes);
    if (jsonUnescapeField(jsonBytes, "status") != "success") return {};
    std::string ttml = jsonUnescapeField(jsonBytes, "ttml");
    if (ttml.empty() || ttml.find("<tt") == std::string::npos) return {};
    const auto bodyPos = ttml.find("<body");
    if (bodyPos == std::string::npos) return {};
    const auto bodyEnd = ttml.find('>', bodyPos);
    if (bodyEnd == std::string::npos) return {};

    const std::string durAttr = xmlAttr(std::string_view(ttml).substr(bodyPos, bodyEnd - bodyPos), "dur");
    const auto durMs = parseTtmlTimeMs(durAttr);
    if (!durAttr.empty() && !durMs) return {};
    if (durationSeconds > 0.0) {
        const auto wantMs = safeDoubleToU64(
            std::round(durationSeconds * 1000.0),
            static_cast<double>(kMaxLyricTimestampMs));
        if (!wantMs) return {};
        if (durMs) {
            const uint64_t diff = (*durMs > *wantMs) ? (*durMs - *wantMs) : (*wantMs - *durMs);
            if (diff > 1000ULL) return {};
        }
    }

    std::string out;
    size_t cur = bodyEnd + 1;
    while (cur < ttml.size()) {
        const auto pOpen = ttml.find("<p", cur);
        if (pOpen == std::string::npos) break;
        const auto pTagEnd = ttml.find('>', pOpen);
        if (pTagEnd == std::string::npos) break;
        const auto pClose = ttml.find("</p>", pTagEnd);
        if (pClose == std::string::npos) break;
        cur = pClose + 4;

        const std::string_view pTag = std::string_view(ttml).substr(pOpen, pTagEnd - pOpen);
        const auto pBegin = parseTtmlTimeMs(xmlAttr(pTag, "begin"));
        const auto pEnd = parseTtmlTimeMs(xmlAttr(pTag, "end"));
        if (!pBegin) continue;

        const std::string_view inner = std::string_view(ttml).substr(pTagEnd + 1, pClose - pTagEnd - 1);
        std::string lineStr = formatLrcStamp(*pBegin, '[', ']');
        bool hasSpans = false;
        uint64_t lastEnd = pEnd.value_or(saturatingAddU64(*pBegin, 500ULL));
        size_t sc = 0;
        while (sc < inner.size()) {
            const auto sOpen = inner.find("<span", sc);
            if (sOpen == std::string_view::npos) break;
            const auto sTagEnd = inner.find('>', sOpen);
            if (sTagEnd == std::string_view::npos) break;
            const auto sClose = inner.find("</span>", sTagEnd);
            if (sClose == std::string_view::npos) break;
            sc = sClose + 7;

            const std::string_view sTag = inner.substr(sOpen, sTagEnd - sOpen);
            const auto sb = parseTtmlTimeMs(xmlAttr(sTag, "begin"));
            const auto se = parseTtmlTimeMs(xmlAttr(sTag, "end"));
            std::string word = sanitizeUtf8(unescapeXml(std::string(inner.substr(sTagEnd + 1, sClose - sTagEnd - 1))));
            if (sb && !word.empty()) {
                hasSpans = true;
                lineStr.append(formatLrcStamp(*sb, '<', '>'));
                lineStr.append(word);
                if (se) lastEnd = *se;
            }
        }
        if (hasSpans) {
            lineStr.append(formatLrcStamp(lastEnd, '<', '>'));
            lineStr.push_back('\n');
            out.append(lineStr);
        } else {
            std::string plain;
            bool inTag = false;
            for (char ch : inner) {
                if (ch == '<') inTag = true;
                else if (ch == '>') inTag = false;
                else if (!inTag) plain.push_back(ch);
            }
            plain = sanitizeUtf8(unescapeXml(std::move(plain)));
            while (!plain.empty() && (plain.front() == ' ' || plain.front() == '\t' || plain.front() == '\r' || plain.front() == '\n')) plain.erase(plain.begin());
            while (!plain.empty() && (plain.back() == ' ' || plain.back() == '\t' || plain.back() == '\r' || plain.back() == '\n')) plain.pop_back();
            if (!plain.empty()) {
                lineStr.append(plain);
                lineStr.push_back('\n');
                out.append(lineStr);
            }
        }
    }
    return out;
}

} // namespace island::apple_ttml
