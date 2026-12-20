#pragma once

#include "cc/json.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

struct CalendarSourceItem {
    std::string id;
    std::string name;
    std::string type = "IcsUrl"; // "IcsUrl" | "LocalIcsFile" | "CalDav"
    std::string url;
    bool enabled = true;
    std::string colorHex = "#2563EB";
    int refreshIntervalMinutes = 30;
    std::string username;
    std::string credentialRef;

    // Runtime sync telemetry (populated from island-core IPC snapshot)
    std::int64_t lastSyncTime = 0;
    std::string lastError;
    int eventCount = 0;
    int todoCount = 0;

    void clamp();
    [[nodiscard]] JsonValue toConfigJson() const;
    static CalendarSourceItem fromJson(const JsonValue& obj);
    bool operator==(const CalendarSourceItem&) const = default;
};

struct CalendarSyncSettings {
    bool enabled = true;
    int reminderLeadMinutes = 10; // 1..120 (UI presets: 5 / 10 / 15 / 30)
    int syncIntervalMinutes = 30; // 5..1440 (UI presets: 15 / 30 / 60)
    bool todayOnly = false;
    bool showTodos = true;
    bool oneClickJoinEnabled = true;
    std::vector<CalendarSourceItem> sources{};

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static CalendarSyncSettings fromJson(const JsonValue& obj, const CalendarSyncSettings& fallback);
    static CalendarSyncSettings fromJson(const JsonValue& obj) { return fromJson(obj, CalendarSyncSettings{}); }
    bool operator==(const CalendarSyncSettings&) const = default;
};

struct CalendarReminderSummary {
    std::string uid;
    std::string occurrenceId;
    std::string sourceId;
    std::string sourceName;
    std::string colorHex = "#2563EB";
    std::string summary;
    std::string location;
    std::string meetingUrl;
    std::string meetingPlatform;
    std::int64_t startUtcSec = 0;
    std::int64_t endUtcSec = 0;
    std::int64_t secondsUntilStart = 0;
    std::string countdownText;
    std::string timeRangeText;

    static CalendarReminderSummary fromJson(const JsonValue& obj);
    bool operator==(const CalendarReminderSummary&) const = default;
};

struct CalendarEventSummary {
    std::string uid;
    std::string occurrenceId;
    std::string sourceId;
    std::string sourceName;
    std::string colorHex = "#2563EB";
    std::string summary;
    std::string location;
    std::string meetingUrl;
    std::string meetingPlatform;
    std::int64_t startUtcSec = 0;
    std::int64_t endUtcSec = 0;
    bool allDay = false;
    std::string timeRangeText;

    static CalendarEventSummary fromJson(const JsonValue& obj);
    bool operator==(const CalendarEventSummary&) const = default;
};

struct CalendarTodoSummary {
    std::string uid;
    std::string sourceId;
    std::string sourceName;
    std::string summary;
    std::string status = "NEEDS-ACTION";
    std::int64_t dueUtcSec = 0;
    bool hasDue = false;
    bool completed = false;
    int priority = 0;

    static CalendarTodoSummary fromJson(const JsonValue& obj);
    bool operator==(const CalendarTodoSummary&) const = default;
};

struct CalendarSyncLiveState {
    std::int64_t lastGlobalSyncTime = 0;
    bool syncing = false;
    int enabledSourceCount = 0;
    int totalEventCount = 0;
    int pendingTodoCount = 0;
    std::optional<CalendarReminderSummary> activeReminder;
    std::vector<CalendarSourceItem> sources{};
    std::vector<CalendarEventSummary> upcomingEvents{};
    std::vector<CalendarTodoSummary> pendingTodos{};

    static CalendarSyncLiveState fromJson(const JsonValue& obj);
    bool operator==(const CalendarSyncLiveState&) const = default;
};

[[nodiscard]] bool isValidCalendarSourceUrl(std::string_view type, std::string_view rawUrl) noexcept;
[[nodiscard]] std::string calendarSourceTypeLabel(std::string_view type);
[[nodiscard]] std::string formatCalendarSyncSummary(const CalendarSyncLiveState& live, const CalendarSyncSettings& cfg);
[[nodiscard]] std::string formatCalendarSourceMeta(const CalendarSourceItem& src);

} // namespace dotisle::cc
