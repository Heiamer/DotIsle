#pragma once
// Pure C++23 AI quota SSRF IP validation, timestamp parsing, and Codex/Antigravity payload parsers.
// Zero Win32/WinRT dependencies; backed by include/json_util.h.

#include "json_util.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_quota_parser {

inline std::optional<uint32_t> parseDecimalDigitsW(std::wstring_view s) noexcept {
    if (s.empty() || s.size() > 10u) return std::nullopt;
    uint64_t val = 0;
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') return std::nullopt;
        val = val * 10u + static_cast<uint64_t>(c - L'0');
        if (val > 0xFFFFFFFFull) return std::nullopt;
    }
    return static_cast<uint32_t>(val);
}

inline bool isValidPortDigitsW(std::wstring_view portStr) noexcept {
    if (portStr.empty() || portStr.size() > 5u) return false;
    const auto p = parseDecimalDigitsW(portStr);
    return p.has_value() && *p >= 1u && *p <= 65535u;
}

inline bool parseCanonicalIpv4W(std::wstring_view host, std::array<uint8_t, 4>& out) noexcept {
    size_t start = 0;
    for (size_t part = 0; part < 4u; ++part) {
        const size_t dot = (part < 3u) ? host.find(L'.', start) : std::wstring_view::npos;
        if (part < 3u && dot == std::wstring_view::npos) return false;
        if (part == 3u && host.find(L'.', start) != std::wstring_view::npos) return false;
        const std::wstring_view seg =
            (dot == std::wstring_view::npos) ? host.substr(start) : host.substr(start, dot - start);
        if (seg.empty() || seg.size() > 3u) return false;
        if (seg.size() > 1u && seg[0] == L'0') return false;
        const auto num = parseDecimalDigitsW(seg);
        if (!num || *num > 255u) return false;
        out[part] = static_cast<uint8_t>(*num);
        start = dot + 1u;
    }
    return true;
}

inline bool isBlockedIpv4(const std::array<uint8_t, 4>& ip) noexcept {
    const uint8_t a = ip[0];
    const uint8_t b = ip[1];
    const uint8_t c = ip[2];
    if (a == 0u) return true;                                      // 0.0.0.0/8
    if (a == 10u) return true;                                     // 10.0.0.0/8 RFC1918
    if (a == 100u && (b & 0xC0u) == 64u) return true;              // 100.64.0.0/10 CGNAT
    if (a == 127u) return true;                                    // 127.0.0.0/8 loopback
    if (a == 169u && b == 254u) return true;                       // 169.254.0.0/16 link-local & cloud metadata
    if (a == 172u && b >= 16u && b <= 31u) return true;            // 172.16.0.0/12 RFC1918
    if (a == 192u && b == 0u && (c == 0u || c == 2u)) return true; // 192.0.0.0/24, 192.0.2.0/24
    if (a == 192u && b == 168u) return true;                       // 192.168.0.0/16 RFC1918
    if (a == 198u && (b == 18u || b == 19u)) return true;          // 198.18.0.0/15 benchmarking
    if (a == 198u && b == 51u && c == 100u) return true;           // 198.51.100.0/24 TEST-NET-2
    if (a == 203u && b == 0u && c == 113u) return true;            // 203.0.113.0/24 TEST-NET-3
    if (a >= 224u) return true;                                    // 224.0.0.0/4 multicast & 240.0.0.0/4 reserved
    return false;
}

inline bool parseIpv6BytesW(std::wstring_view host, std::array<uint8_t, 16>& out) {
    out.fill(0);
    if (host.empty() || host.size() > 64u) return false;
    if (host.find(L'%') != std::wstring_view::npos) return false;

    std::vector<uint16_t> head;
    std::vector<uint16_t> tail;
    bool seenDoubleColon = false;
    size_t i = 0;

    auto parseHexGroup = [&](std::wstring_view seg) noexcept -> std::optional<uint16_t> {
        if (seg.empty() || seg.size() > 4u) return std::nullopt;
        uint32_t v = 0;
        for (wchar_t ch : seg) {
            v <<= 4;
            if (ch >= L'0' && ch <= L'9')
                v |= static_cast<uint32_t>(ch - L'0');
            else if (ch >= L'a' && ch <= L'f')
                v |= static_cast<uint32_t>(ch - L'a' + 10);
            else if (ch >= L'A' && ch <= L'F')
                v |= static_cast<uint32_t>(ch - L'A' + 10);
            else
                return std::nullopt;
        }
        return static_cast<uint16_t>(v);
    };

    if (host.starts_with(L"::")) {
        seenDoubleColon = true;
        i = 2u;
    } else if (host.starts_with(L":")) {
        return false;
    }

    while (i < host.size()) {
        auto& target = seenDoubleColon ? tail : head;
        const size_t colon = host.find(L':', i);
        const std::wstring_view seg = (colon == std::wstring_view::npos) ? host.substr(i) : host.substr(i, colon - i);
        if (seg.find(L'.') != std::wstring_view::npos) {
            if (colon != std::wstring_view::npos) return false;
            std::array<uint8_t, 4> v4{};
            if (!parseCanonicalIpv4W(seg, v4)) return false;
            target.push_back(static_cast<uint16_t>((static_cast<uint16_t>(v4[0]) << 8) | v4[1]));
            target.push_back(static_cast<uint16_t>((static_cast<uint16_t>(v4[2]) << 8) | v4[3]));
            break;
        }
        const auto grp = parseHexGroup(seg);
        if (!grp) return false;
        target.push_back(*grp);
        if (colon == std::wstring_view::npos) break;
        if (colon + 1u < host.size() && host[colon + 1u] == L':') {
            if (seenDoubleColon) return false;
            seenDoubleColon = true;
            i = colon + 2u;
        } else {
            i = colon + 1u;
            if (i >= host.size()) return false;
        }
    }

    if (seenDoubleColon) {
        if (head.size() + tail.size() >= 8u) return false;
        const size_t zeros = 8u - head.size() - tail.size();
        size_t idx = 0;
        for (uint16_t g : head) {
            out[idx * 2u] = static_cast<uint8_t>(g >> 8);
            out[idx * 2u + 1u] = static_cast<uint8_t>(g & 0xFFu);
            ++idx;
        }
        idx += zeros;
        for (uint16_t g : tail) {
            out[idx * 2u] = static_cast<uint8_t>(g >> 8);
            out[idx * 2u + 1u] = static_cast<uint8_t>(g & 0xFFu);
            ++idx;
        }
    } else {
        if (head.size() != 8u) return false;
        for (size_t idx = 0; idx < 8u; ++idx) {
            out[idx * 2u] = static_cast<uint8_t>(head[idx] >> 8);
            out[idx * 2u + 1u] = static_cast<uint8_t>(head[idx] & 0xFFu);
        }
    }
    return true;
}

inline bool isBlockedIpv6(const std::array<uint8_t, 16>& ip) noexcept {
    bool allZero = true;
    for (uint8_t b : ip) {
        if (b != 0u) {
            allZero = false;
            break;
        }
    }
    if (allZero) return true; // :: unspecified

    bool isLoopback = true;
    for (size_t i = 0; i < 15u; ++i) {
        if (ip[i] != 0u) {
            isLoopback = false;
            break;
        }
    }
    if (isLoopback && ip[15] == 1u) return true; // ::1 loopback

    if ((ip[0] & 0xFEu) == 0xFCu) return true;                   // fc00::/7 unique local
    if (ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0x80u) return true; // fe80::/10 link-local
    if (ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0xC0u) return true; // fec0::/10 site-local
    if (ip[0] == 0xFFu) return true;                             // ff00::/8 multicast

    bool isV4Mapped = true;
    for (size_t i = 0; i < 10u; ++i) {
        if (ip[i] != 0u) {
            isV4Mapped = false;
            break;
        }
    }
    if (isV4Mapped && ip[10] == 0xFFu && ip[11] == 0xFFu) {
        return isBlockedIpv4({ip[12], ip[13], ip[14], ip[15]});
    }

    bool isV4Compat = true;
    for (size_t i = 0; i < 12u; ++i) {
        if (ip[i] != 0u) {
            isV4Compat = false;
            break;
        }
    }
    if (isV4Compat) {
        return isBlockedIpv4({ip[12], ip[13], ip[14], ip[15]});
    }

    if (ip[0] == 0x20u && ip[1] == 0x02u) {
        return isBlockedIpv4({ip[2], ip[3], ip[4], ip[5]});
    }
    return false;
}

inline int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2u) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2u ? static_cast<unsigned>(-3) : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

inline std::optional<int64_t> parseStampSecFromNumber(double d) noexcept {
    if (!std::isfinite(d) || d <= 0.0 || d > 9e15) return std::nullopt;
    const int64_t n = static_cast<int64_t>(d);
    if (n <= 0) return std::nullopt;
    return (n >= 100000000000LL) ? (n / 1000) : n;
}

inline std::optional<int64_t> parseStampSecFromAscii(std::string_view s) noexcept {
    if (s.empty()) return std::nullopt;
    auto parseFixed = [&](size_t pos, size_t len, int& out) noexcept -> bool {
        if (pos + len > s.size()) return false;
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            const char ch = s[pos + i];
            if (ch < '0' || ch > '9') return false;
            v = v * 10 + (ch - '0');
        }
        out = v;
        return true;
    };
    if (s.size() >= 19u && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ') && s[13] == ':' &&
        s[16] == ':') {
        int y = 0;
        int mo = 0;
        int d = 0;
        int h = 0;
        int mi = 0;
        int sc = 0;
        if (parseFixed(0, 4, y) && parseFixed(5, 2, mo) && parseFixed(8, 2, d) && parseFixed(11, 2, h) &&
            parseFixed(14, 2, mi) && parseFixed(17, 2, sc)) {
            if (y >= 1970 && y <= 9999 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31 && h >= 0 && h <= 23 && mi >= 0 &&
                mi <= 59 && sc >= 0 && sc <= 60) {
                const int64_t days = daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d));
                const int64_t t = days * 86400LL + static_cast<int64_t>(h) * 3600LL + static_cast<int64_t>(mi) * 60LL +
                                  static_cast<int64_t>(sc);
                if (t > 0) return t;
            }
        }
    }
    size_t pos = 0;
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t'))
        ++pos;
    if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return std::nullopt;
    uint64_t val = 0;
    size_t digits = 0;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
        if (digits >= 18u) return std::nullopt;
        val = val * 10u + static_cast<uint64_t>(s[pos] - '0');
        ++pos;
        ++digits;
    }
    if (val == 0u) return std::nullopt;
    const int64_t n = static_cast<int64_t>(val);
    return (n >= 100000000000LL) ? (n / 1000) : n;
}

inline std::optional<int64_t> parseStampSecFromWide(std::wstring_view ws) {
    std::string ascii;
    ascii.reserve(ws.size());
    for (wchar_t ch : ws) {
        if (ch < 0 || ch > 0x7F) return std::nullopt;
        ascii.push_back(static_cast<char>(ch));
    }
    return parseStampSecFromAscii(ascii);
}

inline std::wstring utf8ToWideSimple(std::string_view s) {
    std::wstring out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c0 = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0xFFFDu;
        size_t adv = 1;
        if (c0 < 0x80u) {
            cp = c0;
            adv = 1;
        } else if ((c0 & 0xE0u) == 0xC0u && i + 1u < s.size()) {
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1u]);
            if ((c1 & 0xC0u) == 0x80u) {
                cp = ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
                adv = 2;
            }
        } else if ((c0 & 0xF0u) == 0xE0u && i + 2u < s.size()) {
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1u]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2u]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
                cp = ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
                adv = 3;
            }
        } else if ((c0 & 0xF8u) == 0xF0u && i + 3u < s.size()) {
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1u]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2u]);
            const unsigned char c3 = static_cast<unsigned char>(s[i + 3u]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
                cp = ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
                adv = 4;
            }
        }
        i += adv;
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                out.push_back(static_cast<wchar_t>(cp));
            } else if (cp <= 0x10FFFFu) {
                const uint32_t u = cp - 0x10000u;
                out.push_back(static_cast<wchar_t>(0xD800u + (u >> 10)));
                out.push_back(static_cast<wchar_t>(0xDC00u + (u & 0x3FFu)));
            }
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

inline std::wstring formatPercentLeft(double left) {
    const double clamped = std::clamp(left, 0.0, 100.0);
    const std::string numStr = std::format("{:.1f}%", clamped);
    std::wstring out = L"剩余 ";
    for (char c : numStr)
        out.push_back(static_cast<wchar_t>(c));
    return out;
}

struct QuotaMetric {
    std::wstring label;
    std::wstring value;
    int64_t resetAt = 0;
    uint64_t window = 0;
    double remaining = -1.0;
};

struct QuotaReading {
    std::wstring id;
    std::wstring provider;
    std::wstring name;
    std::wstring status;
    std::wstring plan;
    double fiveHour = -1.0;
    double weekly = -1.0;
    int64_t sampledAt = 0;
    std::vector<QuotaMetric> metrics;
};

namespace detail {

inline std::optional<double> jsonNum(const json_util::JsonValue& obj, std::string_view key) {
    const auto* v = obj.find(key);
    if (!v) return std::nullopt;
    if (v->isNumber()) {
        const double d = v->asNumber();
        return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
    }
    if (v->isString()) {
        try {
            const double d = std::stod(v->asString());
            return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
        } catch (...) {}
    }
    return std::nullopt;
}

inline std::wstring jsonWStr(const json_util::JsonValue& obj, std::string_view key) {
    const auto* v = obj.find(key);
    return (v && v->isString()) ? utf8ToWideSimple(v->asString()) : std::wstring{};
}

inline std::optional<int64_t> parseStampJson(const json_util::JsonValue* v) noexcept {
    if (!v) return std::nullopt;
    if (v->isNumber()) return parseStampSecFromNumber(v->asNumber());
    if (v->isString()) return parseStampSecFromAscii(v->asString());
    return std::nullopt;
}

} // namespace detail

inline std::optional<QuotaReading> parseCodexLimitsJson(std::string_view utf8Json, int64_t at, int64_t nowSec) {
    json_util::ParseOptions opts{};
    opts.stripBom = true;
    auto parsed = json_util::parseJson(utf8Json, opts);
    if (!parsed || !parsed->isObject()) return std::nullopt;
    const auto& limits = *parsed;

    const auto lid = detail::jsonWStr(limits, "limit_id");
    if (!lid.empty() && lid != L"codex") return std::nullopt;

    QuotaReading r;
    r.id = L"codex-local";
    r.provider = L"codex";
    r.name = L"Codex";
    r.sampledAt = at;
    r.status = L"暂无额度记录";

    for (const char* key : {"primary", "secondary"}) {
        const auto* wVal = limits.find(key);
        if (!wVal || !wVal->isObject()) continue;
        auto used = detail::jsonNum(*wVal, "used_percent");
        if (!used) used = detail::jsonNum(*wVal, "usedPercent");
        auto mins = detail::jsonNum(*wVal, "window_minutes");
        if (!mins) mins = detail::jsonNum(*wVal, "windowDurationMins");
        int64_t resetAt = 0;
        if (const auto* rv = wVal->find("resets_at"); rv) {
            if (auto ts = detail::parseStampJson(rv)) resetAt = *ts;
        } else if (const auto* rv2 = wVal->find("resetsAt"); rv2) {
            if (auto ts = detail::parseStampJson(rv2)) resetAt = *ts;
        } else if (auto ra = detail::jsonNum(*wVal, "reset_after_seconds"); ra && *ra >= 0.0 && *ra < 31536000.0) {
            resetAt = at + static_cast<int64_t>(*ra);
        }
        if (resetAt > 0 && resetAt <= nowSec) continue;
        if (used && mins && *mins > 0.0) {
            const double left = 100.0 - std::clamp(*used, 0.0, 100.0);
            const uint64_t wm = static_cast<uint64_t>(*mins);
            const std::wstring label =
                (wm == 300u) ? L"5 小时" : (wm == 10080u ? L"每周" : (std::to_wstring(wm) + L" 分钟"));
            r.metrics.push_back({label, formatPercentLeft(left), resetAt, wm, left});
            if (wm == 300u && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
            if (wm == 10080u && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
        }
    }
    if (!r.metrics.empty()) r.status = L"本机记录";
    return r;
}

inline bool parseAntigravityJsonText(std::string_view utf8Json, QuotaReading& r) {
    json_util::ParseOptions opts{};
    opts.stripBom = true;
    auto parsed = json_util::parseJson(utf8Json, opts);
    if (!parsed || !parsed->isObject()) return false;
    const auto& root = *parsed;

    const json_util::JsonValue* groupsArr = nullptr;
    if (const auto* rv = root.find("response"); rv && rv->isObject()) {
        if (const auto* gv = rv->find("groups"); gv && gv->isArray()) groupsArr = gv;
    }
    if (!groupsArr) {
        if (const auto* gv = root.find("groups"); gv && gv->isArray()) groupsArr = gv;
    }
    if (!groupsArr) {
        if (const auto* cv = root.find("command"); cv && cv->isObject()) {
            if (const auto* dv = cv->find("data"); dv && dv->isObject()) {
                if (const auto* gv = dv->find("groups"); gv && gv->isArray()) groupsArr = gv;
            }
        }
    }
    if (groupsArr) {
        for (const auto& gv : groupsArr->asArray()) {
            if (!gv.isObject()) continue;
            std::wstring gName = detail::jsonWStr(gv, "displayName");
            if (gName.empty()) gName = detail::jsonWStr(gv, "name");
            const auto* bv = gv.find("buckets");
            if (!bv || !bv->isArray()) continue;
            for (const auto& bk : bv->asArray()) {
                if (!bk.isObject()) continue;
                if (const auto* dis = bk.find("disabled"); dis && dis->isBool() && dis->asBool()) continue;
                auto frac = detail::jsonNum(bk, "remainingFraction");
                if (!frac) frac = detail::jsonNum(bk, "remaining_fraction");
                if (!frac || *frac < 0.0 || *frac > 1.0) continue;
                const double left = (*frac) * 100.0;
                std::wstring bid = detail::jsonWStr(bk, "bucketId");
                if (bid.empty()) bid = detail::jsonWStr(bk, "id");
                const std::wstring win = detail::jsonWStr(bk, "window");
                uint64_t wm = 0;
                std::wstring period = detail::jsonWStr(bk, "displayName");
                if (win == L"5h" || bid.ends_with(L"-5h")) {
                    period = L"5 小时";
                    wm = 300u;
                } else if (win == L"weekly" || win == L"7d" || bid.ends_with(L"-weekly")) {
                    period = L"每周";
                    wm = 10080u;
                } else if (win == L"daily" || win == L"1d" || bid.ends_with(L"-daily")) {
                    period = L"每日";
                    wm = 1440u;
                }
                if (period.empty()) period = bid.empty() ? L"额度" : bid;
                const std::wstring label = gName.empty() ? period : (gName + L" · " + period);
                int64_t reset = 0;
                if (auto ts = detail::parseStampJson(bk.find("resetTime")))
                    reset = *ts;
                else if (auto ts2 = detail::parseStampJson(bk.find("reset_time")))
                    reset = *ts2;
                r.metrics.push_back({label, formatPercentLeft(left), reset, wm, left});
                if (wm == 300u && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
                if (wm == 10080u && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
            }
        }
    }
    if (r.metrics.empty()) {
        if (const auto* usVal = root.find("userStatus"); usVal && usVal->isObject()) {
            if (const auto* cmVal = usVal->find("cascadeModelConfigData"); cmVal && cmVal->isObject()) {
                if (const auto* arrVal = cmVal->find("clientModelConfigs"); arrVal && arrVal->isArray()) {
                    for (const auto& m : arrVal->asArray()) {
                        if (!m.isObject()) continue;
                        const std::wstring label = detail::jsonWStr(m, "label");
                        const auto* qiVal = m.find("quotaInfo");
                        if (label.empty() || !qiVal || !qiVal->isObject()) continue;
                        const auto frac = detail::jsonNum(*qiVal, "remainingFraction");
                        if (!frac || *frac < 0.0 || *frac > 1.0) continue;
                        const double left = (*frac) * 100.0;
                        int64_t reset = 0;
                        if (auto ts = detail::parseStampJson(qiVal->find("resetTime"))) reset = *ts;
                        r.metrics.push_back({label, formatPercentLeft(left), reset, 0u, left});
                        if (r.fiveHour < 0.0 || left < r.fiveHour) r.fiveHour = left;
                    }
                }
            }
        }
    }
    return !r.metrics.empty();
}

} // namespace island::ai_quota_parser
