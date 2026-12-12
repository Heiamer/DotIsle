#pragma once
#include "store.h"
#include "system.h"
#include "tracking.h"
#include "notifications.h"
#include "devices.h"
#include "sound.h"
#include "quick.h"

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
    DeviceWatch devices;
    Sounds sounds;
    QuickBinding binding;
    struct Delivery { unsigned sequence; Text kind; Activity card; bool record; };
    std::deque<Delivery> deliveries;
    unsigned sequence = 0, presenting = 0, mutedCues = 0;
    ULONGLONG nextPrune = 0;
    void track(View kind,const Activity& card);
    bool allowAlerts() const;
    bool testPipe() const;
    SystemState system;
    Tasks tasks;
    Object config, centerSettings{nullptr}, pendingAction{nullptr}, resume{nullptr};
    Array monitors;
    Text selected = L"music", preferred, error, pendingPage, noticeKind;
    Activity notice;
    std::vector<Text> components;
    bool enabled = true, running = false, invalidSettings = false, dirtyTimers = false;
    double pendingId = 0, generation = 0;
    ULONGLONG lastTick = GetTickCount64(), lastPaint = 0, checkpoint = lastTick, noticeUntil = 0, nextReminder = 0;
    void publish(bool animate = false);
    void refreshDisplays();
    void rememberPosition();
    bool configure(View command,const Object& value);
    void showCenter(const Object& target);
    void session(bool lock,const Object& value,const Object& response);
    void preview(View command,const Object& value);
};
}
