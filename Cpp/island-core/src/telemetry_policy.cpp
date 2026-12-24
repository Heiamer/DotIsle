#include "telemetry_policy.h"

#include <algorithm>

namespace island::telemetry {

ProbeDecision evaluateProbes(
    const VisibilityState& visibility,
    const FeatureFlags& flags) noexcept {
    ProbeDecision decision{};

    const bool allowWhenUnsuppressed = !visibility.suppressed();
    const bool visible = visibility.islandVisible();
    const bool wantDesktopMetrics = flags.desktopGpu || flags.desktopNet || flags.desktopDisk;

    // 1. Model::tick 岛内与桌面小组件硬件指标采样
    decision.sampleTickMetrics =
        (visible && flags.wantIslandMetrics) ||
        (allowWhenUnsuppressed && wantDesktopMetrics);
    if (decision.sampleTickMetrics) {
        decision.collectGpu = (visible && flags.wantIslandGpu) || (allowWhenUnsuppressed && flags.desktopGpu);
        decision.collectNet = (visible && flags.wantIslandNet) || (allowWhenUnsuppressed && flags.desktopNet);
        decision.collectDisk = (visible && flags.wantIslandDisk) || (allowWhenUnsuppressed && flags.desktopDisk);
        decision.collectMic = visible && flags.wantIslandMic;
    }

    // 2. Model::tick 30s 无线设备电量轮询
    decision.sampleDesktopBattery =
        visibility.production && allowWhenUnsuppressed && flags.showDevicesOrReminders;

    // 3. Model::tick 任务栏/侧边栏模式 1.5s 指标与 10s 无线设备电量轮询
    const bool isDockIdleMode =
        (visibility.dockMode == DockMode::Taskbar || visibility.dockMode == DockMode::Side);
    decision.sampleDockIdleMetrics = visibility.production && isDockIdleMode && visible;
    decision.sampleDockIdleBattery = decision.sampleDockIdleMetrics;

    // 4. Model::snapshot 硬件指标与音量查询（锁屏或全屏期间跳过，保留缓存或 -1）
    decision.sampleSnapshotMetrics = allowWhenUnsuppressed;
    decision.sampleSnapshotVolume = allowWhenUnsuppressed && flags.desktopAudio;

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
    uint32_t modelDelay = kDefaultIdleDelayMs;
    if (ctx.soundsActive) {
        modelDelay = kActiveSoundDelayMs;
    } else if (ctx.timerRunning || ctx.noticeActive) {
        modelDelay = kActiveTimerOrNoticeDelayMs;
    } else if (ctx.visibility.inStandby()) {
        modelDelay = kStandbyIdleDelayMs;
    }
    const uint32_t notifDelay = computeNotificationDelayMs(
        ctx.pendingNotificationListener,
        ctx.visibility.inStandby());
    return std::min(modelDelay, notifDelay);
}

uint32_t computeOsdPollIntervalMs(
    uint64_t nowMs,
    uint64_t lastChangeMs,
    bool hasBaseline) noexcept {
    if (!hasBaseline) {
        return kOsdActivePollMs;
    }
    if (lastChangeMs == 0) {
        return kOsdIdlePollMs;
    }
    if (nowMs < lastChangeMs) {
        return kOsdActivePollMs;
    }
    return (nowMs - lastChangeMs) < kOsdQuietThresholdMs
        ? kOsdActivePollMs
        : kOsdIdlePollMs;
}

} // namespace island::telemetry
