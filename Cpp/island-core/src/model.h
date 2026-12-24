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
#include "sound.h"
#include "quick.h"
#include "ai_quota.h"
#include "ai_session.h"
#include "calendar_sync.h"
#include "updater.h"
#include "weather.h"
#include "file_shelf.h"
#include "clipboard_history.h"
#include "notification_inbox.h"
#include <map>

namespace island {
class Model {
public:
    Model(Settings& settings, HWND host);
    void dispatch(View command,const IJsonValue& payload,const Object& response);
    void snapshot(const Object& state);
    void tick();
    void input();
    void hotkey();
    void flush();
    void shutdown();
    DWORD delay() const;
private:
    Settings& server;
    HWND window;
    Path directory, center;
    Handle child{nullptr};
    Focus focus;
    Statistics stats;
    Rules automation;
    Notifications notifications;
    im::ImAggregator imAggregator;
    DeviceWatch devices;
    Sounds sounds;
    QuickBinding binding;
    AiQuotaMonitor quotaMonitor;
    ai_session::AiSessionTracker aiSessions;
    std::atomic<bool> aiSessionsDirty{false};
    calendar::CalendarSyncMonitor calendarSync;
    ULONGLONG lastCalendarTick = 0;
    bool hasActiveCalendar = false;
    UpdaterService updater;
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
    SystemMetrics metrics;
    Weather weather;
    std::map<Text,Weather> otherCities;
    bool desktopGpu = false, desktopDisk = false, desktopNet = false, desktopAudio = false;
    void refreshWidgetSources();
    Volume desktopVolume;
    ULONGLONG nextVolume = 0;
    Text weatherCity() const;
    idle::Engine idleEngine;
    idle::Decision lastIdleDecision;
    std::vector<WirelessBattery> batteries;
    ULONGLONG nextBattery = 0, residentSwitchAt = 0, nextIdlePoll = 0;
    ULONGLONG nextDockBattery = 0;
    unsigned residentSlot = 0;
    int hydrationDrankMl = 0;
    Text hydrationDate;
    Tasks tasks;
    Extensions extensions;
    plugin_cards::Registry pluginCards;
    void configurePluginCards();
    Text extensionFeedbackId, extensionFeedback;
    ULONGLONG extensionFeedbackUntil = 0;
    Object config, centerSettings{nullptr}, pendingAction{nullptr}, resume{nullptr};
    Array monitors;
    Text selected = L"music", preferred, error, pendingPage, noticeKind, shelfPrevSelected;
    bool shelfDragHover = false;
    std::shared_ptr<const Artwork> lastCoverArt;
    Path lastCoverPath;
    unsigned coverSeq = 0;
    Activity notice;
    std::vector<Text> components;
    bool enabled = true, running = false, invalidSettings = false, dirtyTimers = false, updateChecked = false;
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
    ULONGLONG lastTick = GetTickCount64(), lastPaint = 0, checkpoint = lastTick, noticeUntil = 0, nextReminder = 0;
    void publish(bool animate = false);
    void markStateChanged();
    bool reloadSettings(Text* outError = nullptr);
    bool saveSettings(const Object& next) const;
    void refreshDisplays();
    void rememberPosition();
    bool configure(View command,const Object& value);
    void startCenter(bool warm);
    void showCenter(const Object& target);
    void session(bool lock,const Object& value,const Object& response);
    void preview(View command,const Object& value);
};
}
