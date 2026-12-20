#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace island::calendar_sync {

inline constexpr size_t kMaxFetchResponseBytes = 4u * 1024u * 1024u; // 4 MiB
inline constexpr size_t kMaxSources = 32;
inline constexpr size_t kMaxConcurrentFetches = 4;
inline constexpr int kMinReminderLeadMinutes = 1;
inline constexpr int kMaxReminderLeadMinutes = 120;
inline constexpr int kMinSyncIntervalMinutes = 5;
inline constexpr int kMaxSyncIntervalMinutes = 1440;

enum class SourceType : uint8_t {
    IcsUrl = 0,
    LocalIcsFile = 1,
    CalDav = 2,
};

struct CalendarSource {
    std::string id;
    std::string name;
    SourceType type = SourceType::IcsUrl;
    std::string url; // https:// / http:// or safe local .ics path
    bool enabled = true;
    std::string colorHex = "#2563EB";
    int refreshIntervalMinutes = 30;
    std::string username;      // CalDAV optional username
    std::string credentialRef; // e.g. "${CALDAV_PASSWORD}" or "wincred:dotisle-caldav"; never log plaintext
    int64_t lastSyncTime = 0;  // UTC epoch seconds
    std::string lastError;
    uint32_t eventCount = 0;
    uint32_t todoCount = 0;

    void clamp() noexcept;
    bool operator==(const CalendarSource&) const = default;
};

struct CalendarSyncConfig {
    bool enabled = true;
    int reminderLeadMinutes = 10; // default 10 min (UI presets: 5 / 10 / 15 / 30)
    int syncIntervalMinutes = 30; // default 30 min (UI presets: 15 / 30 / 60)
    bool todayOnly = false;       // false: next 24h, true: today (local day)
    bool showTodos = true;
    bool oneClickJoinEnabled = true;
    std::vector<CalendarSource> sources{};

    void clamp() noexcept;
    bool operator==(const CalendarSyncConfig&) const = default;
};

struct CalendarEvent {
    std::string uid;
    std::string occurrenceId; // uid + "@" + startUtcSec
    std::string sourceId;
    std::string sourceName;
    std::string colorHex = "#2563EB";
    std::string summary;
    std::string description;
    std::string location;
    std::string status = "CONFIRMED";
    int64_t startUtcSec = 0;
    int64_t endUtcSec = 0;
    bool allDay = false;
    std::string meetingUrl;      // strictly validated https:// URL or empty
    std::string meetingPlatform; // Zoom / Teams / 腾讯会议 / 飞书会议 / 钉钉会议 / Google Meet

    bool operator==(const CalendarEvent&) const = default;
};

struct CalendarTodo {
    std::string uid;
    std::string sourceId;
    std::string sourceName;
    std::string summary;
    std::string description;
    std::string status = "NEEDS-ACTION";
    int64_t dueUtcSec = 0; // 0 if no due time
    bool hasDue = false;
    bool completed = false;
    int priority = 0;

    bool operator==(const CalendarTodo&) const = default;
};

struct MeetingReminder {
    std::string uid;
    std::string occurrenceId;
    std::string sourceId;
    std::string sourceName;
    std::string colorHex = "#2563EB";
    std::string summary;
    std::string location;
    std::string meetingUrl;
    std::string meetingPlatform;
    int64_t startUtcSec = 0;
    int64_t endUtcSec = 0;
    int64_t secondsUntilStart = 0; // clamped >= 0 for display
    std::string countdownText;     // "MM:SS"
    std::string timeRangeText;     // "HH:MM - HH:MM"

    bool operator==(const MeetingReminder&) const = default;
};

struct CalendarSyncSnapshot {
    CalendarSyncConfig config{};
    std::optional<MeetingReminder> activeReminder;
    std::vector<CalendarEvent> upcomingEvents;
    std::vector<CalendarTodo> pendingTodos;
    int64_t lastGlobalSyncTime = 0;
    bool syncing = false;
    uint32_t enabledSourceCount = 0;
    uint32_t totalEventCount = 0;
    uint32_t pendingTodoCount = 0;
};

struct IcsParseOptions {
    int64_t windowStartUtcSec = 0;    // RRULE expansion window start (0 => default around DTSTART)
    int64_t windowEndUtcSec = 0;      // RRULE expansion window end
    int localUtcOffsetSec = 8 * 3600; // Default UTC+8 for floating local times
    size_t maxOccurrencesPerEvent = 64;
};

struct IcsParseResult {
    std::vector<CalendarEvent> events;
    std::vector<CalendarTodo> todos;
};

struct FetchCacheValidators {
    std::string etag;
    std::string lastModified;
};

struct FetchResult {
    bool ok = false;
    std::string body{};
    std::string error{};
    bool notModified = false;
    std::string etag{};
    std::string lastModified{};
};

class ICalendarFetchAdapter {
public:
    virtual ~ICalendarFetchAdapter() = default;
    [[nodiscard]] virtual FetchResult fetch(const CalendarSource& source, size_t maxBytes) = 0;
    [[nodiscard]] virtual FetchResult fetch(const CalendarSource& source, size_t maxBytes,
                                            const FetchCacheValidators& validators) {
        (void)validators;
        return fetch(source, maxBytes);
    }
    [[nodiscard]] virtual FetchResult fetch(const CalendarSource& source, size_t maxBytes,
                                            const FetchCacheValidators& validators, std::stop_token stopToken) {
        (void)stopToken;
        return fetch(source, maxBytes, validators);
    }
};

/// Cross-platform bounded local `.ics` file reader (rejects non-local or unsafe paths).
class LocalFileCalendarFetchAdapter final : public ICalendarFetchAdapter {
public:
    [[nodiscard]] FetchResult fetch(const CalendarSource& source, size_t maxBytes) override;
};

// ---------- Helper & Validation Functions ----------

[[nodiscard]] std::string_view sourceTypeToString(SourceType type) noexcept;
[[nodiscard]] SourceType sourceTypeFromString(std::string_view text) noexcept;
[[nodiscard]] std::string normalizeHexColor(std::string_view raw, std::string_view fallback = "#2563EB");

/// Strictly validates subscription URL or safe local `.ics` file path.
/// Rejects illegal schemes, control chars, UNC/device prefixes, and `..` path traversal.
[[nodiscard]] bool isValidSourceUrl(SourceType type, std::string_view url) noexcept;

/// Resolves a redirect `Location` header against `currentUrl`, strips fragments, blocks HTTPS->HTTP
/// downgrades, and validates the resolved target with `isValidSourceUrl`.
[[nodiscard]] std::optional<std::string> resolveAndValidateRedirectUrl(SourceType type, std::string_view currentUrl,
                                                                       std::string_view locationHeader);

/// Strictly validates meeting join URL: only `https://` with valid host and no control chars/whitespace.
[[nodiscard]] bool isSafeMeetingUrl(std::string_view url) noexcept;

/// Extracts a supported meeting URL and platform name from URL / LOCATION / DESCRIPTION / CONFERENCE text.
struct MeetingLinkInfo {
    std::string url;
    std::string platform;
};
[[nodiscard]] std::optional<MeetingLinkInfo> extractMeetingLink(std::string_view text);

/// Redacts potential credentials (passwords, tokens, basic auth in URLs) before surfacing in error logs.
[[nodiscard]] std::string redactSensitiveText(std::string_view text);

/// Formats seconds as "MM:SS" (clamping negative values to "00:00").
[[nodiscard]] std::string formatCountdownMmSs(int64_t seconds);

/// Formats UTC epoch seconds into local "HH:MM" using the given UTC offset in seconds.
[[nodiscard]] std::string formatLocalHm(int64_t utcSec, int localUtcOffsetSec);

/// Pure RFC 5545 ICS parser (unfolding, VEVENT/VTODO, UTC/local/VALUE=DATE/TZID, RRULE DAILY/WEEKLY, meeting links).
[[nodiscard]] IcsParseResult parseIcsContent(std::string_view icsText, const IcsParseOptions& options = {});

/// Losslessly loads "CalendarSync" from settings.json (missing fields keep defaults).
[[nodiscard]] bool loadConfigFromSettingsJson(const std::filesystem::path& settingsPath, CalendarSyncConfig& outConfig);

/// Losslessly merges and atomically writes "CalendarSync" into settings.json preserving all unknown keys.
[[nodiscard]] bool saveConfigToSettingsJson(const std::filesystem::path& settingsPath,
                                            const CalendarSyncConfig& config);

// ---------- Core Scheduler & State Engine ----------

class CalendarSyncEngine {
public:
    CalendarSyncEngine();
    explicit CalendarSyncEngine(std::shared_ptr<ICalendarFetchAdapter> adapter);

    void setFetchAdapter(std::shared_ptr<ICalendarFetchAdapter> adapter);

    void setConfig(const CalendarSyncConfig& config);
    [[nodiscard]] const CalendarSyncConfig& config() const noexcept { return config_; }
    [[nodiscard]] uint64_t revision() const noexcept { return revision_; }

    /// Adds or updates a subscription source after strict validation. Returns false on invalid URL/type or limit.
    bool addOrUpdateSource(CalendarSource source, std::string* outError = nullptr);
    bool removeSource(std::string_view sourceId);
    bool setSourceEnabled(std::string_view sourceId, bool enabled);

    /// Returns true if engine is enabled, has enabled sources, and due for a periodic sync.
    [[nodiscard]] bool shouldSync(int64_t nowUtcSec) const noexcept;

    /// Synchronously fetches and parses all enabled sources using the injected adapter (safe to run on worker thread).
    /// Returns number of sources successfully synced.
    size_t syncNow(int64_t nowUtcSec, int localUtcOffsetSec = 8 * 3600);

    /// Applies pre-fetched (or background pre-parsed) ICS payloads produced by an external async worker.
    struct SourceFetchPayload {
        std::string sourceId;
        bool ok = false;
        std::string icsBody;
        std::string error;
        bool notModified = false;
        std::string etag;
        std::string lastModified;
        bool hasParsed = false;
        IcsParseResult parsed;
    };
    size_t applyFetchedPayloads(const std::vector<SourceFetchPayload>& payloads, int64_t nowUtcSec,
                                int localUtcOffsetSec = 8 * 3600);
    size_t applyFetchedPayloads(std::vector<SourceFetchPayload>&& payloads, int64_t nowUtcSec,
                                int localUtcOffsetSec = 8 * 3600);

    /// Returns a snapshot of stored conditional HTTP validators (ETag / Last-Modified) keyed by source ID.
    [[nodiscard]] std::unordered_map<std::string, FetchCacheValidators> cacheValidatorsSnapshot() const;

    /// Directly ingests ICS content for an existing source (useful for tests or push updates).
    bool ingestSourceIcs(std::string_view sourceId, std::string_view icsText, int64_t nowUtcSec,
                         int localUtcOffsetSec = 8 * 3600);

    /// Dismisses or snoozes a reminder for a specific event UID/occurrenceId.
    /// If snoozeSeconds <= 0, dismisses for the current occurrence permanently.
    /// If snoozeSeconds > 0, suppresses reminder until nowUtcSec + snoozeSeconds.
    bool dismissReminder(std::string_view eventKey, int64_t snoozeSeconds = 0, int64_t nowUtcSec = 0);

    /// Locally toggles completion state of a synced VTODO by UID.
    bool toggleTodoCompleted(std::string_view todoUid, bool completed);

    /// Deterministically computes active pre-meeting reminder, sorted upcoming events, and pending todos.
    [[nodiscard]] CalendarSyncSnapshot buildSnapshot(int64_t nowUtcSec, int localUtcOffsetSec = 8 * 3600) const;

    /// Looks up a safe meeting URL by event UID or occurrenceId (returns std::nullopt if missing or unsafe).
    [[nodiscard]] std::optional<std::string> findSafeMeetingUrl(std::string_view eventKey) const;

    void setSyncing(bool syncing) noexcept { syncing_ = syncing; }
    [[nodiscard]] bool syncing() const noexcept { return syncing_; }

private:
    struct SourceCache {
        std::vector<CalendarEvent> events;
        std::vector<CalendarTodo> todos;
    };

    CalendarSyncConfig config_{};
    std::shared_ptr<ICalendarFetchAdapter> adapter_;
    std::unordered_map<std::string, SourceCache> cacheBySource_;
    std::unordered_map<std::string, FetchCacheValidators> validatorsBySource_;
    std::unordered_map<std::string, int64_t> snoozedUntilByKey_; // 0 => dismissed permanently
    std::unordered_set<std::string> locallyCompletedTodos_;
    int64_t lastGlobalSyncTime_ = 0;
    bool syncing_ = false;
    uint64_t nextAutoId_ = 1;
    uint64_t revision_ = 1;

    [[nodiscard]] bool isReminderSuppressed(const CalendarEvent& ev, int64_t nowUtcSec) const noexcept;
};

/// Fetches enabled sources concurrently (bounded by `maxConcurrency`) and parses ICS bodies on worker threads.
[[nodiscard]] std::vector<CalendarSyncEngine::SourceFetchPayload>
fetchAndParseSourcesConcurrent(const std::vector<CalendarSource>& sources,
                               const std::unordered_map<std::string, FetchCacheValidators>& validatorsBySource,
                               ICalendarFetchAdapter& adapter, int64_t nowUtcSec, int localUtcOffsetSec = 8 * 3600,
                               size_t maxConcurrency = kMaxConcurrentFetches, std::stop_token stopToken = {});

} // namespace island::calendar_sync
