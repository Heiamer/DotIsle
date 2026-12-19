#pragma once
#include <windows.h>
#include <optional>
#include <string>

namespace island {
struct SystemState {
    std::optional<bool> microphone, touchpad;
    std::wstring inputDevice;
    ULONGLONG next = 0;
    void* audioEnumerator = nullptr;
    SystemState() = default;
    ~SystemState();
    SystemState(const SystemState&) = delete;
    SystemState& operator=(const SystemState&) = delete;
    void releaseAudioCache();
    std::wstring poll(bool enabled);
};

// 常驻硬件遥测与麦克风采集（按需采样、零空转）
struct SystemMetrics {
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
    bool micInUse = false;

    ULONGLONG lastIdle = 0, lastKernel = 0, lastUser = 0;
    ULONGLONG lastNetTick = 0, lastNetRxBytes = 0, lastNetTxBytes = 0;
    ULONGLONG nextSample = 0;
    ULONGLONG nextMicCheck = 0;

    // PDH 懒加载句柄（opaque void* 避免头文件污染）
    void* pdhQuery = nullptr;
    void* pdhGpuUtil = nullptr;
    void* pdhGpuMem = nullptr;
    void* pdhIdle = nullptr;
    void* pdhDiskRead = nullptr;
    void* pdhDiskWrite = nullptr;
    void* audioEnumerator = nullptr;
    bool pdhInitTried = false;
    bool pdhDiskAttached = false;

    SystemMetrics() = default;
    ~SystemMetrics();
    SystemMetrics(const SystemMetrics&) = delete;
    SystemMetrics& operator=(const SystemMetrics&) = delete;
    void releaseAudioCache();
    void sample(ULONGLONG now, bool collectGpu = false, bool collectNet = false, bool collectDisk = false,
                bool collectMic = false);
    bool toggleMicMute();
};

struct Volume {
    int level = -1;
    bool muted = false;
    void apply(int delta = 0, bool toggle = false);
    void sample(void*& cachedEnumerator);
};
} // namespace island
