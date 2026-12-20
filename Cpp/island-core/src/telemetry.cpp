#include "telemetry.h"
#include <roapi.h>
#include <algorithm>
#include <cmath>
#include <map>

namespace island {
namespace {

bool metricsChanged(const MetricsSnapshot& prev, const MetricsSnapshot& next) {
    return prev.cpuPercent != next.cpuPercent || prev.memPercent != next.memPercent ||
           prev.gpuPercent != next.gpuPercent || prev.diskPercent != next.diskPercent ||
           prev.hostBatteryPercent != next.hostBatteryPercent || prev.hostBatteryCharging != next.hostBatteryCharging ||
           prev.micMuted != next.micMuted || prev.volumeLevel != next.volumeLevel ||
           prev.volumeMuted != next.volumeMuted || std::abs(prev.netRxKbps - next.netRxKbps) > 0.2 ||
           std::abs(prev.netTxKbps - next.netTxKbps) > 0.2 || std::abs(prev.diskReadKbps - next.diskReadKbps) > 0.2 ||
           std::abs(prev.diskWriteKbps - next.diskWriteKbps) > 0.2;
}

MetricsSnapshot captureMetrics(const SystemMetrics& m, const Volume& v, bool includeVolume) {
    MetricsSnapshot out;
    out.cpuPercent = m.cpuPercent;
    out.cpuFreqGhz = m.cpuFreqGhz;
    out.memPercent = m.memPercent;
    out.memUsedGib = m.memUsedGib;
    out.memTotalGib = m.memTotalGib;
    out.diskPercent = m.diskPercent;
    out.gpuPercent = m.gpuPercent;
    out.gpuVramUsedGib = m.gpuVramUsedGib;
    out.netRxKbps = m.netRxKbps;
    out.netTxKbps = m.netTxKbps;
    out.diskReadKbps = m.diskReadKbps;
    out.diskWriteKbps = m.diskWriteKbps;
    out.hostBatteryPercent = m.hostBatteryPercent;
    out.hostBatteryCharging = m.hostBatteryCharging;
    out.micMuted = m.micMuted;
    if (includeVolume) {
        out.volumeLevel = v.level;
        out.volumeMuted = v.muted;
    }
    return out;
}

DWORD clampWait(DWORD current, ULONGLONG now, ULONGLONG due) {
    DWORD remaining = due > now ? static_cast<DWORD>(std::min<ULONGLONG>(due - now, 60000ULL)) : 0;
    return current == INFINITE ? remaining : std::min(current, remaining);
}

constexpr ULONGLONG kMinBatteryIntervalMs = 1000ULL;

struct PluginStampState {
    Path path;
    Extensions::FileStamp manifest;
    Extensions::FileStamp state;
    bool hasStamp = false;
};

} // namespace

TelemetryWorker::~TelemetryWorker() {
    stop();
}

void TelemetryWorker::start(HWND hostWindow, HANDLE externalStop, HANDLE notifyEvent, TelemetryConfig initialConfig,
                            Hooks hooks) {
    stop();
    {
        std::scoped_lock lock(configLock);
        localStop.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        wakeEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        config = std::move(initialConfig);
        pendingDevicesDirty = false;
        pendingDevicesReset = false;
        pendingImmediateMetrics = false;
        metricsDemandUntil = 0;
    }
    latest.store(std::make_shared<const TelemetrySnapshot>(), std::memory_order_release);
    loopWakeCount.store(0, std::memory_order_release);
    thread = std::jthread([this, hostWindow, externalStop, notifyEvent, hooks = std::move(hooks)]() mutable {
        auto init = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            if (SUCCEEDED(init) || init == RPC_E_CHANGED_MODE) {
                run(hostWindow, externalStop, notifyEvent, std::move(hooks));
            }
        } catch (...) {}
        if (SUCCEEDED(init)) RoUninitialize();
    });
}

void TelemetryWorker::stop() {
    {
        std::scoped_lock lock(configLock);
        if (localStop) SetEvent(localStop.get());
    }
    if (thread.joinable()) {
        thread.request_stop();
        thread.join();
    }
    {
        std::scoped_lock lock(configLock);
        localStop.reset();
        wakeEvent.reset();
    }
}

void TelemetryWorker::updateConfig(TelemetryConfig nextConfig) {
    std::scoped_lock lock(configLock);
    if (config != nextConfig) {
        config = std::move(nextConfig);
        if (wakeEvent) SetEvent(wakeEvent.get());
    }
}

void TelemetryWorker::notifyDevicesChanged() {
    std::scoped_lock lock(configLock);
    pendingDevicesDirty = true;
    if (wakeEvent) SetEvent(wakeEvent.get());
}

void TelemetryWorker::notifyDevicesReset() {
    std::scoped_lock lock(configLock);
    pendingDevicesReset = true;
    if (wakeEvent) SetEvent(wakeEvent.get());
}

void TelemetryWorker::requestMetricsRefresh(ULONGLONG durationMs) {
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG target = now + durationMs;
    std::scoped_lock lock(configLock);
    const bool expired = (metricsDemandUntil <= now);
    if (expired || target > metricsDemandUntil + 500) {
        metricsDemandUntil = target;
        if (expired && wakeEvent) SetEvent(wakeEvent.get());
    }
}

void TelemetryWorker::requestImmediateMetrics() {
    std::scoped_lock lock(configLock);
    pendingImmediateMetrics = true;
    if (wakeEvent) SetEvent(wakeEvent.get());
}

std::shared_ptr<const TelemetrySnapshot> TelemetryWorker::snapshot() const {
    return latest.load(std::memory_order_acquire);
}

TelemetryEvents TelemetryWorker::drainEvents() {
    TelemetryEvents out;
    std::scoped_lock lock(eventsLock);
    out.deviceAlerts.swap(pendingEvents.deviceAlerts);
    out.systemEvents.swap(pendingEvents.systemEvents);
    out.pluginUpdates.swap(pendingEvents.pluginUpdates);
    return out;
}

bool TelemetryWorker::stopRequested(HANDLE externalStop) const {
    if (localStop) {
        const DWORD res = WaitForSingleObject(localStop.get(), 0);
        if (res == WAIT_OBJECT_0 || res == WAIT_FAILED) return true;
    }
    if (externalStop) {
        const DWORD res = WaitForSingleObject(externalStop, 0);
        if (res == WAIT_OBJECT_0 || res == WAIT_FAILED) return true;
    }
    return false;
}

void TelemetryWorker::run(HWND hostWindow, HANDLE externalStop, HANDLE notifyEvent, Hooks hooks) {
    // All COM/PDH-owning pollers live in this stack frame so they release before RoUninitialize().
    SystemState sysState;
    SystemMetrics sysMetrics;
    DeviceWatch devWatch;
    Volume volume;
    if (hooks.deviceScanner) devWatch.setScanner(std::move(hooks.deviceScanner));

    std::vector<WirelessBattery> curBatteries;
    std::map<Text, PluginStampState> pluginStamps;
    TelemetrySnapshot published;
    uint64_t generation = 0;

    bool initialMetricsDone = false;
    ULONGLONG nextMetrics = 0;
    ULONGLONG nextVolume = 0;
    ULONGLONG nextBattery = 0;
    ULONGLONG nextPlugins = 0;

    while (!stopRequested(externalStop)) {
        TelemetryConfig cfg;
        bool doDirty = false;
        bool doReset = false;
        bool doImmediateMetrics = false;
        ULONGLONG demandUntil = 0;
        {
            std::scoped_lock lock(configLock);
            cfg = config;
            doDirty = std::exchange(pendingDevicesDirty, false);
            doReset = std::exchange(pendingDevicesReset, false);
            doImmediateMetrics = std::exchange(pendingImmediateMetrics, false);
            demandUntil = metricsDemandUntil;
        }

        const ULONGLONG now = GetTickCount64();
        loopWakeCount.fetch_add(1, std::memory_order_relaxed);
        std::deque<Activity> newDeviceAlerts;
        std::deque<SystemEvent> newSystemEvents;
        std::vector<Extensions::PluginPollResult> newPluginUpdates;

        // 1. Device watch (event-driven, zero 3-second fallback timer)
        if (doReset) devWatch.stop();
        if (doDirty) devWatch.dirty(now);
        devWatch.poll(hostWindow, cfg.devices, now);
        while (!devWatch.queue.alerts.empty()) {
            newDeviceAlerts.push_back(std::move(devWatch.queue.alerts.front()));
            devWatch.queue.alerts.pop_front();
        }
        if (stopRequested(externalStop)) break;

        // 2. System metrics & desktop volume (COM/PDH cached on worker thread)
        const bool metricsDemanded = now < demandUntil;
        const bool metricsActive =
            !initialMetricsDone || cfg.sampleMetrics || cfg.taskbarOrSide || metricsDemanded || doImmediateMetrics;
        const ULONGLONG metricsPeriod =
            (cfg.sampleMetrics || metricsDemanded) ? 1000ULL : (cfg.taskbarOrSide ? 1500ULL : 1000ULL);
        if (metricsActive && (doImmediateMetrics || !initialMetricsDone || now >= nextMetrics)) {
            if (doImmediateMetrics || !initialMetricsDone) sysMetrics.nextSample = 0;
            const bool wantGpu = cfg.collectGpu;
            const bool wantNet = cfg.collectNet || cfg.taskbarOrSide;
            const bool wantDisk = cfg.collectDisk;
            const bool wantMic = cfg.collectMic;
            sysMetrics.sample(now, wantGpu, wantNet, wantDisk, wantMic);
            initialMetricsDone = true;
            nextMetrics = now + metricsPeriod;
        }
        if (cfg.collectAudio && now >= nextVolume) {
            volume.sample(sysMetrics.audioEnumerator);
            nextVolume = now + 1000;
        }
        if (stopRequested(externalStop)) break;

        // 3. Wireless batteries (PnP + Bluetooth enumeration on worker thread)
        if (cfg.production && cfg.sampleBatteries && now >= nextBattery) {
            const ULONGLONG batteryInterval = std::max<ULONGLONG>(cfg.batteryIntervalMs, kMinBatteryIntervalMs);
            nextBattery = now + batteryInterval;
            curBatteries = hooks.batterySampler ? hooks.batterySampler() : queryWirelessBatteries();
        }
        if (stopRequested(externalStop)) break;

        // 4. System state (mic mute + touchpad registry, cached IMMDeviceEnumerator)
        if (cfg.pollSystemState) {
            if (now >= sysState.next) {
                auto hint = sysState.poll(true);
                if (!hint.empty()) {
                    newSystemEvents.push_back(SystemEvent{std::move(hint), sysState.microphone, sysState.touchpad});
                }
            }
        } else if (sysState.microphone || sysState.touchpad || sysState.audioEnumerator) {
            sysState.poll(false);
        }
        if (stopRequested(externalStop)) break;

        // 5. Plugin files (stat mtime + size, skip unchanged reads/parsing)
        {
            std::map<Text, PluginStampState> nextStamps;
            for (const auto& target : cfg.plugins) {
                auto it = pluginStamps.find(target.id);
                if (it != pluginStamps.end() && it->second.path == target.path) {
                    nextStamps.emplace(target.id, std::move(it->second));
                } else {
                    nextStamps.emplace(target.id, PluginStampState{target.path, target.manifestStamp, target.stateStamp,
                                                                   target.hasStamp});
                }
            }
            pluginStamps = std::move(nextStamps);
            if (!cfg.plugins.empty() && now >= nextPlugins) {
                nextPlugins = now + 1000;
                for (const auto& target : cfg.plugins) {
                    if (stopRequested(externalStop)) break;
                    auto& st = pluginStamps.at(target.id);
                    Extensions::PluginPollResult res;
                    if (Extensions::pollPlugin(target, st.manifest, st.state, st.hasStamp, res)) {
                        newPluginUpdates.push_back(std::move(res));
                    }
                }
            }
        }
        if (stopRequested(externalStop)) break;

        // 6. Publish immutable snapshot and wake IPC thread only when values changed
        const MetricsSnapshot nextMetricsSnap = captureMetrics(sysMetrics, volume, cfg.collectAudio);
        const bool snapChanged = published.generation == 0 || metricsChanged(published.metrics, nextMetricsSnap) ||
                                 curBatteries != published.batteries || sysState.microphone != published.microphone ||
                                 sysState.touchpad != published.touchpad ||
                                 devWatch.active() != published.deviceMonitoring;
        const bool hasEvents = !newDeviceAlerts.empty() || !newSystemEvents.empty() || !newPluginUpdates.empty();

        if (snapChanged || hasEvents) {
            if (snapChanged) {
                published.generation = ++generation;
                published.metrics = nextMetricsSnap;
                published.batteries = curBatteries;
                published.microphone = sysState.microphone;
                published.touchpad = sysState.touchpad;
                published.deviceMonitoring = devWatch.active();
                latest.store(std::make_shared<const TelemetrySnapshot>(published), std::memory_order_release);
            }
            if (hasEvents) {
                std::scoped_lock lock(eventsLock);
                for (auto& alert : newDeviceAlerts) {
                    if (pendingEvents.deviceAlerts.size() >= 8) pendingEvents.deviceAlerts.pop_front();
                    pendingEvents.deviceAlerts.push_back(std::move(alert));
                }
                for (auto& ev : newSystemEvents) {
                    if (pendingEvents.systemEvents.size() >= 8) pendingEvents.systemEvents.pop_front();
                    pendingEvents.systemEvents.push_back(std::move(ev));
                }
                for (auto& upd : newPluginUpdates) {
                    auto existing = std::ranges::find_if(pendingEvents.pluginUpdates,
                                                         [&](const auto& item) { return item.id == upd.id; });
                    if (existing != pendingEvents.pluginUpdates.end())
                        *existing = std::move(upd);
                    else
                        pendingEvents.pluginUpdates.push_back(std::move(upd));
                }
            }
            if (notifyEvent) SetEvent(notifyEvent);
        }

        // 7. Sleep until next due poll, config change, device event, or stop signal
        const ULONGLONG after = GetTickCount64();
        DWORD waitMs = INFINITE;
        if (auto due = devWatch.nextDue()) waitMs = clampWait(waitMs, after, *due);
        if (cfg.sampleMetrics || cfg.taskbarOrSide || after < demandUntil)
            waitMs = clampWait(waitMs, after, nextMetrics);
        if (cfg.collectAudio) waitMs = clampWait(waitMs, after, nextVolume);
        if (cfg.production && cfg.sampleBatteries) waitMs = clampWait(waitMs, after, nextBattery);
        if (cfg.pollSystemState) waitMs = clampWait(waitMs, after, sysState.next);
        if (!cfg.plugins.empty()) waitMs = clampWait(waitMs, after, nextPlugins);

        HANDLE handles[3]{};
        DWORD count = 0;
        DWORD localStopIdx = WAIT_FAILED;
        DWORD externalStopIdx = WAIT_FAILED;
        if (localStop) {
            localStopIdx = count;
            handles[count++] = localStop.get();
        }
        if (wakeEvent) {
            handles[count++] = wakeEvent.get();
        }
        if (externalStop) {
            externalStopIdx = count;
            handles[count++] = externalStop;
        }
        if (count == 0) break;
        DWORD waited = WaitForMultipleObjects(count, handles, FALSE, waitMs);
        if (waited == WAIT_FAILED) break;
        if ((localStopIdx != WAIT_FAILED && waited == WAIT_OBJECT_0 + localStopIdx) ||
            (externalStopIdx != WAIT_FAILED && waited == WAIT_OBJECT_0 + externalStopIdx)) {
            break;
        }
    }

    devWatch.stop();
    sysState.releaseAudioCache();
    sysMetrics.releaseAudioCache();
}

} // namespace island
