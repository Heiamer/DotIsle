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

// Agent 进程枚举（CreateToolhelp32Snapshot）门控与自适应退避常量（毫秒）
inline constexpr uint32_t kAgentProbeActiveMs = 500;
inline constexpr uint32_t kAgentProbeWarmMs = 1500;
inline constexpr uint32_t kAgentProbeSteadyMs = 3000;
inline constexpr uint32_t kAgentProbeSuppressedMs = 10000;

struct AgentProbeState {
    uint64_t nextPollMs = 0;
    uintptr_t lastForegroundHwnd = 0;
    uint32_t unchangedStreak = 0;
    bool wasLocked = false;
};

[[nodiscard]] bool shouldPollActiveAgents(
    const VisibilityState& visibility,
    uint64_t nowMs,
    uintptr_t foregroundHwnd,
    AgentProbeState& state) noexcept;

void recordActiveAgentProbeResult(
    const VisibilityState& visibility,
    uint64_t nowMs,
    uintptr_t foregroundHwnd,
    bool changed,
    AgentProbeState& state) noexcept;

[[nodiscard]] uint32_t computeOsdPollIntervalMs(
    uint64_t nowMs,
    uint64_t lastChangeMs,
    bool hasBaseline) noexcept;

} // namespace island::telemetry
