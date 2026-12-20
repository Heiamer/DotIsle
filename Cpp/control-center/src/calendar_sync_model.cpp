#include "cc/calendar_sync_model.h"
#include "cc/i18n.h"
#include "cc/appearance_model.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>

namespace dotisle::cc {
namespace {

bool readBool(const JsonValue& obj, std::string_view key, bool fallback) {
    if (const auto* v = obj.find(key); v && v->isBool()) return v->asBool();
    return fallback;
}

int readInt(const JsonValue& obj, std::string_view key, int fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber()) return static_cast<int>(std::lround(v->asNumber()));
    return fallback;
}

std::int64_t readInt64(const JsonValue& obj, std::string_view key, std::int64_t fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber())
        return static_cast<std::int64_t>(std::llround(v->asNumber()));
    return fallback;
}

std::string readStr(const JsonValue& obj, std::string_view key, std::string fallback = {}) {
    if (const auto* v = obj.find(key); v && v->isString()) return v->asString();
    return fallback;
}

std::string normalizeSourceType(std::string_view raw) {
    std::string lower;
    lower.reserve(raw.size());
    for (unsigned char c : raw)
        lower.push_back(static_cast<char>(std::tolower(c)));
    if (lower == "localicsfile" || lower == "local" || lower == "file") return "LocalIcsFile";
    if (lower == "caldav") return "CalDav";
    return "IcsUrl";
}

bool hasControlChars(std::string_view sv) noexcept {
    for (unsigned char c : sv) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

std::string asciiLower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool isValidPortDigits(std::string_view portStr) noexcept {
    if (portStr.empty() || portStr.size() > 5) return false;
    int port = 0;
    for (char c : portStr) {
        if (c < '0' || c > '9') return false;
        port = port * 10 + (c - '0');
    }
    return port >= 1 && port <= 65535;
}

bool parseCanonicalIpv4(std::string_view host, std::array<std::uint8_t, 4>& out) noexcept {
    int octetIdx = 0;
    std::size_t pos = 0;
    while (pos < host.size() && octetIdx < 4) {
        const std::size_t dot = host.find('.', pos);
        const std::string_view part = (dot == std::string_view::npos) ? host.substr(pos) : host.substr(pos, dot - pos);
        if (part.empty() || part.size() > 3) return false;
        if (part.size() > 1 && part[0] == '0') return false;
        int val = 0;
        for (char c : part) {
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        if (val > 255) return false;
        out[static_cast<std::size_t>(octetIdx++)] = static_cast<std::uint8_t>(val);
        if (dot == std::string_view::npos) {
            pos = host.size();
            break;
        }
        pos = dot + 1;
        if (pos == host.size()) return false;
    }
    return octetIdx == 4 && pos == host.size();
}

bool isBlockedIpv4(const std::array<std::uint8_t, 4>& b) noexcept {
    if (b[0] == 0) return true;
    if (b[0] == 10) return true;
    if (b[0] == 100 && b[1] >= 64 && b[1] <= 127) return true;
    if (b[0] == 127) return true;
    if (b[0] == 169 && b[1] == 254) return true;
    if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return true;
    if (b[0] == 192 && b[1] == 168) return true;
    if (b[0] >= 224) return true;
    return false;
}

bool isAllNumericHostLabels(std::string_view host) noexcept {
    if (host.empty()) return false;
    std::size_t pos = 0;
    while (pos < host.size()) {
        const std::size_t dot = host.find('.', pos);
        const std::string_view part = (dot == std::string_view::npos) ? host.substr(pos) : host.substr(pos, dot - pos);
        if (part.empty()) return false;
        if (part.size() > 2 && part[0] == '0' && (part[1] == 'x' || part[1] == 'X')) {
            for (std::size_t i = 2; i < part.size(); ++i) {
                if (!std::isxdigit(static_cast<unsigned char>(part[i]))) return false;
            }
        } else {
            for (char c : part) {
                if (c < '0' || c > '9') return false;
            }
        }
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    return true;
}

bool isBlockedSsrfHost(std::string_view rawHost, bool isIpv6Bracketed) noexcept {
    std::string host = asciiLower(rawHost);
    while (!host.empty() && host.back() == '.') {
        host.pop_back();
    }
    if (host.empty()) return true;

    if (isIpv6Bracketed) {
        // Block loopback (::1), unspecified (::), link-local (fe80::), ULA (fc00::/fd00::), and v4-mapped private
        if (host == "::1" || host == "::" || host.starts_with("fe80:") || host.starts_with("fc") ||
            host.starts_with("fd") || host.starts_with("::ffff:")) {
            return true;
        }
        return false;
    }

    if (host == "localhost" || host.ends_with(".localhost")) return true;

    std::array<std::uint8_t, 4> v4{};
    if (parseCanonicalIpv4(host, v4)) {
        return isBlockedIpv4(v4);
    }
    if (isAllNumericHostLabels(host)) return true;
    return false;
}

} // namespace

bool isValidCalendarSourceUrl(std::string_view type, std::string_view rawUrl) noexcept {
    if (rawUrl.empty() || rawUrl.size() > 2048 || hasControlChars(rawUrl)) return false;

    const std::string normType = normalizeSourceType(type);
    if (normType == "IcsUrl" || normType == "CalDav") {
        bool isHttps = false;
        std::size_t prefixLen = 0;
        if (rawUrl.size() > 8 && asciiLower(rawUrl.substr(0, 8)) == "https://") {
            isHttps = true;
            prefixLen = 8;
        } else if (rawUrl.size() > 7 && asciiLower(rawUrl.substr(0, 7)) == "http://") {
            prefixLen = 7;
        } else {
            return false;
        }
        if (normType == "CalDav" && !isHttps) return false;

        for (char c : rawUrl) {
            if (c == ' ' || c == '\t') return false;
        }
        const std::string_view rest = rawUrl.substr(prefixLen);
        const std::size_t authEnd = rest.find_first_of("/?#");
        const std::string_view authority = (authEnd == std::string_view::npos) ? rest : rest.substr(0, authEnd);
        if (authority.empty() || authority.contains('\\')) return false;

        std::string_view hostPort = authority;
        if (const auto at = hostPort.rfind('@'); at != std::string_view::npos) {
            if (!isHttps) return false;
            hostPort = hostPort.substr(at + 1);
        }
        if (hostPort.empty()) return false;

        std::string_view host;
        bool isIpv6Bracketed = false;
        if (hostPort.front() == '[') {
            const std::size_t closeBracket = hostPort.find(']');
            if (closeBracket == std::string_view::npos) return false;
            host = hostPort.substr(1, closeBracket - 1);
            isIpv6Bracketed = true;
            if (closeBracket + 1 < hostPort.size()) {
                if (hostPort[closeBracket + 1] != ':') return false;
                if (!isValidPortDigits(hostPort.substr(closeBracket + 2))) return false;
            }
        } else {
            if (hostPort.contains('[') || hostPort.contains(']')) return false;
            if (const auto colon = hostPort.find(':'); colon != std::string_view::npos) {
                if (hostPort.substr(colon + 1).contains(':')) return false;
                if (!isValidPortDigits(hostPort.substr(colon + 1))) return false;
                host = hostPort.substr(0, colon);
            } else {
                host = hostPort;
            }
        }
        if (host.empty()) return false;
        return !isBlockedSsrfHost(host, isIpv6Bracketed);
    }

    // LocalIcsFile: must end with .ics (case-insensitive), no URL scheme, no UNC/device path, no ".." traversal.
    if (rawUrl.size() < 5) return false;
    if (asciiLower(rawUrl.substr(rawUrl.size() - 4)) != ".ics") return false;
    if (rawUrl.contains("://")) return false;
    if (rawUrl.starts_with("\\\\") || rawUrl.starts_with("//") || rawUrl.starts_with("\\\\?\\")) return false;

    for (std::size_t i = 0; i < rawUrl.size(); ++i) {
        if (rawUrl[i] == ':') {
            if (i != 1 || !std::isalpha(static_cast<unsigned char>(rawUrl[0]))) return false;
        }
    }

    std::size_t segStart = 0;
    for (std::size_t i = 0; i <= rawUrl.size(); ++i) {
        if (i == rawUrl.size() || rawUrl[i] == '/' || rawUrl[i] == '\\') {
            const std::string_view seg = rawUrl.substr(segStart, i - segStart);
            if (seg == "..") return false;
            segStart = i + 1;
        }
    }
    return true;
}

void CalendarSourceItem::clamp() {
    type = normalizeSourceType(type);
    colorHex = normalizeHexColor(colorHex, "#2563EB");
    refreshIntervalMinutes = std::clamp(refreshIntervalMinutes, 5, 1440);
    if (id.size() > 128) id.resize(128);
    if (name.size() > 128) name.resize(128);
    if (url.size() > 2048) url.resize(2048);
    if (username.size() > 128) username.resize(128);
    if (credentialRef.size() > 128) credentialRef.resize(128);
    if (lastError.size() > 256) lastError.resize(256);
    if (eventCount < 0) eventCount = 0;
    if (todoCount < 0) todoCount = 0;
}

JsonValue CalendarSourceItem::toConfigJson() const {
    CalendarSourceItem copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("id", copy.id);
    obj.set("name", copy.name);
    obj.set("type", copy.type);
    obj.set("url", copy.url);
    obj.set("enabled", copy.enabled);
    obj.set("colorHex", copy.colorHex);
    obj.set("refreshIntervalMinutes", copy.refreshIntervalMinutes);
    if (!copy.username.empty()) obj.set("username", copy.username);
    if (!copy.credentialRef.empty()) obj.set("credentialRef", copy.credentialRef);
    return obj;
}

CalendarSourceItem CalendarSourceItem::fromJson(const JsonValue& obj) {
    CalendarSourceItem item;
    if (!obj.isObject()) return item;
    item.id = readStr(obj, "id");
    item.name = readStr(obj, "name", item.id);
    item.type = normalizeSourceType(readStr(obj, "type", "IcsUrl"));
    item.url = readStr(obj, "url");
    item.enabled = readBool(obj, "enabled", true);
    item.colorHex = readStr(obj, "colorHex", "#2563EB");
    item.refreshIntervalMinutes = readInt(obj, "refreshIntervalMinutes", 30);
    item.username = readStr(obj, "username");
    item.credentialRef = readStr(obj, "credentialRef");
    item.lastSyncTime = readInt64(obj, "lastSyncTime", 0);
    item.lastError = readStr(obj, "lastError");
    item.eventCount = readInt(obj, "eventCount", 0);
    item.todoCount = readInt(obj, "todoCount", 0);
    item.clamp();
    return item;
}

void CalendarSyncSettings::clamp() {
    reminderLeadMinutes = std::clamp(reminderLeadMinutes, 1, 120);
    syncIntervalMinutes = std::clamp(syncIntervalMinutes, 5, 1440);
    if (sources.size() > 32) sources.resize(32);
    for (auto& s : sources)
        s.clamp();
}

JsonValue CalendarSyncSettings::toJson() const {
    CalendarSyncSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("reminderLeadMinutes", copy.reminderLeadMinutes);
    obj.set("syncIntervalMinutes", copy.syncIntervalMinutes);
    obj.set("todayOnly", copy.todayOnly);
    obj.set("showTodos", copy.showTodos);
    obj.set("oneClickJoinEnabled", copy.oneClickJoinEnabled);
    JsonValue arr = JsonValue::array();
    for (const auto& s : copy.sources) {
        arr.asArrayMut().push_back(s.toConfigJson());
    }
    obj.set("sources", std::move(arr));
    return obj;
}

CalendarSyncSettings CalendarSyncSettings::fromJson(const JsonValue& obj, const CalendarSyncSettings& fallback) {
    CalendarSyncSettings cfg = fallback;
    if (!obj.isObject()) {
        cfg.clamp();
        return cfg;
    }
    cfg.enabled = readBool(obj, "enabled", cfg.enabled);
    cfg.reminderLeadMinutes = readInt(obj, "reminderLeadMinutes", cfg.reminderLeadMinutes);
    cfg.syncIntervalMinutes = readInt(obj, "syncIntervalMinutes", cfg.syncIntervalMinutes);
    cfg.todayOnly = readBool(obj, "todayOnly", cfg.todayOnly);
    cfg.showTodos = readBool(obj, "showTodos", cfg.showTodos);
    cfg.oneClickJoinEnabled = readBool(obj, "oneClickJoinEnabled", cfg.oneClickJoinEnabled);
    if (const auto* arr = obj.find("sources"); arr && arr->isArray()) {
        cfg.sources.clear();
        for (const auto& el : arr->asArray()) {
            if (!el.isObject()) continue;
            CalendarSourceItem item = CalendarSourceItem::fromJson(el);
            if (!item.id.empty() && !item.url.empty()) {
                cfg.sources.push_back(std::move(item));
            }
        }
    }
    cfg.clamp();
    return cfg;
}

CalendarReminderSummary CalendarReminderSummary::fromJson(const JsonValue& obj) {
    CalendarReminderSummary r;
    if (!obj.isObject()) return r;
    r.uid = readStr(obj, "uid");
    r.occurrenceId = readStr(obj, "occurrenceId", r.uid);
    r.sourceId = readStr(obj, "sourceId");
    r.sourceName = readStr(obj, "sourceName");
    r.colorHex = normalizeHexColor(readStr(obj, "colorHex", "#2563EB"), "#2563EB");
    r.summary = readStr(obj, "summary");
    r.location = readStr(obj, "location");
    r.meetingUrl = readStr(obj, "meetingUrl");
    r.meetingPlatform = readStr(obj, "meetingPlatform");
    r.startUtcSec = readInt64(obj, "startUtcSec", 0);
    r.endUtcSec = readInt64(obj, "endUtcSec", 0);
    r.secondsUntilStart = std::max<std::int64_t>(0, readInt64(obj, "secondsUntilStart", 0));
    r.countdownText = readStr(obj, "countdownText", "00:00");
    r.timeRangeText = readStr(obj, "timeRangeText");
    return r;
}

CalendarEventSummary CalendarEventSummary::fromJson(const JsonValue& obj) {
    CalendarEventSummary e;
    if (!obj.isObject()) return e;
    e.uid = readStr(obj, "uid");
    e.occurrenceId = readStr(obj, "occurrenceId", e.uid);
    e.sourceId = readStr(obj, "sourceId");
    e.sourceName = readStr(obj, "sourceName");
    e.colorHex = normalizeHexColor(readStr(obj, "colorHex", "#2563EB"), "#2563EB");
    e.summary = readStr(obj, "summary");
    e.location = readStr(obj, "location");
    e.meetingUrl = readStr(obj, "meetingUrl");
    e.meetingPlatform = readStr(obj, "meetingPlatform");
    e.startUtcSec = readInt64(obj, "startUtcSec", 0);
    e.endUtcSec = readInt64(obj, "endUtcSec", 0);
    e.allDay = readBool(obj, "allDay", false);
    e.timeRangeText = readStr(obj, "timeRangeText");
    return e;
}

CalendarTodoSummary CalendarTodoSummary::fromJson(const JsonValue& obj) {
    CalendarTodoSummary t;
    if (!obj.isObject()) return t;
    t.uid = readStr(obj, "uid");
    t.sourceId = readStr(obj, "sourceId");
    t.sourceName = readStr(obj, "sourceName");
    t.summary = readStr(obj, "summary");
    t.status = readStr(obj, "status", "NEEDS-ACTION");
    t.dueUtcSec = readInt64(obj, "dueUtcSec", 0);
    t.hasDue = readBool(obj, "hasDue", false);
    t.completed = readBool(obj, "completed", false);
    t.priority = std::clamp(readInt(obj, "priority", 0), 0, 9);
    return t;
}

CalendarSyncLiveState CalendarSyncLiveState::fromJson(const JsonValue& obj) {
    CalendarSyncLiveState live;
    if (!obj.isObject()) return live;
    live.lastGlobalSyncTime = readInt64(obj, "lastGlobalSyncTime", 0);
    live.syncing = readBool(obj, "syncing", false);
    live.enabledSourceCount = std::max(0, readInt(obj, "enabledSourceCount", 0));
    live.totalEventCount = std::max(0, readInt(obj, "totalEventCount", 0));
    live.pendingTodoCount = std::max(0, readInt(obj, "pendingTodoCount", 0));
    if (const auto* rem = obj.find("activeReminder"); rem && rem->isObject()) {
        live.activeReminder = CalendarReminderSummary::fromJson(*rem);
    }
    if (const auto* arr = obj.find("sources"); arr && arr->isArray()) {
        for (const auto& el : arr->asArray()) {
            if (el.isObject()) live.sources.push_back(CalendarSourceItem::fromJson(el));
        }
    }
    if (const auto* arr = obj.find("upcomingEvents"); arr && arr->isArray()) {
        for (const auto& el : arr->asArray()) {
            if (el.isObject()) live.upcomingEvents.push_back(CalendarEventSummary::fromJson(el));
        }
    }
    if (const auto* arr = obj.find("pendingTodos"); arr && arr->isArray()) {
        for (const auto& el : arr->asArray()) {
            if (el.isObject()) live.pendingTodos.push_back(CalendarTodoSummary::fromJson(el));
        }
    }
    return live;
}

std::string calendarSourceTypeLabel(std::string_view type) {
    if (type == "CalDav") return "CalDAV";
    if (type == "LocalIcsFile") return i18n::tr("cc.calendar.type_local_ics", "本地 ICS");
    return i18n::tr("cc.calendar.type_ics_sub", "ICS 订阅");
}

std::string formatCalendarSyncSummary(const CalendarSyncLiveState& live, const CalendarSyncSettings& cfg) {
    if (!cfg.enabled) {
        return i18n::tr("cc.calendar.summary_disabled", "已关闭日历同步 · 不会拉取外部日程或弹出灵动岛会前倒计时");
    }
    int enabledCount = 0;
    for (const auto& s : cfg.sources) {
        if (s.enabled) ++enabledCount;
    }
    std::string out =
        i18n::tr("cc.calendar.summary_enabled_prefix", "已启用 ") + std::to_string(enabledCount) + "/" +
        std::to_string(cfg.sources.size()) + i18n::tr("cc.calendar.summary_sources_lead", " 个订阅源 · 提前 ") +
        std::to_string(cfg.reminderLeadMinutes) + i18n::tr("cc.calendar.summary_min_remind", " 分钟提醒 · ") +
        std::to_string(live.totalEventCount) + i18n::tr("cc.calendar.summary_events_unit", " 条近期日程");
    if (cfg.showTodos) {
        out +=
            " · " + std::to_string(live.pendingTodoCount) + i18n::tr("cc.calendar.summary_todos_unit", " 项未完成待办");
    }
    if (live.syncing) {
        out += i18n::tr("cc.calendar.summary_syncing", " · 同步中…");
    }
    return out;
}

std::string formatCalendarSourceMeta(const CalendarSourceItem& src) {
    std::string out = calendarSourceTypeLabel(src.type) + " · ";
    if (!src.lastError.empty()) {
        out += i18n::tr("cc.calendar.meta_error", "异常：") + src.lastError;
    } else if (!src.enabled) {
        out += i18n::tr("cc.calendar.meta_paused", "已暂停");
    } else {
        out += std::to_string(src.eventCount) + i18n::tr("cc.calendar.meta_events_mid", " 日程 / ") +
               std::to_string(src.todoCount) + i18n::tr("cc.calendar.meta_todos_unit", " 待办");
    }
    return out;
}

} // namespace dotisle::cc
