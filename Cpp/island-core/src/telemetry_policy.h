#pragma once

#include <cstdint>

namespace island::telemetry {

// 模型与通知线程调度间隔常量（毫秒）
inline constexpr uint32_t kActiveSoundDelayMs = 50;
inline constexpr uint32_t kActiveTimerOrNoticeDelayMs = 100;
inline constexpr uint32_t kPendingNotificationDelayMs = 50;
inline constexpr uint32_t kDefaultIdleDelayMs = 1000;
inline constexpr uint32_t kStandbyIdleDelayMs = 5000;

// 系统状态提示（OSD）轮询间隔常量（毫秒）
inline constexpr uint32_t kOsdActivePollMs = 700;
// 1000ms 模型 tick 网格下 2500ms 会被量化为 3000ms；2000ms 对齐为 2s，
// 兼顾静音 OSD 空闲检测延迟与快速切换漏检窗口
inline constexpr uint32_t kOsdIdlePollMs = 2000;
inline constexpr uint64_t kOsdQuietThresholdMs = 10000;

enum class DockMode : uint8_t {
    Top = 0,
    Taskbar = 1,
    Side = 2,
};

struct VisibilityState {
    bool enabled = true;
    bool manualHidden = false;
    bool locked = false;
    // 表示全屏抑制（岛被全屏策略隐藏）而非裸前台全屏
    bool fullscreen = false;
    // 桌面小组件指标/音量/电量遥测仍有活跃消费者
    bool desktopConsumersActive = false;
    bool production = true;
    DockMode dockMode = DockMode::Top;

    [[nodiscard]] constexpr bool suppressed() const noexcept {
        return locked || fullscreen;
    }

    [[nodiscard]] constexpr bool islandVisible() const noexcept {
        return enabled && !manualHidden && !locked && !fullscreen;
    }

    [[nodiscard]] constexpr bool inStandby() const noexcept {
        return locked || fullscreen || !enabled || manualHidden;
    }
};

struct FeatureFlags {
    bool wantIslandMetrics = false;
    bool wantIslandGpu = false;
    bool wantIslandNet = false;
    bool wantIslandDisk = false;
    bool wantIslandMic = false;

    bool desktopGpu = false;
    bool desktopNet = false;
    bool desktopDisk = false;
    bool desktopAudio = false;
    bool desktopBattery = false;

    // 灵动岛常驻无线设备展示（仅在灵动岛真实可见时触发 30s 无线电量轮询）
    bool showResidentDevices = false;
    // 设备插拔事件提醒（由事件驱动，不应触发后台 30s 蓝牙电量轮询）
    bool deviceRemindersEnabled = false;
    // 兼容旧字段：等同于 showResidentDevices（不再包含仅事件驱动的 DeviceRemindersEnabled）
    bool showDevicesOrReminders = false;

    bool osdEnabled = false;
    bool micHintEnabled = true;
    bool touchpadHintEnabled = true;
};

struct ProbeDecision {
    // Model::tick 桌面小组件 / 灵动岛硬件采样门控
    bool sampleTickMetrics = false;
    bool collectGpu = false;
    bool collectNet = false;
    bool collectDisk = false;
    bool collectMic = false;

    // Model::tick 30s 无线设备电量轮询门控
    bool sampleDesktopBattery = false;

    // Model::tick 任务栏/侧边栏模式 1.5s 指标采样与 10s 无线设备电量轮询门控
    bool sampleDockIdleMetrics = false;
    bool sampleDockIdleBattery = false;

    // Model::snapshot 硬件指标与桌面音量采样门控
    bool sampleSnapshotMetrics = false;
    bool sampleSnapshotVolume = false;

    // SystemState::poll OSD 轮询门控与子开关
    bool pollOsd = false;
    bool pollOsdMic = false;
    bool pollOsdTouchpad = false;
};

struct DelayContext {
    VisibilityState visibility{};
    bool soundsActive = false;
    bool timerRunning = false;
    bool noticeActive = false;
    bool pendingNotificationListener = false;
};

[[nodiscard]] ProbeDecision evaluateProbes(
    const VisibilityState& visibility,
    const FeatureFlags& flags) noexcept;

[[nodiscard]] uint32_t computeNotificationDelayMs(
    bool pendingListener,
    bool standby) noexcept;

[[nodiscard]] uint32_t computeModelDelayMs(
    const DelayContext& ctx) noexcept;

// 进程快照（CreateToolhelp32Snapshot）节流常量（毫秒）
inline constexpr uint64_t kAgentSnapshotActiveIntervalMs = 5000;
inline constexpr uint64_t kAgentSnapshotMinCooldownMs = 2000;

[[nodiscard]] uint32_t computeOsdPollIntervalMs(
    uint64_t nowMs,
    uint64_t lastChangeMs,
    bool hasBaseline) noexcept;

[[nodiscard]] bool shouldTakeAgentProcessSnapshot(
    uint64_t nowMs,
    uint64_t lastSnapshotMs,
    bool foregroundChanged,
    bool standby) noexcept;

} // namespace island::telemetry
