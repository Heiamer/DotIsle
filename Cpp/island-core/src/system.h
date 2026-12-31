#pragma once
#include "async_telemetry.h"
#include "audio_output_core.h"
#include <windows.h>
#include <optional>
#include <string>

namespace island {
struct SystemState {
    std::optional<bool> microphone, touchpad;
    std::wstring inputDevice;
    ULONGLONG next = 0;
    ULONGLONG lastChange = 0;
    bool baselineReady = false;
    std::wstring poll(bool enabled, bool micEnabled = true, bool touchpadEnabled = true);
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
    ULONGLONG lastCpuSampleTick = 0;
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
    bool pdhInitTried = false;
    bool pdhDiskAttached = false;

    ~SystemMetrics();
    void sample(ULONGLONG now, bool collectGpu = false, bool collectNet = false, bool collectDisk = false, bool collectMic = false);
    async_telemetry::SystemMetricsSnapshot exportSnapshot(ULONGLONG sampledAtMs = 0) const noexcept;
    bool toggleMicMute();
};

bool toggleSystemMicMute(bool& outMuted);

struct Volume {
    int level = -1;
    bool muted = false;
    void apply(int delta = 0, bool toggle = false);
    bool setLevel(int levelPct);
};

// 返回基于 CoreAudio + IPolicyConfig 的默认音频输出设备枚举与切换调度器。
audio_output::AudioOutputDispatcher makeWin32AudioOutputDispatcher();
}
