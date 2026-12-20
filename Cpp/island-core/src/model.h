#pragma once
#include "a11y_policy.h"
#include "store.h"
#include "extensions.h"
#include "system.h"
#include "tracking.h"
#include "notifications.h"
#include "devices.h"
#include "battery.h"
#include "telemetry.h"
#include "sound.h"
#include "quick.h"
#include "ai_quota.h"
#include "ai_session.h"
#include "im_aggregator.h"
#include "im_uia_reader.h"
#include "multi_monitor.h"
#include "plugin_cards.h"
#include "updater.h"
#include "weather.h"
#include "clipboard.h"
#include "shelf.h"
#include "unread_inbox.h"
#include "calendar_sync.h"
#include <map>
#include <mutex>
#include <thread>

namespace island {
namespace calendar_sync {
class WinHttpCalendarFetchAdapter;
}
class Model {
public:
    struct Revisions {
        uint64_t state = 1;
        uint64_t todos = 1;
        uint64_t appRules = 1;
        uint64_t timers = 1;
        uint64_t notifications = 1;
        uint64_t settings = 1;
        uint64_t widgets = 1;
    };
    struct CacheStats {
        uint64_t todosRebuilds = 0;
        uint64_t appRulesRebuilds = 0;
        uint64_t timersRebuilds = 0;
        uint64_t notificationsRebuilds = 0;
        uint64_t themeQueries = 0;
        uint64_t centerStatChecks = 0;
    };
    Model(Settings& settings, HWND host);
    ~Model();
    void dispatch(View command, const IJsonValue& payload, const Object& response);
    void snapshot(const Object& state);
    void tick();
    void input();
    void hotkey();
    void flush(bool shutdown = true);
    void flushPeriodic() { flush(false); }
    DWORD delay() const;
    uint64_t refreshStateRevision();
    uint64_t stateRevision() const { return revisions.state; }
    Revisions domainRevisions() const { return revisions; }
    CacheStats cacheStats() const;
    void recordNotification(View kind, const Activity& card);
    bool advanceTimersForTest(double milliseconds);
    TelemetryConfig buildTelemetryConfigForTest() const { return buildTelemetryConfig(); }
    void setDesktopTelemetryFlagsForTest(bool gpu, bool net, bool disk, bool audio) noexcept {
        desktopGpu = gpu;
        desktopNet = net;
        desktopDisk = disk;
        desktopAudio = audio;
    }
    void invalidateDomainCaches();

private:
    Settings& server;
    HWND window;
    Path directory, center;
    UniqueHandle child;
    Focus focus;
    Statistics stats;
    Rules automation;
    Notifications notifications;
    Sounds sounds;
    QuickBinding binding;
    ClipboardHistory clipboard;
    Text clipboardHotkeyError;
    Text clipboardFeedback;
    ULONGLONG clipboardFeedbackUntil = 0;
    bool dirtyClipboardPins = false;
    AiQuotaMonitor quotaMonitor;
    ai_session::SessionTracker aiSessions;
    ai_session::SessionScanWorker aiSessionWorker;
    ULONGLONG nextAiSessionScan = 0;
    std::wstring aiSessionFeedback;
    ULONGLONG aiSessionFeedbackUntil = 0;
    void loadAiSessionConfig();
    ai_session::ScanPaths aiSessionScanPaths() const;
    Object aiSessionSnapshot() const;
    bool pollAiSessions(ULONGLONG now, bool force = false);
    im_aggregator::ImAggregator imAggregator;
    im_aggregator::ImUiaBodyCapturer imUiaCapturer;
    std::wstring imFeedback;
    ULONGLONG imFeedbackUntil = 0;
    void loadImAggregatorConfig();
    Object imAggregatorSnapshot() const;
    multi_monitor::MultiMonitorCoordinator multiMonitor;
    plugin_cards::PluginCardRegistry pluginCards;
    void loadMultiMonitorAndPluginConfig();
    void publishMultiMonitorPlan();
    Object multiMonitorSnapshot() const;
    Object pluginCardsSnapshot() const;
    Object clipboardSnapshot(std::wstring_view query = {}) const;
    unread_inbox::UnreadInbox unreadInbox;
    void loadUnreadInboxConfig();
    Object unreadInboxSnapshot(unread_inbox::InboxSource filter = unread_inbox::InboxSource::All) const;
    calendar_sync::CalendarSyncEngine calendarSync;
    struct CalendarSyncJobResult {
        bool ready = false;
        int64_t completedUtcSec = 0;
        std::vector<calendar_sync::CalendarSyncEngine::SourceFetchPayload> payloads;
    };
    std::mutex calendarSyncLock;
    CalendarSyncJobResult calendarSyncResult;
    std::unique_ptr<calendar_sync::WinHttpCalendarFetchAdapter> calendarFetchAdapter;
    std::jthread calendarSyncWorker;
    ULONGLONG nextCalendarPollTick = 0;
    std::string lastNotifiedCalendarOccId;
    void loadCalendarSyncConfig();
    void saveCalendarSyncConfigToObject(Object& target) const;
    void startCalendarSyncAsync(bool allowNetwork);
    bool pollCalendarSync();
    bool presentCalendarCard(View component, Activity& card) const;
    Object calendarSyncSnapshot() const;
    bool presentPluginCard(View component, Activity& card) const;
    bool reloadSettingsFromDisk();
    UpdaterService updater;
    struct Delivery {
        unsigned sequence;
        Text kind;
        Activity card;
        bool record;
        bool unread = false;
    };
    std::deque<Delivery> deliveries;
    unsigned sequence = 0, presenting = 0, mutedCues = 0, activeNoticeDeliverySeq = 0;
    Text activeNoticeHistoryId;
    bool activeNoticeInteracted = false;
    ULONGLONG nextPrune = 0;
    void track(View kind, const Activity& card, bool unread = false);
    bool allowAlerts() const;
    bool testPipe() const;
    MetricsSnapshot metrics;
    std::optional<bool> micState, touchpadState;
    bool deviceMonitoring = false;
    std::deque<Activity> deviceAlerts;
    uint64_t telemetryGeneration = 0;
    TelemetryWorker telemetry;
    TelemetryConfig buildTelemetryConfig() const;
    Weather weather;
    std::map<Text, Weather> otherCities;
    bool desktopGpu = false, desktopDisk = false, desktopNet = false, desktopAudio = false;
    void refreshWidgetSources();
    Volume desktopVolume;
    Text weatherCity() const;
    idle::Engine idleEngine;
    idle::Decision lastIdleDecision;
    std::vector<WirelessBattery> batteries;
    ULONGLONG residentSwitchAt = 0;
    unsigned residentSlot = 0;
    int hydrationDrankMl = 0;
    Text hydrationDate;
    Tasks tasks;
    Extensions extensions;
    Text extensionFeedbackId, extensionFeedback;
    a11y::AlertTimer extensionFeedbackTimer;
    Object config, centerSettings{nullptr}, pendingAction{nullptr}, resume{nullptr};
    Array monitors;
    Text selected = L"music", preferred, error, pendingPage, noticeKind;
    bool renderFaulted = false;
    Text renderFaultReason;
    unsigned renderFaultCount = 0;
    std::shared_ptr<const Artwork> lastCoverArt;
    Path lastCoverPath;
    unsigned coverSeq = 0;
    Activity notice;
    std::vector<Text> components;
    bool enabled = true, running = false, invalidSettings = false, dirtyTimers = false, updateChecked = false;
    shelf::ShelfStore shelfStore;
    bool shelfDragActive = false;
    Text shelfPrevSelected;
    ULONGLONG shelfStatusUntil = 0;
    struct ShelfTransferResult {
        bool ready = false;
        bool ok = true;
        std::vector<std::wstring> paths;
        std::wstring message;
        std::wstring error;
    };
    std::mutex shelfTransferLock;
    ShelfTransferResult shelfTransferResult;
    std::jthread shelfTransferWorker;
    Object shelfSnapshot() const;
    void loadShelf();
    void saveShelf();
    void pollShelfTransfer();
    void startShelfTransfer(std::vector<std::wstring> paths, Text targetFolder, shelf::DropAction action);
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
    double pendingId = 0, generation = 0;
    ULONGLONG lastTick = GetTickCount64(), lastPaint = 0, checkpoint = lastTick, nextReminder = 0;
    a11y::AlertTimer noticeTimer;
    a11y::TimingConfig timingConfig() const;
    void publish(bool animate = false);
    void persistSettings(const Object& value) const;
    void applyClipboardPolicy();
    void saveClipboardPins();
    void drainClipboardCaptured();
    void refreshDisplays();
    void rememberPosition();
    bool configure(View command, const Object& value);
    void startCenter(bool warm, View page = {});
    void showCenter(const Object& target);
    void session(bool lock, const Object& value, const Object& response);
    void preview(View command, const Object& value);
    Revisions revisions;
    uint64_t lastTasksRev = 0, lastRulesRev = 0, lastFocusRev = 0, lastNotifRev = 0;
    uint64_t mutationEpoch = 0;
    uint64_t lastObservedFingerprint = 0;
    bool hasObservedFingerprint = false;
    Object cachedCapabilities{nullptr};
    Text cachedCenterFrontend;
    ULONGLONG nextCenterCheck = 0;
    uint64_t centerStatChecks = 0;
    bool cachedSystemDark = false;
    ULONGLONG nextThemeCheck = 0;
    uint64_t themeQueries = 0;
    bool resolveSettingsDark(ULONGLONG now, bool force = false);
    const Text& resolveCenterFrontend(ULONGLONG now, bool force = false);
    void syncDomainRevisions();
    uint64_t computeStateFingerprint() const;
    void markSettingsChanged() {
        centerSettings = nullptr;
        ++revisions.settings;
        ++mutationEpoch;
    }
    void markWidgetsChanged() {
        ++revisions.widgets;
        ++mutationEpoch;
    }
    void markStateChanged() { ++mutationEpoch; }
};

std::string handleSettingsRequest(Settings& server, Model& model, std::string_view line, bool& exitRequested);
} // namespace island
