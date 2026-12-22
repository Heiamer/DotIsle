#pragma once
#include "store.h"
#include "devices_scheduler.h"
#include <map>

namespace island {
struct DeviceEntry {
    DeviceKind kind;
    Text label;
};
using Devices = std::map<Text,DeviceEntry>;

struct DeviceQueue {
    Devices baseline;
    std::deque<Activity> alerts;
    void reconcile(Devices current,bool disconnect);
};

struct DeviceWatch {
    DeviceWatch();
    ~DeviceWatch();
    void stop();
    void dirty();
    void poll(HWND window,const Object& settings,bool active,ULONGLONG now);
    bool active() const { return listener!=nullptr; }
    DeviceQueue queue;
private:
    void dispatchDue(ULONGLONG now);
    struct Listener;
    std::unique_ptr<Listener> listener;
    device_hotplug::HotplugScheduler scheduler;
    device_hotplug::AsyncScanRunner<Devices> runner;
    ULONGLONG backoffUntil = 0;
};
Activity deviceCard(DeviceKind kind,View label,bool connected);
DeviceKind previewKind(View key);
}
