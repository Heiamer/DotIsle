#pragma once
#include "store.h"
#include <array>
#include <functional>
#include <map>
#include <optional>

namespace island {
struct DeviceEntry {
    DeviceKind kind;
    Text label;
};
using Devices = std::map<Text, DeviceEntry>;

struct DeviceConfig {
    bool active = false;
    bool remindersEnabled = false;
    bool disconnectEnabled = false;
    std::array<bool, 9> kinds{};
    bool operator==(const DeviceConfig&) const = default;
    static DeviceConfig fromSettings(const Object& settings, bool active);
};

struct DeviceQueue {
    Devices baseline;
    std::deque<Activity> alerts;
    void reconcile(Devices current, bool disconnect);
};

struct DeviceWatch {
    using Scanner = std::function<bool(Devices&)>;
    DeviceWatch();
    ~DeviceWatch();
    void stop();
    void dirty(ULONGLONG now = GetTickCount64());
    void poll(HWND window, const DeviceConfig& config, ULONGLONG now);
    void poll(HWND window, const Object& settings, bool active, ULONGLONG now);
    bool active() const { return listener != nullptr; }
    std::optional<ULONGLONG> nextDue() const { return due; }
    uint64_t scanCount() const { return scans; }
    void setScanner(Scanner scanner) { customScanner = std::move(scanner); }
    DeviceQueue queue;

private:
    struct Listener;
    std::unique_ptr<Listener> listener;
    std::optional<ULONGLONG> due;
    uint64_t scans = 0;
    Scanner customScanner;
};
Activity deviceCard(DeviceKind kind, View label, bool connected);
DeviceKind previewKind(View key);
} // namespace island
