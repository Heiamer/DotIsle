#include "cc/calendar_sync_model.h"
#include "cc/i18n.h"
#include "cc/appearance_model.h"

#include <algorithm>
#include <cctype>
#include <cmath>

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

} // namespace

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
