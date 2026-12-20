#pragma once

#include "cc/json.h"
#include "cc/settings_store.h"
#include "cc/widget_catalog.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

inline constexpr std::string_view kDefaultSettingsPipeName = "LyricIsland.Native.Settings.v1";
inline constexpr std::size_t kMaxPipeNameLength = 128;

struct RenderHealthState {
    bool tripped = false;
    int failures = 0;
    std::string lastError;
    std::string logPath;
};

struct GesturePracticeLiveState {
    bool active = false;
    std::string id;
    int index = 0;
    int total = 0;
    std::string
        step; // "clickExpand", "hoverExpand", "clickCollapse", "hoverCollapse", "swipe", "hide", "recover", "done"
};

struct FocusTimerLiveState {
    std::string id;
    std::string mode = "pomodoro"; // "pomodoro", "countdown", "stopwatch", "workflow"
    std::string name;
    std::string phase = "focus"; // "focus" or "rest"
    int round = 1;
    int rounds = 4;
    int focusSeconds = 1500;
    int restSeconds = 300;
    int durationSeconds = 1500;
    double elapsedMs = 0.0;
    bool running = false;
    bool finished = false;
    double todayFocusMs = 0.0;

    [[nodiscard]] double phaseTotalMs() const noexcept {
        if (mode == "pomodoro") {
            return static_cast<double>((phase == "rest" ? restSeconds : focusSeconds) * 1000);
        }
        return static_cast<double>((durationSeconds > 0 ? durationSeconds : focusSeconds) * 1000);
    }

    [[nodiscard]] float progressFraction() const noexcept {
        const double total = phaseTotalMs();
        if (total <= 1.0) return 0.0f;
        const double frac = elapsedMs / total;
        if (frac < 0.0) return 0.0f;
        if (frac > 1.0) return 1.0f;
        return static_cast<float>(frac);
    }

    [[nodiscard]] int remainingSeconds() const noexcept {
        const double total = phaseTotalMs();
        const double remMs = total > elapsedMs ? (total - elapsedMs) : 0.0;
        return static_cast<int>((remMs + 999.0) / 1000.0);
    }
};

struct IslandLiveSnapshot {
    bool connected = false;
    std::string version = DOTISLE_VERSION_STR;
    bool islandVisible = false;
    bool expanded = false;
    bool foregroundFullscreen = false;
    bool isPlaying = false;
    std::string title;
    std::string artist;
    std::string currentLine;
    double position = 0.0;
    double duration = 0.0;
    std::string dataDirectory;
    std::vector<DisplayInfo> displays{};
    RenderHealthState renderHealth{};
    std::string pendingPage;
    std::uint64_t pendingRequestId = 0;

    // Integrations, Notifications & Mailbox live runtime snapshot (Phase 4)
    std::string notificationAccess = "unknown"; // "granted", "denied", "off", "unknown"
    bool notificationListening = false;
    std::string notificationStatusMessage;
    int unreadNotificationCount = 0;
    std::vector<NotificationHistoryItem> notificationHistory{};
    int hydrationDrankMl = 0;
    std::vector<AiQuotaReading> aiQuotaReadings{};

    // Live AI Session Monitor snapshot (2A + 2B)
    std::vector<AiSessionItem> aiSessions{};
    std::vector<AiApprovalRecord> aiSessionRecentApprovals{};
    int aiSessionActiveCount = 0;
    int aiSessionApprovalCount = 0;
    int aiSessionUnreadCount = 0;
    std::uint64_t aiSessionTotalTokens = 0;
    std::string aiSessionWatchPath;
    std::string aiSessionFeedback;

    // IM Message Aggregator live runtime snapshot (Step 3)
    std::vector<ImConversationItem> imConversations{};
    int imTotalUnread = 0;
    int imWechatUnread = 0;
    int imQqUnread = 0;
    int imDingTalkUnread = 0;
    int imFeishuUnread = 0;
    int imDiscordUnread = 0;
    int imTelegramUnread = 0;
    std::string imFeedback;

    // System, Hotkeys & Updates live runtime snapshot (Phase 5)
    bool quickHotkeyActive = false;
    bool quickHotkeyActiveKnown = false;
    bool islandExpandHotkeyActive = false;
    bool islandExpandHotkeyActiveKnown = false;
    bool islandToggleVisibleHotkeyActive = false;
    bool islandToggleVisibleHotkeyActiveKnown = false;
    bool islandCycleHotkeyActive = false;
    bool islandCycleHotkeyActiveKnown = false;
    bool clipboardHotkeyActive = false;
    bool clipboardHotkeyActiveKnown = false;
    std::string clipboardHotkeyError;
    bool settingsDark = false;
    bool settingsDarkKnown = false;
    SoftwareUpdateState softwareUpdate{};
    std::string lastDiagnosticsPath;

    // Step 5: Multi-monitor & lightweight plugin cards live snapshot
    std::string multiMonitorPrimaryId;
    std::string multiMonitorActiveId;
    int multiMonitorActiveInstanceCount = 0;
    std::string pluginsDirectory;
    std::vector<PluginCardManifestItem> pluginManifests{};
    std::vector<PluginCardRuntimeItem> activePluginCards{};

    // Step 6: Clipboard history, File Shelf & Unified Unread Inbox live snapshot
    ClipboardLiveState clipboard{};
    FileShelfLiveState fileShelf{};
    UnreadInboxLiveState unreadInbox{};

    // Step 7: External Calendar & Todo Sync live snapshot
    CalendarSyncLiveState calendarSync{};

    // Focus / Pomodoro timer live snapshot (parsed from island-core `timers` & `focusStats`)
    FocusTimerLiveState focusTimer{};

    // Interactive gesture practice session live snapshot (parsed from island-core `gesturePractice`)
    GesturePracticeLiveState gesturePractice{};

    // Persistent Mode Plan A live telemetry & quick-action snapshot
    double residentCpu = 32.0;
    double residentCpuFreqGhz = 3.8;
    double residentGpu = 45.0;
    double residentGpuVramGib = 5.4;
    double residentMem = 64.0;
    double residentMemUsedGib = 20.5;
    double residentNetTxKbps = 128.0;
    double residentNetRxKbps = 1433.6;
    double residentWeatherTemp = 24.0;
    bool residentMicMuted = false;
};

struct IpcResponse {
    bool success = false;
    std::string error;
    JsonValue payload;
    bool offline = false;
};

// Validates a Windows Named Pipe leaf name (rejects empty/overlong, '\', '/', "..", control chars).
[[nodiscard]] bool isValidPipeName(std::string_view pipeName) noexcept;

// Resolves pipe name honoring LYRICISLAND_TEST_PIPE environment override (falling back to default on invalid names).
[[nodiscard]] std::string resolvePipeName(std::string_view envOverride = {});

// Builds the full Windows Named Pipe path (\\.\pipe\<name>).
[[nodiscard]] std::string buildWindowsPipePath(std::string_view pipeName);

// Encodes a v1 newline-delimited JSON IPC request.
[[nodiscard]] std::string encodeV1Request(std::string_view command, const JsonValue& value = JsonValue(nullptr));

// Encodes an `update` setting mutation request: {"version":1,"command":"update","value":{"key":...,"value":...}}\n
[[nodiscard]] std::string encodeUpdateSettingRequest(std::string_view key, const JsonValue& value);

// Encodes a `gesturePractice` command request: {"version":1,"command":"gesturePractice","value":{"id":...,"action":...}}\n
[[nodiscard]] std::string encodeGesturePracticeRequest(std::string_view sessionId, std::string_view action);

// Encodes desktop widget IPC mutation requests matching island-core/src/model.cpp.
[[nodiscard]] std::string encodeWidgetAddRequest(const DesktopWidgetItem& widget);
[[nodiscard]] std::string encodeWidgetUpdateRequest(const DesktopWidgetItem& widget);
[[nodiscard]] std::string encodeWidgetRemoveRequest(std::string_view widgetId);

// Encodes Phase 4 notification inbox, reminder plugin, extension & AI quota IPC requests.
[[nodiscard]] std::string encodeHistoryMarkReadRequest(std::string_view id);
[[nodiscard]] std::string encodeHistoryMarkAllReadRequest();
[[nodiscard]] std::string encodeHistoryDismissRequest(std::string_view id);
[[nodiscard]] std::string encodeHistoryClearRequest(std::string_view kind = {});
[[nodiscard]] std::string encodeExtensionSetEnabledRequest(std::string_view extId, bool enabled);
[[nodiscard]] std::string encodeReminderPluginConfigureRequest(std::string_view extId, const JsonValue& fields);
[[nodiscard]] std::string encodeHydrationRecordRequest();
[[nodiscard]] std::string encodeAiQuotaConfigureRequest(const AiQuotaMonitorSettings& cfg);
[[nodiscard]] std::string encodeAiQuotaRefreshRequest();
[[nodiscard]] std::string encodeAiSessionConfigureRequest(const AiSessionMonitorSettings& cfg);
[[nodiscard]] std::string encodeAiSessionRefreshRequest();
[[nodiscard]] std::string encodeAiSessionAckRequest(std::string_view sessionId = {});
[[nodiscard]] std::string encodeAiSessionDismissRequest(std::string_view sessionId);
[[nodiscard]] std::string encodeAiSessionListRequest();
[[nodiscard]] std::string encodeAiSessionApprovalDecisionRequest(std::string_view sessionId,
                                                                 std::string_view approvalId, std::string_view decision,
                                                                 std::string_view reason = {});
[[nodiscard]] std::string encodeAiSessionFocusWindowRequest(std::string_view sessionId);
[[nodiscard]] std::string encodeImAggregatorConfigureRequest(const ImAggregatorSettings& cfg);
[[nodiscard]] std::string encodeImAggregatorSnapshotRequest();
[[nodiscard]] std::string encodeImAggregatorMarkReadRequest(std::string_view conversationId);
[[nodiscard]] std::string encodeImAggregatorMarkAllReadRequest();
[[nodiscard]] std::string encodeImAggregatorClearReadRequest();
[[nodiscard]] std::string encodeImAggregatorFocusWindowRequest(std::string_view conversationId,
                                                               std::string_view source = {});

// Encodes Phase 5 system, diagnostics, auto-start & OTA updater IPC requests.
[[nodiscard]] std::string encodeUpdateChannelRequest(std::string_view channel);
[[nodiscard]] std::string encodeUpdateSourceRequest(std::string_view source);
[[nodiscard]] std::string encodeUpdateCheckRequest();
[[nodiscard]] std::string encodeUpdateDownloadRequest();
[[nodiscard]] std::string encodeUpdateCancelRequest();
[[nodiscard]] std::string encodeUpdateInstallRequest();
[[nodiscard]] std::string encodeToggleAutoStartRequest();
[[nodiscard]] std::string encodeCollectLogsRequest();
[[nodiscard]] std::string encodeSynchronizeRequest();
[[nodiscard]] std::string encodeReloadSettingsRequest();
[[nodiscard]] std::string encodeRenderRetryRequest();
[[nodiscard]] std::string encodePageSeenRequest(std::uint64_t requestId);
[[nodiscard]] std::string encodeResetAppearanceRequest();
[[nodiscard]] std::string encodeResetSettingsColorsRequest();

// Encodes Step 5 multi-monitor & lightweight plugin card IPC requests.
[[nodiscard]] std::string encodeSetMultiMonitorConfigRequest(const MultiMonitorSettings& cfg);
[[nodiscard]] std::string encodeSetMonitorPolicyRequest(const MonitorIslandPolicyItem& policy);
[[nodiscard]] std::string encodeSetPluginEnabledRequest(std::string_view pluginId, bool enabled);
[[nodiscard]] std::string encodeReloadPluginsRequest();
[[nodiscard]] std::string encodePushPluginCardRequest(const PluginCardRuntimeItem& card, int ttlSeconds = 60);
[[nodiscard]] std::string encodeRemovePluginCardRequest(std::string_view pluginId, std::string_view cardId);

// Encodes Step 6 clipboard history, file shelf & unified unread inbox IPC requests.
[[nodiscard]] std::string encodeGetClipboardStateRequest(std::string_view query = {});
[[nodiscard]] std::string encodeSetClipboardConfigRequest(const ClipboardSettings& cfg);
[[nodiscard]] std::string encodePinClipboardItemRequest(std::string_view id, std::optional<bool> pinned = std::nullopt);
[[nodiscard]] std::string encodeDeleteClipboardItemRequest(std::string_view id);
[[nodiscard]] std::string encodeClearClipboardHistoryRequest(bool includePinned = false);
[[nodiscard]] std::string encodePasteClipboardItemRequest(std::string_view id, bool autoPaste = true);

[[nodiscard]] std::string encodeGetShelfStateRequest();
[[nodiscard]] std::string encodeSetShelfConfigRequest(const FileShelfSettings& cfg);
[[nodiscard]] std::string encodeShelfRemoveRequest(std::string_view id);
[[nodiscard]] std::string encodeShelfClearRequest();
[[nodiscard]] std::string encodeShelfOpenFolderRequest(std::string_view id);
[[nodiscard]] std::string encodeShelfCopyPathsRequest(std::string_view id = {});

[[nodiscard]] std::string encodeGetUnreadInboxStateRequest(std::string_view source = "all");
[[nodiscard]] std::string encodeSetUnreadInboxConfigRequest(const UnreadInboxSettings& cfg);
[[nodiscard]] std::string encodeInboxMarkReadRequest(std::string_view id);
[[nodiscard]] std::string encodeInboxMarkSourceReadRequest(std::string_view source);
[[nodiscard]] std::string encodeInboxMarkAllReadRequest();
[[nodiscard]] std::string encodeInboxClearReadRequest();

// Encodes Step 7 external calendar & todo sync IPC requests.
[[nodiscard]] std::string encodeGetCalendarStateRequest();
[[nodiscard]] std::string encodeSetCalendarConfigRequest(const CalendarSyncSettings& cfg);
[[nodiscard]] std::string encodeAddCalendarSourceRequest(const CalendarSourceItem& src);
[[nodiscard]] std::string encodeRemoveCalendarSourceRequest(std::string_view sourceId);
[[nodiscard]] std::string encodeSetCalendarSourceEnabledRequest(std::string_view sourceId, bool enabled);
[[nodiscard]] std::string encodeSyncCalendarNowRequest();
[[nodiscard]] std::string encodeDismissCalendarReminderRequest(std::string_view eventId, int snoozeSeconds = 0);
[[nodiscard]] std::string encodeJoinCalendarMeetingRequest(std::string_view eventId, std::string_view url = {});

// Encodes Focus / Pomodoro timer & Media playback IPC requests matching Cpp/island-core/src/model.cpp.
[[nodiscard]] std::string encodeTimerCreateRequest(std::string_view mode, std::string_view name, int focusSeconds,
                                                   int restSeconds = 300, int rounds = 4);
[[nodiscard]] std::string encodeTimerActionRequest(std::string_view timerId, std::string_view action);
[[nodiscard]] std::string encodeMediaControlRequest(std::string_view action, double seconds = 0.0);

// Encodes Persistent Mode Plan A configuration update request (`updatePersistent`).
[[nodiscard]] std::string encodeUpdatePersistentRequest(const PersistentBarSettings& cfg);

// Decodes a v1 newline-delimited JSON response line.
[[nodiscard]] IpcResponse decodeV1Response(std::string_view line);

// Applies a decoded `state` snapshot response into IslandLiveSnapshot and SettingsStore.
void applyStateSnapshot(const JsonValue& statePayload, IslandLiveSnapshot& live, SettingsStore& store);

class IpcClient {
public:
    explicit IpcClient(std::string pipeName = {});

    [[nodiscard]] const std::string& pipeName() const noexcept { return pipeName_; }
    [[nodiscard]] std::string pipePath() const { return buildWindowsPipePath(pipeName_); }

    // Sends a v1 request over the Windows Named Pipe (no-op returning offline error on non-Windows).
    [[nodiscard]] IpcResponse sendCommand(std::string_view command, const JsonValue& value = JsonValue(nullptr)) const;

    // Sends a v1 request with explicit retry count and WaitNamedPipeW timeout (ms).
    // Background polling uses maxAttempts=1 and a short timeout to avoid offline retry stalls.
    [[nodiscard]] IpcResponse sendCommandWithOptions(std::string_view command, const JsonValue& value, int maxAttempts,
                                                     int waitTimeoutMs) const;

    [[nodiscard]] IpcResponse fetchState(IslandLiveSnapshot& live, SettingsStore& store) const;
    [[nodiscard]] IpcResponse updateSetting(std::string_view key, const JsonValue& value) const;
    [[nodiscard]] IpcResponse addWidget(const DesktopWidgetItem& widget) const;
    [[nodiscard]] IpcResponse updateWidget(const DesktopWidgetItem& widget) const;
    [[nodiscard]] IpcResponse removeWidget(std::string_view widgetId) const;

private:
    std::string pipeName_;
};

} // namespace dotisle::cc
