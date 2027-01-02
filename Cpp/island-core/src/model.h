#pragma once
#include "store.h"
#include "extensions.h"
#include "plugin_cards.h"
#include "system.h"
#include "tracking.h"
#include "notifications.h"
#include "im_aggregator.h"
#include "devices.h"
#include "battery.h"
#include "battery_alert_core.h"
#include "sound.h"
#include "quick.h"
#include "ai_quota.h"
#include "ai_session.h"
#include "calendar_sync.h"
#include "calendar_reminder_core.h"
#include "focus_timer_core.h"
#include "updater.h"
#include "updater_core.h"
#include "weather.h"
#include "file_shelf.h"
#include "clipboard_history.h"
#include "notification_inbox.h"
#include "ipc_snapshot_cache.h"
#include "async_telemetry.h"
#include "diagnostics_core.h"
#include "workbench_audio.h"
#include "module_management.h"
#include "module_inspect.h"
#include <map>

namespace island {
class Model {
public:
    Model(Settings& settings, HWND host);
    ~Model();
    void dispatch(View command,const IJsonValue& payload,const Object& response);
    void snapshot(const Object& state);
    void tick();
    void input();
    void hotkey();
    void activateFromSecondInstance();
    void flush();
    void shutdown();
    DWORD delay() const;
    bool drainAsyncResults();
    uint64_t stateRevision() const noexcept;
    uint64_t aiQuotaRevision() const noexcept { return quotaMonitor.snapshotRevision(); }
    uint64_t calendarRevision() const noexcept { return calendarSync.snapshotRevision(); }
    uint64_t updaterRevision() const noexcept { return updater.snapshotRevision(); }
    void recordStateCacheHit() noexcept { cacheTracker.recordFullHit(); }
    void recordStateCacheMiss() noexcept { cacheTracker.recordFullMiss(); }
    Object perfDiagnostics() const;
private:
    Settings& server;
    HWND window;
    Path directory, center;
    Handle child{nullptr};
    Handle childJob{nullptr};
    Focus focus;
    Statistics stats;
    Rules automation;
    Notifications notifications;
    im::ImAggregator imAggregator;
    DeviceWatch devices;
    Sounds sounds;
    QuickBinding binding;
    AiQuotaMonitor quotaMonitor;
    std::atomic<bool> aiSessionsDirty{false};
    ai_session::AiSessionTracker aiSessions;
    calendar::CalendarSyncMonitor calendarSync;
    calendar_reminder::CalendarReminderEngine calendarReminderEngine;
    calendar_reminder::BoundedCalendarReminderQueue<Activity> pendingCalendarReminders;
    focus_timer::PhaseTransitionQueue<Activity> pendingTimerTransitions;
    ULONGLONG lastCalendarTick = 0;
    bool hasActiveCalendar = false;
    UpdaterService updater;
    updater_core::AutoUpdateScheduler updateScheduler;
    FileShelf fileShelf;
    ClipboardHistory clipboardHistory;
    NotificationInbox notificationInbox;
    struct Delivery { unsigned sequence; Text kind; Activity card; bool record; };
    std::deque<Delivery> deliveries;
    unsigned sequence = 0, presenting = 0, mutedCues = 0;
    ULONGLONG nextPrune = 0;
    void track(View kind,const Activity& card,bool allowRecord = true);
    bool allowAlerts() const;
    bool testPipe() const;
    SystemState system;
    async_telemetry::SystemMetricsSnapshot metrics;
    async_telemetry::AsyncLatestWorker<async_telemetry::MetricsSampleRequest, async_telemetry::SystemMetricsSnapshot> metricsWorker;
    async_telemetry::AsyncLatestWorker<async_telemetry::BatterySampleRequest, std::vector<WirelessBattery>> batteryWorker;
    struct CoverWriteRequest {
        std::shared_ptr<const Artwork> art;
        Path cacheDir;
        Path oldPath;
        unsigned seq = 0;
    };
    struct CoverWriteResult {
        std::shared_ptr<const Artwork> art;
        Path coverPath;
    };
    async_telemetry::AsyncLatestWorker<CoverWriteRequest, CoverWriteResult> coverWorker;
    ULONGLONG nextMetricsRequest = 0;
    uint64_t testTelemetryDelayMs = 0;
    bool requestMetricsAsync(ULONGLONG now, bool collectGpu, bool collectNet, bool collectDisk, bool collectMic = false, bool collectVolume = false, bool force = false);
    bool requestBatteriesAsync(ULONGLONG now);
    void startAsyncWorkers();
    void stopAsyncWorkers();
    void refreshEnvironmentCache(ULONGLONG now);
    ipc_cache::SnapshotCacheTracker cacheTracker;
    ipc_cache::TimedValueCache<bool> centerFrontendCache{5000};
    ipc_cache::TimedValueCache<bool> desktopDllCache{5000};
    ipc_cache::TimedValueCache<bool> systemDarkCache{2000};
    ipc_cache::TimedValueCache<std::vector<calendar::CalendarSource>> calendarSourcesCache{5000};
    ipc_cache::VersionedCacheGuard<ipc_cache::FocusTimersCacheKey> focusTimersCacheGuard;
    Array cachedFocusTimers{nullptr};
    Object cachedPluginCards{nullptr};
    Array cachedBatteries{nullptr};
    Array cachedOverviewWidgets{nullptr};
    Object cachedPersistent{nullptr};
    std::shared_ptr<const Activity> cachedPersistentActivity;
    Weather weather;
    std::map<Text,Weather> otherCities;
    bool desktopGpu = false, desktopDisk = false, desktopNet = false, desktopAudio = false, desktopBattery = false;
    void refreshWidgetSources();
    Volume desktopVolume;
    ULONGLONG nextVolume = 0;
    Text weatherCity() const;
    idle::Engine idleEngine;
    idle::Decision lastIdleDecision;
    std::vector<WirelessBattery> batteries;
    battery_alert::LowBatteryAlertStateMachine lowBatteryAlerts;
    ULONGLONG nextShelfPruneTick = 0;
    ULONGLONG nextBattery = 0, residentSwitchAt = 0, nextIdlePoll = 0;
    ULONGLONG nextDockBattery = 0;
    unsigned residentSlot = 0;
    int hydrationDrankMl = 0;
    Text hydrationDate;
    Tasks tasks;
    struct WorkbenchSubmission {
        Text command, input;
        std::shared_ptr<const Settings::QuickReply> reply;
    };
    unsigned workbenchRequest = 0;
    unsigned workbenchClosedRequest = 0;
    bool workbenchActive = false;
    bool workbenchVisible = false;
    ULONGLONG nextWorkbenchSample = 0;
    async_telemetry::AsyncLatestWorker<workbench_audio::Request,workbench_audio::Snapshot> workbenchWorker;
    workbench_audio::Snapshot workbenchReadings;
    std::vector<int> workbenchCpuHistory;
    std::vector<int> workbenchMemHistory;
    void setWorkbenchVisible(bool visible);
    void requestWorkbenchSample(ULONGLONG now);
    Text workbenchToken, workbenchTimerId;
    Text workbenchMeetingId;
    ULONGLONG workbenchMeetingAt = 0;
    std::deque<WorkbenchSubmission> workbenchSubmissions;
    std::map<Text, ULONGLONG> workbenchSnoozes;
    bool workbenchEnabled() const;
    void clearWorkbench();
    void workbenchInput(const Settings::Input& event);
    Extensions extensions;
    plugin_cards::Registry pluginCards;
    void configurePluginCards();
    Text extensionFeedbackId, extensionFeedback;
    ULONGLONG extensionFeedbackUntil = 0;
    Object config, centerSettings{nullptr}, pendingAction{nullptr}, resume{nullptr};
    module_mgmt::ModuleManager moduleManager;
    bool moduleReady = false;
    Text moduleErrors;
    Text focusProbeSuffix;
    Text desktopWidgetError;
    void refreshDesktopWidgetError();
    void initializeModules();
    bool launchModuleApplyHelper(DWORD callerSettingsPid = 0);
    void invalidateSettingsSnapshot() noexcept {
        centerSettings = nullptr;
        cachedOverviewWidgets = nullptr;
        cacheTracker.markDirty(ipc_cache::SnapshotDomain::Settings);
    }
    Array monitors;
    Text selected = L"music", preferred, error, pendingPage, noticeKind, shelfPrevSelected;
    diagnostics::ErrorRingBuffer errorRing{64};
    void recordRuntimeError(diagnostics::ErrorCategory category, std::string_view code, View message, View context = {});
    const wchar_t* openValidatedMeetingUrl(const std::string& urlUtf8, View sourceTag);
    Array recentErrorsJson() const;
    Object errorSummaryJson() const;
    bool shelfDragHover = false;
    std::shared_ptr<const Artwork> lastCoverArt;
    std::shared_ptr<const Artwork> requestedCoverArt;
    Path lastCoverPath;
    unsigned coverSeq = 0;
    Activity notice;
    std::vector<Text> components;
    bool enabled = true, running = false, invalidSettings = false, dirtyTimers = false;
    struct GesturePractice {
        bool active = false;
        Text owner;
        std::vector<Text> steps;
        size_t index = 0;
        ULONGLONG until = 0;
        bool prevEnabled = true;
        unsigned prevTier = 0;
        Text prevSelected = L"music";
        Object state() const {
            Object o;
            o.SetNamedValue(L"id", str(owner));
            o.SetNamedValue(L"index", num(static_cast<double>(index)));
            o.SetNamedValue(L"total", num(static_cast<double>(steps.size())));
            o.SetNamedValue(L"step", str(index < steps.size() ? steps[index] : Text(L"done")));
            return o;
        }
    };
    GesturePractice practice;
    void advancePractice(View step);
    void stopPractice();
    double pendingId = 0, generation = 0, stateGeneration = 0;
    uint64_t lastQuotaRev = 0;
    uint64_t widgetPeekPulse = 0;
    ULONGLONG nextAgentPoll = 0;
    ULONGLONG lastAgentSnapshotMs = 0;
    Text foregroundAgent;
    std::vector<Text> runningAgents;
    ULONGLONG lastTick = GetTickCount64(), lastPaint = 0, checkpoint = lastTick, noticeUntil = 0, nextReminder = 0, lastAutoStartSyncTick = 0;
    void publish(bool animate = false);
    void markStateChanged();
    bool reconcileAutoStartFromSystem(bool persistIfDrifted, bool force = false);
    bool reloadSettings(Text* outError = nullptr, bool reloadData = false);
    bool saveSettings(const Object& next) const;
    void refreshDisplays();
    void rememberPosition();
    bool configure(View command,const Object& value);
    void startCenter(bool warm);
    void terminateOwnedProcesses();
    void showCenter(const Object& target);
    void session(bool lock,const Object& value,const Object& response);
    void preview(View command,const Object& value);
};
}
