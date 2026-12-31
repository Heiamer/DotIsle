#pragma once

#include "config_backup.h"
#include "pe_and_int_guard.h"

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

namespace island::ai_quota_parse {

inline constexpr size_t kMaxQuotaResponseBytes = 512 * 1024;
inline constexpr double kMaxQuotaMoney = 1e12;
inline constexpr int64_t kMaxQuotaTimestampSec = 4102444800LL; // 2100-01-01T00:00:00Z
inline constexpr uint64_t kMaxQuotaWindowMinutes = 5256000ULL; // 10 年（分钟）

// 严格检查外部 JSON 浮点数是否为合法无符号 64 位整数范围内的有限值（杜绝 float-cast-overflow UB）。
[[nodiscard]] inline std::optional<uint64_t> checkedDoubleToUint64(
    double v,
    uint64_t minVal = 0,
    uint64_t maxVal = std::numeric_limits<uint64_t>::max()) noexcept {
    constexpr double kExclusiveMaxU64 = 18446744073709551616.0; // 2^64（精确）
    if (!std::isfinite(v) || v < 0.0 || v >= kExclusiveMaxU64 || minVal > maxVal) {
        return std::nullopt;
    }
    const uint64_t u = static_cast<uint64_t>(v);
    if (u < minVal || u > maxVal) return std::nullopt;
    return u;
}

// 严格检查外部 JSON 浮点数是否为 [minVal, maxVal] 内的精确有限 int 整数。
[[nodiscard]] inline std::optional<int> checkedDoubleToInt(
    double v,
    int minVal = std::numeric_limits<int>::min(),
    int maxVal = std::numeric_limits<int>::max()) noexcept {
    if (!std::isfinite(v) || minVal > maxVal) return std::nullopt;
    if (v < static_cast<double>(minVal) || v > static_cast<double>(maxVal)) return std::nullopt;
    if (std::trunc(v) != v) return std::nullopt;
    return static_cast<int>(v);
}

// 严格校验守护进程发现文件中的 PID：必须为 [1, UINT32_MAX] 内的有限整数。
[[nodiscard]] inline std::optional<uint32_t> checkedDoubleToPid(double v) noexcept {
    if (!std::isfinite(v) || v < 1.0 || v > static_cast<double>(std::numeric_limits<uint32_t>::max())) {
        return std::nullopt;
    }
    if (std::trunc(v) != v) return std::nullopt;
    return static_cast<uint32_t>(v);
}

// 严格校验本地 TCP 端口号：必须为 [1, 65535] 内的有限整数。
[[nodiscard]] inline std::optional<uint16_t> checkedDoubleToTcpPort(double v) noexcept {
    if (!std::isfinite(v) || v < 1.0 || v > 65535.0) {
        return std::nullopt;
    }
    if (std::trunc(v) != v) return std::nullopt;
    return static_cast<uint16_t>(v);
}

struct ParsedMetric {
    std::string label;
    std::string value;
    int64_t resetAt = 0;
    uint64_t window = 0;
    double remaining = -1.0;
};

struct ParsedQuotaReading {
    std::string status;
    double fiveHour = -1.0;
    double weekly = -1.0;
    std::vector<ParsedMetric> metrics;
};

namespace detail {

inline bool isLeapYear(int y) noexcept {
    return (y % 4 == 0) && (y % 100 != 0 || y % 400 == 0);
}

inline int daysInMonth(int y, int m) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeapYear(y)) return 29;
    return kDays[m - 1];
}

inline int64_t daysFromCivil(int y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

inline std::optional<double> parseStrictDouble(std::string_view s) {
    if (s.empty() || s.size() > 64) return std::nullopt;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    if (s.empty()) return std::nullopt;
    // Reject hex floats like 0x1p2
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return std::nullopt;
    if (s.size() >= 3 && (s[0] == '+' || s[0] == '-') && s[1] == '0' && (s[2] == 'x' || s[2] == 'X')) {
        return std::nullopt;
    }
    std::string tmp(s);
    char* endPtr = nullptr;
    const double d = std::strtod(tmp.c_str(), &endPtr);
    if (endPtr != tmp.c_str() + tmp.size() || !std::isfinite(d)) return std::nullopt;
    return d;
}

inline std::optional<double> jsonNum(const backup::JsonValue::Object& obj, std::string_view key) {
    auto it = obj.find(std::string(key));
    if (it == obj.end()) return std::nullopt;
    if (it->second.isNumber()) {
        const double d = it->second.asNumber();
        return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
    }
    if (it->second.isString()) {
        return parseStrictDouble(it->second.asString());
    }
    return std::nullopt;
}

inline std::string jsonStr(const backup::JsonValue::Object& obj, std::string_view key) {
    auto it = obj.find(std::string(key));
    if (it != obj.end() && it->second.isString()) {
        return it->second.asString();
    }
    return {};
}

inline std::string formatMoneyUtf8(double amount, std::string_view currency) {
    if (!std::isfinite(amount)) return {};
    const double clamped = std::clamp(amount, -kMaxQuotaMoney, kMaxQuotaMoney);
    char buf[96]{};
    if (currency == "USD") {
        std::snprintf(buf, sizeof(buf), "$%.2f", clamped);
        return buf;
    }
    if (currency == "CNY") {
        std::snprintf(buf, sizeof(buf), "\xC2\xA5%.2f", clamped);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.2f", clamped);
    std::string out(buf);
    if (!currency.empty() && currency.size() <= 12) {
        out.push_back(' ');
        out.append(currency);
    }
    return out;
}

inline std::string formatPercentLeftUtf8(double left) {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.1f%%", std::clamp(left, 0.0, 100.0));
    return buf;
}

} // namespace detail

inline std::string formatMoneyUtf8(double amount, std::string_view currency) {
    return detail::formatMoneyUtf8(amount, currency);
}

inline std::optional<int64_t> parseQuotaTimestampSecFromNumber(double d) noexcept {
    if (!std::isfinite(d) || d <= 0.0 || d > 9e15) return std::nullopt;
    const int64_t n = static_cast<int64_t>(d);
    const int64_t sec = (n >= 100000000000LL) ? (n / 1000) : n;
    if (sec <= 0 || sec > kMaxQuotaTimestampSec) return std::nullopt;
    return sec;
}

inline std::optional<int64_t> parseQuotaTimestampSecFromString(std::string_view s) noexcept {
    if (s.empty() || s.size() > 64) return std::nullopt;
    if (s.size() >= 19 && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ') &&
        s[13] == ':' && s[16] == ':') {
        int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
        auto parseInt = [](std::string_view sv, int& out) noexcept {
            if (sv.empty()) return false;
            auto res = std::from_chars(sv.data(), sv.data() + sv.size(), out);
            return res.ec == std::errc{} && res.ptr == sv.data() + sv.size();
        };
        if (parseInt(s.substr(0, 4), y) && parseInt(s.substr(5, 2), mo) &&
            parseInt(s.substr(8, 2), d) && parseInt(s.substr(11, 2), h) &&
            parseInt(s.substr(14, 2), mi) && parseInt(s.substr(17, 2), sc)) {
            if (y >= 1970 && y <= 2099 && mo >= 1 && mo <= 12 &&
                d >= 1 && d <= detail::daysInMonth(y, mo) &&
                h >= 0 && h <= 23 && mi >= 0 && mi <= 59 && sc >= 0 && sc <= 59) {
                const int64_t days = detail::daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d));
                const int64_t ts = days * 86400LL + h * 3600LL + mi * 60LL + sc;
                if (ts > 0 && ts <= kMaxQuotaTimestampSec) return ts;
            }
        }
        return std::nullopt;
    }
    int64_t n = 0;
    const auto res = std::from_chars(s.data(), s.data() + s.size(), n);
    if (res.ec == std::errc{} && res.ptr == s.data() + s.size() && n > 0) {
        const int64_t sec = (n >= 100000000000LL) ? (n / 1000) : n;
        if (sec > 0 && sec <= kMaxQuotaTimestampSec) return sec;
    }
    return std::nullopt;
}

inline std::optional<int64_t> parseQuotaTimestampSec(const backup::JsonValue& v) {
    if (v.isNumber()) {
        return parseQuotaTimestampSecFromNumber(v.asNumber());
    }
    if (v.isString()) {
        return parseQuotaTimestampSecFromString(v.asString());
    }
    return std::nullopt;
}

inline std::optional<ParsedQuotaReading> parseCodexLimitsJson(
    std::string_view rawJson,
    int64_t sampledAt,
    int64_t nowSec) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& limits = doc.asObject();
    const std::string lid = detail::jsonStr(limits, "limit_id");
    if (!lid.empty() && lid != "codex") return std::nullopt;

    ParsedQuotaReading out;
    out.status = "empty";
    for (const char* key : {"primary", "secondary"}) {
        auto it = limits.find(key);
        if (it == limits.end() || !it->second.isObject()) continue;
        const auto& w = it->second.asObject();
        auto used = detail::jsonNum(w, "used_percent");
        if (!used) used = detail::jsonNum(w, "usedPercent");
        auto mins = detail::jsonNum(w, "window_minutes");
        if (!mins) mins = detail::jsonNum(w, "windowDurationMins");

        int64_t resetAt = 0;
        if (auto rIt = w.find("resets_at"); rIt != w.end()) {
            if (auto ts = parseQuotaTimestampSec(rIt->second)) resetAt = *ts;
        }
        if (resetAt == 0) {
            if (auto rIt2 = w.find("resetsAt"); rIt2 != w.end()) {
                if (auto ts = parseQuotaTimestampSec(rIt2->second)) resetAt = *ts;
            }
        }
        if (resetAt == 0) {
            if (auto ra = detail::jsonNum(w, "reset_after_seconds");
                ra && *ra >= 0.0 && *ra < 31536000.0 && sampledAt >= 0 &&
                sampledAt <= kMaxQuotaTimestampSec - static_cast<int64_t>(*ra)) {
                resetAt = sampledAt + static_cast<int64_t>(*ra);
            }
        }
        if (resetAt > 0 && resetAt <= nowSec) continue;
        if (used && mins && *mins >= 1.0 && *mins <= 525600.0) {
            const double left = 100.0 - std::clamp(*used, 0.0, 100.0);
            const uint64_t wm = static_cast<uint64_t>(*mins);
            std::string label = (wm == 300) ? "5h" : (wm == 10080 ? "weekly" : (std::to_string(wm) + "m"));
            out.metrics.push_back({std::move(label), detail::formatPercentLeftUtf8(left), resetAt, wm, left});
            if (wm == 300 && (out.fiveHour < 0.0 || left < out.fiveHour)) out.fiveHour = left;
            if (wm == 10080 && (out.weekly < 0.0 || left < out.weekly)) out.weekly = left;
        }
    }
    if (!out.metrics.empty()) out.status = "ok";
    return out;
}

inline std::optional<ParsedQuotaReading> parseDeepSeekBalanceJson(std::string_view rawJson) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& root = doc.asObject();
    auto it = root.find("balance_infos");
    if (it == root.end() || !it->second.isArray()) return std::nullopt;

    ParsedQuotaReading out;
    size_t count = 0;
    for (const auto& item : it->second.asArray()) {
        if (++count > 32) break;
        if (!item.isObject()) continue;
        const auto& obj = item.asObject();
        const std::string cur = detail::jsonStr(obj, "currency");
        if (auto v = detail::jsonNum(obj, "total_balance"); v && *v >= 0.0 && *v <= kMaxQuotaMoney) {
            out.metrics.push_back({"total_balance", detail::formatMoneyUtf8(*v, cur), 0, 0, -1.0});
        }
        if (auto v = detail::jsonNum(obj, "granted_balance"); v && *v >= 0.0 && *v <= kMaxQuotaMoney) {
            out.metrics.push_back({"granted_balance", detail::formatMoneyUtf8(*v, cur), 0, 0, -1.0});
        }
        if (auto v = detail::jsonNum(obj, "topped_up_balance"); v && *v >= 0.0 && *v <= kMaxQuotaMoney) {
            out.metrics.push_back({"topped_up_balance", detail::formatMoneyUtf8(*v, cur), 0, 0, -1.0});
        }
    }
    if (out.metrics.empty()) return std::nullopt;
    out.status = "ok";
    return out;
}

inline std::optional<ParsedQuotaReading> parseOpenRouterCreditsJson(std::string_view rawJson) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& root = doc.asObject();
    auto it = root.find("data");
    if (it == root.end() || !it->second.isObject()) return std::nullopt;
    const auto& data = it->second.asObject();
    auto total = detail::jsonNum(data, "total_credits");
    auto usage = detail::jsonNum(data, "total_usage");
    if (!total || !usage || *total < 0.0 || *usage < 0.0 ||
        *total > kMaxQuotaMoney || *usage > kMaxQuotaMoney) {
        return std::nullopt;
    }
    ParsedQuotaReading out;
    out.status = "ok";
    out.metrics.push_back({"balance", detail::formatMoneyUtf8(std::max(0.0, *total - *usage), "USD"), 0, 0, -1.0});
    return out;
}

inline std::optional<ParsedQuotaReading> parseKimiBalanceJson(std::string_view rawJson) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& root = doc.asObject();
    auto it = root.find("data");
    if (it == root.end() || !it->second.isObject()) return std::nullopt;
    const auto& data = it->second.asObject();
    ParsedQuotaReading out;
    if (auto v = detail::jsonNum(data, "available_balance"); v && *v >= 0.0 && *v <= kMaxQuotaMoney) {
        out.metrics.push_back({"available_balance", detail::formatMoneyUtf8(*v, "CNY"), 0, 0, -1.0});
    }
    if (auto v = detail::jsonNum(data, "voucher_balance"); v && *v >= 0.0 && *v <= kMaxQuotaMoney) {
        out.metrics.push_back({"voucher_balance", detail::formatMoneyUtf8(*v, "CNY"), 0, 0, -1.0});
    }
    if (out.metrics.empty()) return std::nullopt;
    out.status = "ok";
    return out;
}

inline std::optional<ParsedQuotaReading> parseRelayBillingJson(
    std::string_view subJson,
    std::string_view usageJson) {
    if (subJson.empty() || usageJson.empty() ||
        subJson.size() > kMaxQuotaResponseBytes || usageJson.size() > kMaxQuotaResponseBytes) {
        return std::nullopt;
    }
    backup::JsonValue sd;
    backup::JsonValue ud;
    if (!backup::parseJsonStrict(subJson, sd, nullptr) || !sd.isObject() ||
        !backup::parseJsonStrict(usageJson, ud, nullptr) || !ud.isObject()) {
        return std::nullopt;
    }
    auto limit = detail::jsonNum(sd.asObject(), "hard_limit_usd");
    auto usedCents = detail::jsonNum(ud.asObject(), "total_usage");
    if (!limit || !usedCents || *limit < 0.0 || *usedCents < 0.0 ||
        *limit > kMaxQuotaMoney || *usedCents > kMaxQuotaMoney * 100.0) {
        return std::nullopt;
    }
    ParsedQuotaReading out;
    out.status = "ok";
    const double left = std::max(0.0, *limit - (*usedCents / 100.0));
    out.metrics.push_back({"relay_balance", detail::formatMoneyUtf8(left, "USD"), 0, 0, -1.0});
    return out;
}

} // namespace island::ai_quota_parse
