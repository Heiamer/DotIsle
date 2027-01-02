#pragma once

#include "config_backup.h"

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

struct ParsedBridgeReading {
    std::string id;
    std::string provider;
    std::string name;
    std::string plan;
    std::string status;
    double fiveHour = -1.0;
    double weekly = -1.0;
    std::vector<ParsedMetric> metrics;
};

struct LoopbackBridgeUrlResult {
    bool ok = false;
    std::string normalizedUrl;
    std::string error;
};

/// 严格校验本机环回聚合桥接 URL（仅允许 http://127.0.0.1:<port>/... 或 http://localhost:<port>/...）。
/// 自动将 localhost 规范化为 127.0.0.1，拒绝公网/私网地址、用户信息段、非 HTTP 协议与控制字符。
inline LoopbackBridgeUrlResult validateLoopbackBridgeUrl(std::string_view rawUrl) {
    while (!rawUrl.empty() && (rawUrl.front() == ' ' || rawUrl.front() == '\t')) rawUrl.remove_prefix(1);
    while (!rawUrl.empty() && (rawUrl.back() == ' ' || rawUrl.back() == '\t')) rawUrl.remove_suffix(1);
    if (rawUrl.empty() || rawUrl.size() > 512) {
        return {false, {}, "invalid_length"};
    }
    for (unsigned char ch : rawUrl) {
        if (ch <= 0x20 || ch == 0x7f || ch == '\\') {
            return {false, {}, "invalid_chars"};
        }
    }
    constexpr std::string_view kHttpPrefix = "http://";
    if (rawUrl.size() <= kHttpPrefix.size()) {
        return {false, {}, "scheme_must_be_http"};
    }
    for (size_t i = 0; i < kHttpPrefix.size(); ++i) {
        const char c = (rawUrl[i] >= 'A' && rawUrl[i] <= 'Z') ? static_cast<char>(rawUrl[i] - 'A' + 'a') : rawUrl[i];
        if (c != kHttpPrefix[i]) {
            return {false, {}, "scheme_must_be_http"};
        }
    }
    const std::string_view rest = rawUrl.substr(kHttpPrefix.size());
    const size_t slashPos = rest.find('/');
    const size_t queryPos = rest.find('?');
    const size_t hashPos = rest.find('#');
    if (hashPos != std::string_view::npos) {
        return {false, {}, "fragment_not_allowed"};
    }
    const size_t authEnd = std::min(slashPos, queryPos);
    const std::string_view authority = (authEnd == std::string_view::npos) ? rest : rest.substr(0, authEnd);
    const std::string_view pathAndQuery = (authEnd == std::string_view::npos) ? std::string_view("/") : rest.substr(authEnd);
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
        return {false, {}, "userinfo_not_allowed"};
    }
    const size_t colonPos = authority.rfind(':');
    if (colonPos == std::string_view::npos || colonPos == 0 || colonPos + 1 >= authority.size()) {
        return {false, {}, "port_required"};
    }
    const std::string_view rawHost = authority.substr(0, colonPos);
    const std::string_view portStr = authority.substr(colonPos + 1);
    std::string hostLower;
    hostLower.reserve(rawHost.size());
    for (unsigned char ch : rawHost) {
        hostLower.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : static_cast<char>(ch));
    }
    if (hostLower != "127.0.0.1" && hostLower != "localhost") {
        return {false, {}, "non_loopback_host"};
    }
    int port = 0;
    const auto [ptr, ec] = std::from_chars(portStr.data(), portStr.data() + portStr.size(), port);
    if (ec != std::errc{} || ptr != portStr.data() + portStr.size() || port < 1 || port > 65535) {
        return {false, {}, "invalid_port"};
    }
    std::string normalized = "http://127.0.0.1:" + std::to_string(port);
    if (pathAndQuery.empty() || pathAndQuery.front() != '/') {
        normalized.push_back('/');
    }
    normalized.append(pathAndQuery);
    return {true, std::move(normalized), {}};
}

namespace detail {

inline std::string sanitizeProviderKey(std::string_view raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 48));
    for (unsigned char ch : raw) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') {
            out.push_back(static_cast<char>(ch));
        } else if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        }
        if (out.size() >= 48) break;
    }
    return out;
}

inline std::string normalizeBridgeProvider(std::string_view raw) {
    std::string key = sanitizeProviderKey(raw);
    if (key.starts_with("claude")) return "claude";
    if (key.starts_with("codex") || key == "openai-codex") return "codex";
    if (key.starts_with("cursor")) return "cursor";
    if (key.starts_with("antigravity")) return "antigravity";
    if (key.starts_with("gemini")) return "gemini";
    if (key.starts_with("copilot") || key == "github-copilot") return "copilot";
    if (key.starts_with("deepseek")) return "deepseek";
    if (key.starts_with("openrouter")) return "openrouter";
    if (key.starts_with("glm") || key == "zhipu" || key == "zai") return "glm-cn";
    if (key.starts_with("kimi") || key == "moonshot") return "kimi";
    if (key.starts_with("opencode")) return "opencode";
    return key;
}

inline bool isFiveHourWindowHint(std::string_view name, uint64_t windowMins) noexcept {
    if (windowMins >= 240 && windowMins <= 360) return true;
    std::string low;
    for (unsigned char ch : name) {
        low.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : static_cast<char>(ch));
    }
    return low.find("5h") != std::string::npos || low.find("5-hour") != std::string::npos ||
           low.find("session") != std::string::npos || low.find("five") != std::string::npos;
}

inline bool isWeeklyWindowHint(std::string_view name, uint64_t windowMins) noexcept {
    if (windowMins >= 8640 && windowMins <= 11520) return true;
    std::string low;
    for (unsigned char ch : name) {
        low.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : static_cast<char>(ch));
    }
    return low.find("week") != std::string::npos || low.find("7d") != std::string::npos ||
           low.find("7-day") != std::string::npos;
}

} // namespace detail

/// 解析智谱 GLM / Z.ai 配额监控 JSON（/api/monitor/usage/quota/limit）。
inline std::optional<ParsedQuotaReading> parseGlmQuotaJson(std::string_view rawJson, int64_t nowSec) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& root = doc.asObject();
    auto dataIt = root.find("data");
    if (dataIt == root.end() || !dataIt->second.isObject()) return std::nullopt;
    const auto& dataObj = dataIt->second.asObject();
    auto limitsIt = dataObj.find("limits");
    if (limitsIt == dataObj.end() || !limitsIt->second.isArray()) return std::nullopt;

    ParsedQuotaReading out;
    size_t count = 0;
    for (const auto& item : limitsIt->second.asArray()) {
        if (++count > 32) break;
        if (!item.isObject()) continue;
        const auto& lim = item.asObject();
        const std::string type = detail::jsonStr(lim, "type");
        auto pctUsed = detail::jsonNum(lim, "percentage");
        if (!pctUsed) {
            auto total = detail::jsonNum(lim, "usage");
            auto rem = detail::jsonNum(lim, "remaining");
            if (total && rem && *total > 0.0) {
                pctUsed = std::clamp((1.0 - (*rem / *total)) * 100.0, 0.0, 100.0);
            }
        }
        if (!pctUsed) continue;
        const double left = std::clamp(100.0 - *pctUsed, 0.0, 100.0);
        int64_t resetAt = 0;
        if (auto rt = lim.find("nextResetTime"); rt != lim.end()) {
            if (auto ts = parseQuotaTimestampSec(rt->second); ts && *ts > nowSec) {
                resetAt = *ts;
            }
        }
        const auto unitCode = detail::jsonNum(lim, "unit");
        const auto numberVal = detail::jsonNum(lim, "number");
        uint64_t windowMins = 0;
        std::string label = "额度";
        if (type == "TOKENS_LIMIT") {
            const int num = numberVal ? static_cast<int>(*numberVal) : 5;
            if (!unitCode || static_cast<int>(*unitCode) == 3) {
                windowMins = static_cast<uint64_t>(std::max(1, num)) * 60ULL;
                label = (windowMins == 300) ? "5 小时额度" : (std::to_string(num) + " 小时额度");
            } else if (static_cast<int>(*unitCode) == 4) {
                windowMins = static_cast<uint64_t>(std::max(1, num)) * 1440ULL;
                label = (num == 7) ? "每周额度" : (std::to_string(num) + " 天额度");
            } else {
                label = "Token 额度";
            }
        } else if (type == "TIME_LIMIT") {
            windowMins = 43200;
            label = "工具调用额度";
        } else if (!type.empty()) {
            label = type;
        }
        out.metrics.push_back({label, detail::formatPercentLeftUtf8(left), resetAt, windowMins, left});
        if (windowMins == 300 && (out.fiveHour < 0.0 || left < out.fiveHour)) out.fiveHour = left;
        if ((windowMins == 10080 || (type == "TOKENS_LIMIT" && out.weekly < 0.0 && windowMins != 300)) &&
            (out.weekly < 0.0 || left < out.weekly)) {
            out.weekly = left;
        }
    }
    if (out.metrics.empty()) return std::nullopt;
    out.status = "ok";
    return out;
}

/// 解析 Google Gemini CLI 配额响应（v1internal:retrieveUserQuota）。
inline std::optional<ParsedQuotaReading> parseGeminiQuotaJson(std::string_view rawJson, int64_t nowSec) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& root = doc.asObject();

    ParsedQuotaReading out;
    size_t count = 0;
    auto inspectBucket = [&](const backup::JsonValue::Object& bk) {
        if (++count > 32) return;
        std::string bid = detail::jsonStr(bk, "bucketId");
        if (bid.empty()) bid = detail::jsonStr(bk, "modelId");
        std::string display = detail::jsonStr(bk, "displayName");
        auto frac = detail::jsonNum(bk, "remainingFraction");
        if (!frac) {
            if (auto pct = detail::jsonNum(bk, "remainingPercent")) {
                frac = *pct / 100.0;
            }
        }
        if (!frac) return;
        const double left = std::clamp(*frac * 100.0, 0.0, 100.0);
        int64_t resetAt = 0;
        if (auto rt = bk.find("resetTime"); rt != bk.end()) {
            if (auto ts = parseQuotaTimestampSec(rt->second); ts && *ts > nowSec) resetAt = *ts;
        }
        std::string label = !display.empty() ? display : (!bid.empty() ? bid : "Gemini 额度");
        uint64_t windowMins = 1440;
        if (detail::isFiveHourWindowHint(bid, 0) || detail::isFiveHourWindowHint(display, 0)) {
            windowMins = 300;
            if (out.fiveHour < 0.0 || left < out.fiveHour) out.fiveHour = left;
        } else if (detail::isWeeklyWindowHint(bid, 0) || detail::isWeeklyWindowHint(display, 0)) {
            windowMins = 10080;
            if (out.weekly < 0.0 || left < out.weekly) out.weekly = left;
        } else {
            if (out.fiveHour < 0.0 || left < out.fiveHour) out.fiveHour = left;
        }
        out.metrics.push_back({std::move(label), detail::formatPercentLeftUtf8(left), resetAt, windowMins, left});
    };

    if (auto bIt = root.find("buckets"); bIt != root.end() && bIt->second.isArray()) {
        for (const auto& item : bIt->second.asArray()) {
            if (item.isObject()) inspectBucket(item.asObject());
        }
    }
    if (auto gIt = root.find("groups"); gIt != root.end() && gIt->second.isArray()) {
        for (const auto& grp : gIt->second.asArray()) {
            if (!grp.isObject()) continue;
            if (auto gbIt = grp.asObject().find("buckets"); gbIt != grp.asObject().end() && gbIt->second.isArray()) {
                for (const auto& item : gbIt->second.asArray()) {
                    if (item.isObject()) inspectBucket(item.asObject());
                }
            }
        }
    }
    if (out.metrics.empty()) return std::nullopt;
    out.status = "ok";
    return out;
}

/// 解析 GitHub Copilot 用户配额响应（/copilot_internal/user）。
inline std::optional<ParsedQuotaReading> parseCopilotQuotaJson(std::string_view rawJson, int64_t nowSec) {
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr) || !doc.isObject()) return std::nullopt;
    const auto& root = doc.asObject();

    int64_t resetAt = 0;
    for (const char* rk : {"quota_reset_date_utc", "quota_reset_date"}) {
        if (auto it = root.find(rk); it != root.end()) {
            if (auto ts = parseQuotaTimestampSec(it->second); ts && *ts > nowSec) {
                resetAt = *ts;
                break;
            }
            if (it->second.isString()) {
                const std::string& ds = it->second.asString();
                if (ds.size() == 10 && ds[4] == '-' && ds[7] == '-') {
                    if (auto ts = parseQuotaTimestampSecFromString(ds + "T00:00:00Z"); ts && *ts > nowSec) {
                        resetAt = *ts;
                        break;
                    }
                }
            }
        }
    }

    ParsedQuotaReading out;
    if (auto qsIt = root.find("quota_snapshots"); qsIt != root.end() && qsIt->second.isObject()) {
        const auto& qs = qsIt->second.asObject();
        for (const auto& [fieldKey, label] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"premium_interactions", "高级请求"},
                 {"chat", "对话额度"},
                 {"completions", "代码补全"},
             }) {
            auto it = qs.find(fieldKey);
            if (it == qs.end() || !it->second.isObject()) continue;
            const auto& snap = it->second.asObject();
            if (auto unlimIt = snap.find("unlimited"); unlimIt != snap.end() && unlimIt->second.isBool() && unlimIt->second.asBool()) {
                out.metrics.push_back({label, "无限制", resetAt, 43200, 100.0});
                continue;
            }
            auto pct = detail::jsonNum(snap, "percent_remaining");
            if (!pct) {
                auto ent = detail::jsonNum(snap, "entitlement");
                auto rem = detail::jsonNum(snap, "remaining");
                if (ent && rem && *ent > 0.0) {
                    pct = std::clamp((*rem / *ent) * 100.0, 0.0, 100.0);
                }
            }
            if (!pct) continue;
            const double left = std::clamp(*pct, 0.0, 100.0);
            out.metrics.push_back({label, detail::formatPercentLeftUtf8(left), resetAt, 43200, left});
            if (out.weekly < 0.0 || left < out.weekly) out.weekly = left;
            if (out.fiveHour < 0.0) out.fiveHour = left;
        }
    }
    if (out.metrics.empty()) return std::nullopt;
    out.status = "ok";
    return out;
}

/// 解析本机聚合服务或外部推送的标准多平台配额 JSON，兼容三种协议：
/// 1) 协议 A（/v1/limits 对象）：{"providers": {"<id>": {"displayName","plan","resources": {...}}}}
/// 2) 协议 B（数组窗口）：[{"provider":"...","usage":{"windows":[{"name","usedPercent","remainingPercent","resetAt"}]}}]
/// 3) 协议 C（单条简写对象）：{"provider":"...","name":"...","fiveHour":75,"weekly":90,"resetAt":...}
inline std::vector<ParsedBridgeReading> parseLocalBridgeLimitsJson(std::string_view rawJson, int64_t nowSec) {
    std::vector<ParsedBridgeReading> results;
    if (rawJson.empty() || rawJson.size() > kMaxQuotaResponseBytes) return results;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(rawJson, doc, nullptr)) return results;

    auto pushIfValid = [&](ParsedBridgeReading r) {
        if (r.provider.empty() || (r.metrics.empty() && r.fiveHour < 0.0 && r.weekly < 0.0)) return;
        if (r.id.empty()) r.id = "bridge-" + r.provider;
        if (r.name.empty()) r.name = r.provider;
        if (r.status.empty()) r.status = "ok";
        if (results.size() < 24) results.push_back(std::move(r));
    };

    // 协议 B：顶层数组 [{"provider": "...", "usage": {"windows": [...]}}]
    if (doc.isArray()) {
        for (const auto& elem : doc.asArray()) {
            if (!elem.isObject()) continue;
            const auto& obj = elem.asObject();
            const std::string rawProv = detail::jsonStr(obj, "provider");
            const std::string prov = detail::normalizeBridgeProvider(rawProv);
            if (prov.empty()) continue;
            if (auto errIt = obj.find("error"); errIt != obj.end() && errIt->second.isObject()) continue;
            auto usageIt = obj.find("usage");
            if (usageIt == obj.end() || !usageIt->second.isObject()) continue;
            const auto& usage = usageIt->second.asObject();

            ParsedBridgeReading r;
            r.provider = prov;
            r.id = "bridge-" + detail::sanitizeProviderKey(rawProv);
            r.name = detail::jsonStr(obj, "displayName");
            if (r.name.empty()) r.name = rawProv;
            r.plan = detail::jsonStr(usage, "plan");
            if (r.plan.empty()) r.plan = detail::jsonStr(usage, "loginMethod");

            if (auto wIt = usage.find("windows"); wIt != usage.end() && wIt->second.isArray()) {
                for (const auto& wVal : wIt->second.asArray()) {
                    if (!wVal.isObject()) continue;
                    const auto& w = wVal.asObject();
                    const std::string wName = detail::jsonStr(w, "name");
                    auto left = detail::jsonNum(w, "remainingPercent");
                    if (!left) {
                        if (auto used = detail::jsonNum(w, "usedPercent")) {
                            left = std::clamp(100.0 - *used, 0.0, 100.0);
                        }
                    }
                    if (!left) continue;
                    const double clamped = std::clamp(*left, 0.0, 100.0);
                    int64_t resetAt = 0;
                    for (const char* rk : {"resetAt", "resetsAt", "reset_at"}) {
                        if (auto rt = w.find(rk); rt != w.end()) {
                            if (auto ts = parseQuotaTimestampSec(rt->second); ts && *ts > nowSec) {
                                resetAt = *ts;
                                break;
                            }
                        }
                    }
                    uint64_t wm = 0;
                    if (auto ws = detail::jsonNum(w, "windowSeconds"); ws && *ws > 0.0) {
                        wm = static_cast<uint64_t>(*ws / 60.0);
                    } else if (auto wmin = detail::jsonNum(w, "windowMinutes"); wmin && *wmin > 0.0) {
                        wm = static_cast<uint64_t>(*wmin);
                    }
                    std::string label = wName.empty() ? "额度" : wName;
                    if (detail::isFiveHourWindowHint(label, wm)) {
                        if (wm == 0) wm = 300;
                        if (r.fiveHour < 0.0 || clamped < r.fiveHour) r.fiveHour = clamped;
                    } else if (detail::isWeeklyWindowHint(label, wm)) {
                        if (wm == 0) wm = 10080;
                        if (r.weekly < 0.0 || clamped < r.weekly) r.weekly = clamped;
                    }
                    r.metrics.push_back({std::move(label), detail::formatPercentLeftUtf8(clamped), resetAt, wm, clamped});
                }
            }
            pushIfValid(std::move(r));
        }
        return results;
    }

    if (!doc.isObject()) return results;
    const auto& root = doc.asObject();

    // 协议 A：{"providers": {"<key>": {"displayName","plan","resources": {...}}}}
    if (auto pIt = root.find("providers"); pIt != root.end() && pIt->second.isObject()) {
        for (const auto& [entryKey, entryVal] : pIt->second.asObject()) {
            if (!entryVal.isObject()) continue;
            const auto& pObj = entryVal.asObject();
            const std::string prov = detail::normalizeBridgeProvider(entryKey);
            if (prov.empty()) continue;

            ParsedBridgeReading r;
            r.provider = prov;
            r.id = "bridge-" + detail::sanitizeProviderKey(entryKey);
            r.name = detail::jsonStr(pObj, "displayName");
            if (r.name.empty()) r.name = entryKey;
            r.plan = detail::jsonStr(pObj, "plan");

            if (auto resIt = pObj.find("resources"); resIt != pObj.end() && resIt->second.isObject()) {
                for (const auto& [resKey, resVal] : resIt->second.asObject()) {
                    if (!resVal.isObject()) continue;
                    const auto& res = resVal.asObject();
                    const std::string kind = detail::jsonStr(res, "kind");
                    if (kind == "balance") {
                        if (auto avail = detail::jsonNum(res, "available")) {
                            const std::string unit = detail::jsonStr(res, "unit");
                            r.metrics.push_back({resKey.empty() ? "余额" : resKey,
                                                 detail::formatMoneyUtf8(*avail, unit.empty() ? "USD" : unit),
                                                 0, 0, -1.0});
                        }
                        continue;
                    }
                    std::optional<double> left;
                    if (auto util = detail::jsonNum(res, "utilization")) {
                        const double u = (*util <= 1.0 && *util >= 0.0) ? (*util * 100.0) : *util;
                        left = std::clamp(100.0 - u, 0.0, 100.0);
                    } else {
                        auto lim = detail::jsonNum(res, "limit");
                        auto rem = detail::jsonNum(res, "remaining");
                        if (lim && rem && *lim > 0.0) {
                            left = std::clamp((*rem / *lim) * 100.0, 0.0, 100.0);
                        }
                    }
                    if (!left) continue;
                    int64_t resetAt = 0;
                    for (const char* rk : {"resetsAt", "resetAt", "reset_at"}) {
                        if (auto rt = res.find(rk); rt != res.end()) {
                            if (auto ts = parseQuotaTimestampSec(rt->second); ts && *ts > nowSec) {
                                resetAt = *ts;
                                break;
                            }
                        }
                    }
                    uint64_t wm = 0;
                    if (auto ws = detail::jsonNum(res, "windowSeconds"); ws && *ws > 0.0) {
                        wm = static_cast<uint64_t>(*ws / 60.0);
                    }
                    std::string label = resKey.empty() ? "额度" : resKey;
                    if (detail::isFiveHourWindowHint(label, wm)) {
                        if (wm == 0) wm = 300;
                        if (r.fiveHour < 0.0 || *left < r.fiveHour) r.fiveHour = *left;
                    } else if (detail::isWeeklyWindowHint(label, wm)) {
                        if (wm == 0) wm = 10080;
                        if (r.weekly < 0.0 || *left < r.weekly) r.weekly = *left;
                    }
                    r.metrics.push_back({std::move(label), detail::formatPercentLeftUtf8(*left), resetAt, wm, *left});
                }
            }
            pushIfValid(std::move(r));
        }
        return results;
    }

    // 协议 C：单条简写推送 {"provider":"...","name":"...","fiveHour":72,"weekly":85,"resetAt":...}
    if (const std::string rawProv = detail::jsonStr(root, "provider"); !rawProv.empty()) {
        const std::string prov = detail::normalizeBridgeProvider(rawProv);
        if (!prov.empty()) {
            ParsedBridgeReading r;
            r.provider = prov;
            r.id = "bridge-" + detail::sanitizeProviderKey(rawProv);
            r.name = detail::jsonStr(root, "name");
            if (r.name.empty()) r.name = rawProv;
            r.plan = detail::jsonStr(root, "plan");

            int64_t resetAt = 0;
            for (const char* rk : {"resetAt", "resetsAt"}) {
                if (auto rt = root.find(rk); rt != root.end()) {
                    if (auto ts = parseQuotaTimestampSec(rt->second); ts && *ts > nowSec) {
                        resetAt = *ts;
                        break;
                    }
                }
            }
            if (auto fh = detail::jsonNum(root, "fiveHour"); fh && *fh >= 0.0 && *fh <= 100.0) {
                r.fiveHour = *fh;
                r.metrics.push_back({"5h", detail::formatPercentLeftUtf8(*fh), resetAt, 300, *fh});
            }
            if (auto wk = detail::jsonNum(root, "weekly"); wk && *wk >= 0.0 && *wk <= 100.0) {
                r.weekly = *wk;
                r.metrics.push_back({"weekly", detail::formatPercentLeftUtf8(*wk), resetAt, 10080, *wk});
            }
            if (auto mIt = root.find("metrics"); mIt != root.end() && mIt->second.isArray()) {
                for (const auto& mv : mIt->second.asArray()) {
                    if (!mv.isObject()) continue;
                    const auto& mo = mv.asObject();
                    const std::string lbl = detail::jsonStr(mo, "label");
                    std::string val = detail::jsonStr(mo, "value");
                    auto rem = detail::jsonNum(mo, "remaining");
                    int64_t mReset = resetAt;
                    if (auto rt = mo.find("resetAt"); rt != mo.end()) {
                        if (auto ts = parseQuotaTimestampSec(rt->second); ts && *ts > nowSec) mReset = *ts;
                    }
                    double remVal = (rem && *rem >= 0.0 && *rem <= 100.0) ? *rem : -1.0;
                    if (val.empty() && remVal >= 0.0) val = detail::formatPercentLeftUtf8(remVal);
                    if (!lbl.empty() && !val.empty()) {
                        r.metrics.push_back({lbl, std::move(val), mReset, 0, remVal});
                    }
                }
            }
            pushIfValid(std::move(r));
        }
    }
    return results;
}

} // namespace island::ai_quota_parse
