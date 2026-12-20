#pragma once
#include "battery.h"
#include "devices.h"
#include "extensions.h"
#include "handles.h"
#include "system.h"
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace island {

struct MetricsSnapshot {
    int cpuPercent = -1;
    double cpuFreqGhz = -1.0;
    int memPercent = -1;
    double memUsedGib = -1.0;
    double memTotalGib = -1.0;
    int diskPercent = -1;
    int gpuPercent = -1;
    double gpuVramUsedGib = -1.0;
    double netRxKbps = -1.0;
    double netTxKbps = -1.0;
    double diskReadKbps = -1.0;
    double diskWriteKbps = -1.0;
    int hostBatteryPercent = -1;
    bool hostBatteryCharging = false;
    bool micMuted = false;
    int volumeLevel = -1;
    bool volumeMuted = false;
};

struct SystemEvent {
    std::wstring hint;
    std::optional<bool> microphone;
    std::optional<bool> touchpad;
};

struct TelemetrySnapshot {
    uint64_t generation = 0;
    MetricsSnapshot metrics;
    std::vector<WirelessBattery> batteries;
    std::optional<bool> microphone;
    std::optional<bool> touchpad;
    bool deviceMonitoring = false;
};

struct TelemetryEvents {
    std::deque<Activity> deviceAlerts;
    std::deque<SystemEvent> systemEvents;
    std::vector<Extensions::PluginPollResult> pluginUpdates;
};

struct TelemetryConfig {
    bool production = false;
    bool sampleMetrics = false;
    bool collectGpu = false;
    bool collectNet = false;
    bool collectDisk = false;
    bool collectMic = false;
    bool collectAudio = false;
    bool taskbarOrSide = false;
    bool sampleBatteries = false;
    ULONGLONG batteryIntervalMs = 30000;
    bool pollSystemState = false;
    DeviceConfig devices;
    std::vector<Extensions::PluginTarget> plugins;
    bool operator==(const TelemetryConfig&) const = default;
};

class TelemetryWorker {
public:
    struct Hooks {
        DeviceWatch::Scanner deviceScanner;
        std::function<std::vector<WirelessBattery>()> batterySampler;
    };

    TelemetryWorker() = default;
    ~TelemetryWorker();
    TelemetryWorker(const TelemetryWorker&) = delete;
    TelemetryWorker& operator=(const TelemetryWorker&) = delete;

    void start(HWND hostWindow, HANDLE externalStop, HANDLE notifyEvent, TelemetryConfig initialConfig,
               Hooks hooks = {});
    void stop();
    void updateConfig(TelemetryConfig nextConfig);
    void notifyDevicesChanged();
    void notifyDevicesReset();
    void requestMetricsRefresh(ULONGLONG durationMs = 3000);
    void requestImmediateMetrics();

    std::shared_ptr<const TelemetrySnapshot> snapshot() const;
    TelemetryEvents drainEvents();
    bool running() const { return thread.joinable(); }
    uint64_t wakeCountForTest() const noexcept { return loopWakeCount.load(std::memory_order_acquire); }

private:
    void run(HWND hostWindow, HANDLE externalStop, HANDLE notifyEvent, Hooks hooks);
    bool stopRequested(HANDLE externalStop) const;

    UniqueHandle localStop;
    UniqueHandle wakeEvent;
    std::mutex configLock;
    TelemetryConfig config;
    bool pendingDevicesDirty = false;
    bool pendingDevicesReset = false;
    bool pendingImmediateMetrics = false;
    ULONGLONG metricsDemandUntil = 0;

    std::atomic<std::shared_ptr<const TelemetrySnapshot>> latest;
    std::atomic<uint64_t> loopWakeCount{0};
    std::mutex eventsLock;
    TelemetryEvents pendingEvents;
    std::jthread thread;
};

} // namespace island
