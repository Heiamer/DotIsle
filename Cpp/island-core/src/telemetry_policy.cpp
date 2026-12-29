#include "telemetry_policy.h"

#include <algorithm>

namespace island::telemetry {

ProbeDecision evaluateProbes(
    const VisibilityState& visibility,
    const FeatureFlags& flags) noexcept {
    ProbeDecision decision{};

    // 桌面小组件在副屏上可能仍然可见：仅锁屏才跳过桌面采样，
    // 岛内采样与 OSD 则按真实可见性（含全屏抑制/手动隐藏/禁用）门控
    const bool desktopAllowed = !visibility.locked;
    const bool visible = visibility.islandVisible();
    const bool wantDesktopMetrics = flags.desktopGpu || flags.desktopNet || flags.desktopDisk;

    // 1. Model::tick 岛内与桌面小组件硬件指标采样
    decision.sampleTickMetrics =
        (visible && flags.wantIslandMetrics) ||
        (desktopAllowed && wantDesktopMetrics);
    if (decision.sampleTickMetrics) {
        decision.collectGpu = (visible && flags.wantIslandGpu) || (desktopAllowed && flags.desktopGpu);
        decision.collectNet = (visible && flags.wantIslandNet) || (desktopAllowed && flags.desktopNet);
        decision.collectDisk = (visible && flags.wantIslandDisk) || (desktopAllowed && flags.desktopDisk);
        decision.collectMic = visible && flags.wantIslandMic;
    }

    // 2. Model::tick 30s 无线设备电量轮询：
    // 仅在存在可见的灵动岛常驻设备展示（岛可见）或未锁屏桌面电量/无线小组件时轮询；
    // 纯事件驱动的 DeviceRemindersEnabled 不再在全屏/隐藏/禁用态触发 30s 蓝牙枚举。
    const bool wantIslandResidentDevices = flags.showResidentDevices || flags.showDevicesOrReminders;
    decision.sampleDesktopBattery =
        visibility.production &&
        ((visible && wantIslandResidentDevices) || (desktopAllowed && flags.desktopBattery));

    // 3. Model::tick 任务栏/侧边栏模式 1.5s 指标与 10s 无线设备电量轮询
    const bool isDockIdleMode =
        (visibility.dockMode == DockMode::Taskbar || visibility.dockMode == DockMode::Side);
    decision.sampleDockIdleMetrics = visibility.production && isDockIdleMode && visible;
    decision.sampleDockIdleBattery = decision.sampleDockIdleMetrics;

    // 4. Model::snapshot 硬件指标与音量查询（锁屏期间跳过，保留缓存或 -1）
    decision.sampleSnapshotMetrics = desktopAllowed;
    decision.sampleSnapshotVolume = desktopAllowed && flags.desktopAudio;

    // 5. SystemState::poll OSD 轮询（按总开关、可见性与麦克风/触控板子开关独立门控）
    const bool anyOsdHintEnabled = flags.micHintEnabled || flags.touchpadHintEnabled;
    decision.pollOsd = visibility.production && visible && flags.osdEnabled && anyOsdHintEnabled;
    decision.pollOsdMic = decision.pollOsd && flags.micHintEnabled;
    decision.pollOsdTouchpad = decision.pollOsd && flags.touchpadHintEnabled;

    return decision;
}

uint32_t computeNotificationDelayMs(
    bool pendingListener,
    bool standby) noexcept {
    if (pendingListener) {
        return kPendingNotificationDelayMs;
    }
    return standby ? kStandbyIdleDelayMs : kDefaultIdleDelayMs;
}

uint32_t computeModelDelayMs(const DelayContext& ctx) noexcept {
    // 有桌面小组件活跃消费者且未锁屏时，即使岛被隐藏/全屏抑制也保持 1s 待机节拍
    const bool standbyDelay = ctx.visibility.inStandby() &&
        (ctx.visibility.locked || !ctx.visibility.desktopConsumersActive);
    uint32_t modelDelay = kDefaultIdleDelayMs;
    if (ctx.soundsActive) {
        modelDelay = kActiveSoundDelayMs;
    } else if (ctx.timerRunning || ctx.noticeActive) {
        modelDelay = kActiveTimerOrNoticeDelayMs;
    } else if (standbyDelay) {
        modelDelay = kStandbyIdleDelayMs;
    }
    const uint32_t notifDelay = computeNotificationDelayMs(
        ctx.pendingNotificationListener,
        standbyDelay);
    return std::min(modelDelay, notifDelay);
}

uint32_t computeOsdPollIntervalMs(
    uint64_t nowMs,
    uint64_t lastChangeMs,
    bool hasBaseline) noexcept {
    if (!hasBaseline || lastChangeMs == 0 || nowMs < lastChangeMs) {
        return kOsdActivePollMs;
    }
    return (nowMs - lastChangeMs) < kOsdQuietThresholdMs
        ? kOsdActivePollMs
        : kOsdIdlePollMs;
}

bool shouldTakeAgentProcessSnapshot(
    uint64_t nowMs,
    uint64_t lastSnapshotMs,
    bool foregroundChanged,
    bool standby) noexcept {
    if (standby) {
        return false;
    }
    if (lastSnapshotMs == 0 || nowMs < lastSnapshotMs) {
        return true;
    }
    const uint64_t elapsed = nowMs - lastSnapshotMs;
    if (foregroundChanged && elapsed >= kAgentSnapshotMinCooldownMs) {
        return true;
    }
    return elapsed >= kAgentSnapshotActiveIntervalMs;
}

} // namespace island::telemetry
