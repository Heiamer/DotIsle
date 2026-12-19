#pragma once

#include "cc/json.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

inline constexpr std::size_t kQuotaBrandAtlasRowCount = 28;
inline constexpr std::uint16_t kQuotaCustomLogoRow = 27;
inline constexpr std::string_view kQuotaLogoAtlasAssetPath = "Go/settings-center/ui/quota_logos/brands.png";
inline constexpr std::string_view kQuotaLogoProvidersAssetPath = "Go/settings-center/ui/quota_logos/providers.txt";

struct AiQuotaProviderMeta {
    std::string_view id;             // Canonical provider ID (primary key of the brands.png row)
    std::string_view displayName;    // Localized display name aligned with island-core & Go settings-center
    std::string_view mode;           // "local" | "profile" | "browser" | "key" | "relay" | "cloud-ak" | "custom"
    std::string_view suggestedAgent; // Optional trigger agent ID (empty if none)
    std::uint32_t brandColorRgb = 0; // 0xRRGGBB brand accent color
    std::uint16_t logoAtlasRow = 0; // 0..27 row index in Go/settings-center/ui/quota_logos/brands.png (0=light, 1=dark)
    std::string_view logoKey;       // Primary key in Go/settings-center/ui/quota_logos/providers.txt
    bool localAgentDefault = false; // Built-in local Agent auto-island toggle
    bool defaultEnabled = false;    // Default toggle state
};

struct AiQuotaMonitorSettings {
    bool enabled = false;
    bool codex = false;
    bool claude = false;
    bool antigravity = false;
    bool cursor = false;
    bool codexQuestions = false;
    int fiveHourThreshold = 20;        // 5..95
    int weeklyThreshold = 10;          // 5..95
    std::string relayCurrency = "USD"; // "USD", "CNY", or "POINTS"
    std::map<std::string, bool>
        providerToggles; // Optional per-provider enable overrides (omitted from JSON when empty)

    [[nodiscard]] bool isProviderEnabled(std::string_view providerId) const noexcept;
    bool setProviderEnabled(std::string_view providerId, bool isEnabled);

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static AiQuotaMonitorSettings fromJson(const JsonValue& obj, const AiQuotaMonitorSettings& fallback);
    static AiQuotaMonitorSettings fromJson(const JsonValue& obj) {
        return fromJson(obj, AiQuotaMonitorSettings{});
    }
};

struct AiQuotaSourceItem {
    std::string id;
    std::string provider;
    std::string site;
    std::string name;
    std::string agent;
    std::string maskedCredential; // UI-only masked display; never serialized as plaintext secret

    [[nodiscard]] JsonValue toJson() const;
    static AiQuotaSourceItem fromJson(const JsonValue& obj);
};

struct AiQuotaReading {
    std::string id;
    std::string provider;
    std::string name;
    std::string plan;
    std::string status;
    int percent = -1; // -1 if unavailable, otherwise 0..100
    std::string detail;
    bool needsAuth = false;
    std::uint16_t logoAtlasRow = kQuotaCustomLogoRow; // Row index into brands.png (0..27)

    static AiQuotaReading fromJson(const JsonValue& obj);
};

struct AiSessionMonitorSettings {
    bool enabled = true;
    std::string watchPath; // empty = default <Data>/ai-sessions
    bool watchDirectoryEnabled = true;
    bool claudeCode = true;
    bool codex = true;
    bool geminiCli = true;
    bool notifyAwaitingApproval = true;
    bool notifyCompleted = true;
    bool notifyFailed = true;
    int autoHideCompletedSeconds = 300; // 0..3600, 0 = never auto-hide

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static AiSessionMonitorSettings fromJson(const JsonValue& obj, const AiSessionMonitorSettings& fallback);
    static AiSessionMonitorSettings fromJson(const JsonValue& obj) {
        return fromJson(obj, AiSessionMonitorSettings{});
    }
};

struct AiSessionItem {
    std::string id;
    std::string source;
    std::string provider;
    std::string model;
    std::string workspace;
    std::string title;
    std::string stage;
    std::string status = "running"; // "running", "awaiting_approval", "completed", "failed", "idle"
    std::int64_t elapsedSec = 0;
    int progress = -1; // -1 if unknown, else 0..100
    std::uint64_t inputTokens = 0;
    std::uint64_t outputTokens = 0;
    int quotaRemainingPct = -1; // -1 if unavailable, else 0..100
    std::string quotaDetail;
    bool acknowledged = false;
    std::uint32_t pid = 0;
    std::uint64_t hwnd = 0;
    std::string approvalId;
    std::string approvalPrompt;
    std::string approvalCommand;
    std::string workingDir;

    [[nodiscard]] bool canFocusWindow() const noexcept {
        return hwnd != 0 || pid != 0 || !workingDir.empty() || !workspace.empty() || !title.empty();
    }

    static AiSessionItem fromJson(const JsonValue& obj);
};

struct AiApprovalRecord {
    std::string sessionId;
    std::string approvalId;
    std::string decision; // "approve" | "reject"
    std::string reason;
    std::int64_t decidedAtMs = 0;
    std::string decisionFile;

    static AiApprovalRecord fromJson(const JsonValue& obj);
};

struct ImAggregatorSettings {
    bool enabled = true;
    bool wechat = true;
    bool qq = true;
    bool dingTalkEnabled = true;
    bool feishuEnabled = true;
    bool discord = true;
    bool telegram = true;
    int mergeWindowSeconds = 8; // 0..300
    bool privacyMode = false;
    bool uiaBodyCapture = true;

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static ImAggregatorSettings fromJson(const JsonValue& obj, const ImAggregatorSettings& fallback);
    static ImAggregatorSettings fromJson(const JsonValue& obj) { return fromJson(obj, ImAggregatorSettings{}); }
};

struct ImConversationItem {
    std::string id;
    std::string source; // "wechat" | "qq" | "discord" | "telegram"
    std::string sourceLabel;
    std::string conversation;
    std::string preview;
    std::string displayPreview;
    int unreadCount = 0;
    int burstMergedCount = 0;
    std::int64_t latestTimestampSec = 0;
    std::uint32_t pid = 0;
    std::uint64_t hwnd = 0;

    static ImConversationItem fromJson(const JsonValue& obj);
};

struct ReminderPluginConfig {
    bool hydrationEnabled = false;
    int hydrationMinutes = 60;    // 1..1440
    int hydrationGoalMl = 2000;   // 200..10000
    int hydrationServingMl = 250; // 50..2000

    bool sedentaryEnabled = false;
    int sedentaryMinutes = 45;    // 1..1440

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static ReminderPluginConfig fromJson(const JsonValue& obj, const ReminderPluginConfig& fallback);
    static ReminderPluginConfig fromJson(const JsonValue& obj) {
        return fromJson(obj, ReminderPluginConfig{});
    }
};

struct ImapAccountSettings {
    std::string server;
    std::string address;
    bool hasPassword = false;
    std::string maskedPassword; // Masked display only; never persisted as plaintext secret

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static ImapAccountSettings fromJson(const JsonValue& obj, const ImapAccountSettings& fallback);
    static ImapAccountSettings fromJson(const JsonValue& obj) {
        return fromJson(obj, ImapAccountSettings{});
    }
};

struct NotificationHistoryItem {
    std::string id;
    std::string kind; // "notice", "todo", "timer", "device", "automation"
    std::string appId;
    std::string sourceId;
    std::string appName;
    std::string title;
    std::string body;
    std::string date;
    std::string clock;
    std::string todoId;
    bool unread = false;

    static NotificationHistoryItem fromJson(const JsonValue& obj);
};

enum class InboxFilter {
    All = 0,
    Unread = 1,
    Notice = 2,
    Todo = 3,
    Timer = 4,
    Device = 5,
};

inline constexpr std::size_t kCuratedFilterAppCount = 8;

[[nodiscard]] const std::array<std::string_view, kCuratedFilterAppCount>& curatedFilterApps() noexcept;

// Masks API keys, tokens, or IMAP authorization codes so plaintext is never exposed in UI/logs.
[[nodiscard]] std::string maskSecretToken(std::string_view rawToken);

// Checks if an app name exists in a filter list (case-insensitive).
[[nodiscard]] bool containsFilterApp(const std::vector<std::string>& list, std::string_view appName) noexcept;

// Toggles an app name in a filter list (adds if missing, removes if present). Returns true if now present.
bool toggleFilterApp(std::vector<std::string>& list, std::string_view appName);

// Filters inbox items according to the active category/status filter.
[[nodiscard]] std::vector<const NotificationHistoryItem*> filterInboxItems(
    const std::vector<NotificationHistoryItem>& items,
    InboxFilter filter);

// Counts unread items in an inbox list.
[[nodiscard]] int countUnreadInboxItems(const std::vector<NotificationHistoryItem>& items) noexcept;

// All 28 canonical AI quota brand providers in exact Go/settings-center/ui/quota_logos/providers.txt row order.
[[nodiscard]] const std::array<AiQuotaProviderMeta, kQuotaBrandAtlasRowCount>& quotaProviderCatalog() noexcept;
[[nodiscard]] const AiQuotaProviderMeta* findQuotaProviderMeta(std::string_view providerId) noexcept;
[[nodiscard]] std::uint16_t quotaProviderLogoRow(std::string_view providerId) noexcept;
[[nodiscard]] std::uint32_t quotaProviderBrandColor(std::string_view providerId) noexcept;

// Localized labels for inbox kinds and AI quota providers.
[[nodiscard]] std::string_view inboxKindLabel(std::string_view kind) noexcept;
[[nodiscard]] std::string_view inboxFilterKindKey(InboxFilter filter) noexcept;
[[nodiscard]] std::string_view quotaProviderDisplayName(std::string_view providerId) noexcept;
[[nodiscard]] bool quotaStatusNeedsAuth(std::string_view status) noexcept;

// Maps reminder interval minutes to segmented control index (30/45/60/90 -> 0..3).
[[nodiscard]] int reminderMinutesIndex(int minutes) noexcept;
[[nodiscard]] int reminderMinutesFromIndex(int index) noexcept;

// Localized labels and formatting helpers for live AI sessions.
[[nodiscard]] std::string_view aiSessionStatusLabel(std::string_view status) noexcept;
[[nodiscard]] std::string formatAiSessionTokens(std::uint64_t inputTokens, std::uint64_t outputTokens);
[[nodiscard]] std::string formatAiSessionElapsed(std::int64_t seconds);

// Localized labels and formatting helpers for IM message aggregator.
[[nodiscard]] std::string_view imSourceDisplayName(std::string_view source) noexcept;
[[nodiscard]] std::string formatImMergeWindow(int seconds);

} // namespace dotisle::cc
