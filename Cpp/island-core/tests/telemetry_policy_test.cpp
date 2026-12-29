#include "telemetry_policy.h"

#include <cstdint>
#include <cstdio>

using namespace island::telemetry;

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_passed;                                                        \
        } else {                                                               \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));     \
            ++g_failed;                                                        \
        }                                                                      \
    } while (0)

FeatureFlags makeAllEnabledFlags() {
    FeatureFlags flags{};
    flags.wantIslandMetrics = true;
    flags.wantIslandGpu = true;
    flags.wantIslandNet = true;
    flags.wantIslandDisk = true;
    flags.wantIslandMic = true;
    flags.desktopGpu = true;
    flags.desktopNet = true;
    flags.desktopDisk = true;
    flags.desktopAudio = true;
    flags.desktopBattery = true;
    flags.showResidentDevices = true;
    flags.deviceRemindersEnabled = true;
    flags.showDevicesOrReminders = true;
    flags.osdEnabled = true;
    flags.micHintEnabled = true;
    flags.touchpadHintEnabled = true;
    return flags;
}

void testCleanColdStart() {
    VisibilityState vis{};
    FeatureFlags flags{};
    const auto d = evaluateProbes(vis, flags);

    CHECK(!vis.suppressed(), "cold start is not suppressed");
    CHECK(vis.islandVisible(), "cold start island is visible");
    CHECK(!vis.inStandby(), "cold start is not in standby");
    CHECK(!d.sampleTickMetrics, "cold start with no metric widgets skips tick metrics");
    CHECK(!d.collectGpu && !d.collectNet && !d.collectDisk && !d.collectMic,
          "cold start collects no optional counters");
    CHECK(!d.sampleDesktopBattery, "cold start without device reminders skips battery");
    CHECK(!d.sampleDockIdleMetrics && !d.sampleDockIdleBattery,
          "cold start Top mode skips dock idle polling");
    CHECK(d.sampleSnapshotMetrics, "cold start snapshot allows metrics when unsuppressed");
    CHECK(!d.sampleSnapshotVolume, "cold start without desktopAudio skips volume");
    CHECK(!d.pollOsd && !d.pollOsdMic && !d.pollOsdTouchpad,
          "cold start with osdEnabled=false skips OSD");

    DelayContext ctx{};
    CHECK(computeModelDelayMs(ctx) == kDefaultIdleDelayMs,
          "cold start visible idle delay is 1000ms");
}

void testLockedBlocksAllProbes() {
    VisibilityState vis{};
    vis.enabled = true;
    vis.manualHidden = false;
    vis.locked = true;
    vis.fullscreen = false;
    vis.production = true;
    vis.dockMode = DockMode::Taskbar;

    const auto flags = makeAllEnabledFlags();
    const auto d = evaluateProbes(vis, flags);

    CHECK(vis.suppressed(), "locked is suppressed");
    CHECK(!vis.islandVisible(), "locked hides island");
    CHECK(vis.inStandby(), "locked enters standby");
    CHECK(!d.sampleTickMetrics, "locked blocks tick metrics");
    CHECK(!d.collectGpu && !d.collectNet && !d.collectDisk && !d.collectMic,
          "locked blocks all metric sub-collectors");
    CHECK(!d.sampleDesktopBattery, "locked blocks 30s wireless battery poll");
    CHECK(!d.sampleDockIdleMetrics, "locked blocks Taskbar 1.5s metrics poll");
    CHECK(!d.sampleDockIdleBattery, "locked blocks Taskbar 10s battery poll");
    CHECK(!d.sampleSnapshotMetrics, "locked blocks snapshot metrics.sample");
    CHECK(!d.sampleSnapshotVolume, "locked blocks snapshot desktopVolume.apply");
    CHECK(!d.pollOsd && !d.pollOsdMic && !d.pollOsdTouchpad,
          "locked blocks OSD polling");

    vis.desktopConsumersActive = true;
    const auto dLockedConsumers = evaluateProbes(vis, flags);
    CHECK(!dLockedConsumers.sampleTickMetrics && !dLockedConsumers.sampleSnapshotMetrics &&
          !dLockedConsumers.sampleSnapshotVolume && !dLockedConsumers.sampleDesktopBattery,
          "locked blocks desktop probes even with active desktop consumers");
}

void testFullscreenSuppressionKeepsDesktopProbes() {
    VisibilityState vis{};
    vis.enabled = true;
    vis.manualHidden = false;
    vis.locked = false;
    vis.fullscreen = true;
    vis.production = true;
    vis.dockMode = DockMode::Side;

    const auto flags = makeAllEnabledFlags();
    const auto d = evaluateProbes(vis, flags);

    CHECK(vis.suppressed(), "fullscreen is suppressed");
    CHECK(!vis.islandVisible(), "fullscreen hides island");
    CHECK(vis.inStandby(), "fullscreen enters standby");
    // fullscreen=true 表示全屏抑制：岛被隐藏，但未锁屏时副屏桌面组件继续刷新
    CHECK(d.sampleTickMetrics, "fullscreen suppression still samples desktop tick metrics");
    CHECK(d.collectGpu && d.collectNet && d.collectDisk, "fullscreen suppression collects desktop GPU/Net/Disk");
    CHECK(!d.collectMic, "fullscreen suppression blocks island-only mic collector");
    CHECK(d.sampleDesktopBattery, "fullscreen suppression allows 30s desktop wireless battery poll");
    CHECK(!d.sampleDockIdleMetrics, "fullscreen suppression hides island so Side dock idle metrics skip");
    CHECK(!d.sampleDockIdleBattery, "fullscreen suppression hides island so Side dock idle battery skips");
    CHECK(d.sampleSnapshotMetrics, "fullscreen suppression still allows snapshot metrics.sample");
    CHECK(d.sampleSnapshotVolume, "fullscreen suppression still allows snapshot desktopVolume.apply");
    CHECK(!d.pollOsd && !d.pollOsdMic && !d.pollOsdTouchpad,
          "fullscreen suppression blocks OSD polling");

    // 指定 desktopGpu=true 而 desktopNet/desktopDisk=false：只采桌面 GPU 与音量，不采岛内指标/麦克风
    FeatureFlags mixed{};
    mixed.wantIslandMetrics = true;
    mixed.wantIslandGpu = true;
    mixed.wantIslandNet = true;
    mixed.wantIslandDisk = true;
    mixed.wantIslandMic = true;
    mixed.desktopGpu = true;
    mixed.desktopAudio = true;
    mixed.osdEnabled = true;
    mixed.micHintEnabled = true;
    mixed.touchpadHintEnabled = true;
    const auto dm = evaluateProbes(vis, mixed);
    CHECK(dm.sampleTickMetrics && dm.collectGpu, "fullscreen suppression with desktopGpu=true still collects GPU");
    CHECK(!dm.collectNet && !dm.collectDisk, "fullscreen suppression does not sample island-only Net/Disk");
    CHECK(!dm.collectMic, "fullscreen suppression keeps collectMic=false");
    CHECK(dm.sampleSnapshotMetrics && dm.sampleSnapshotVolume,
          "fullscreen suppression keeps snapshot metrics and volume sampling enabled");
    CHECK(!dm.pollOsd && !dm.pollOsdMic && !dm.pollOsdTouchpad,
          "fullscreen suppression keeps OSD disabled");
}

void testManualHideAndDisabledBehavior() {
    VisibilityState vis{};
    vis.enabled = true;
    vis.manualHidden = true;
    vis.locked = false;
    vis.fullscreen = false;
    vis.production = true;
    vis.dockMode = DockMode::Taskbar;

    FeatureFlags islandOnly{};
    islandOnly.wantIslandMetrics = true;
    islandOnly.wantIslandGpu = true;
    islandOnly.wantIslandNet = true;
    islandOnly.wantIslandDisk = true;
    islandOnly.wantIslandMic = true;
    islandOnly.osdEnabled = true;

    const auto dIsland = evaluateProbes(vis, islandOnly);
    CHECK(!vis.islandVisible(), "manualHidden marks island invisible");
    CHECK(vis.inStandby(), "manualHidden enters standby");
    CHECK(!dIsland.sampleTickMetrics, "manualHidden skips island-only tick metrics");
    CHECK(!dIsland.sampleDockIdleMetrics && !dIsland.sampleDockIdleBattery,
          "manualHidden blocks Taskbar idle metrics and battery");
    CHECK(!dIsland.pollOsd, "manualHidden blocks OSD polling");
    CHECK(dIsland.sampleSnapshotMetrics,
          "manualHidden still allows snapshot metrics when not locked");

    // 桌面小组件开启且未锁屏时，仅采集桌面小组件所需项，不采集岛内专属项
    FeatureFlags withDesktop = islandOnly;
    withDesktop.desktopDisk = true;
    withDesktop.desktopAudio = true;
    withDesktop.desktopBattery = true;
    withDesktop.showResidentDevices = true;
    withDesktop.deviceRemindersEnabled = true;
    withDesktop.showDevicesOrReminders = true;
    const auto dDesktop = evaluateProbes(vis, withDesktop);
    CHECK(dDesktop.sampleTickMetrics, "desktop widget still samples when only manualHidden");
    CHECK(!dDesktop.collectGpu && !dDesktop.collectNet && dDesktop.collectDisk && !dDesktop.collectMic,
          "manualHidden collects only desktopDisk, not island GPU/Net/Mic");
    CHECK(dDesktop.sampleDesktopBattery, "desktop battery widget allowed when unlocked");
    CHECK(dDesktop.sampleSnapshotVolume, "desktop volume allowed when unsuppressed");

    // 仅开启 DeviceRemindersEnabled + IslandResidentShowDevices（无桌面电量小组件）时，
    // 全屏/手动隐藏/禁用必须关闭 sampleDesktopBattery，不再每 30s 枚举蓝牙电量
    FeatureFlags remindersOnly{};
    remindersOnly.showResidentDevices = true;
    remindersOnly.deviceRemindersEnabled = true;
    remindersOnly.showDevicesOrReminders = true;
    const auto dRemindersHidden = evaluateProbes(vis, remindersOnly);
    CHECK(!dRemindersHidden.sampleDesktopBattery,
          "manualHidden with no desktop battery widget blocks 30s bluetooth poll even when DeviceRemindersEnabled=true");

    VisibilityState fsVis{};
    fsVis.production = true;
    fsVis.fullscreen = true;
    const auto dRemindersFs = evaluateProbes(fsVis, remindersOnly);
    CHECK(!dRemindersFs.sampleDesktopBattery,
          "fullscreen with no desktop battery widget blocks 30s bluetooth poll even when DeviceRemindersEnabled=true");

    VisibilityState visibleVis{};
    visibleVis.production = true;
    FeatureFlags devRemindersOnly{};
    devRemindersOnly.deviceRemindersEnabled = true;
    CHECK(!evaluateProbes(visibleVis, devRemindersOnly).sampleDesktopBattery,
          "DeviceRemindersEnabled alone does not trigger 30s battery polling");
    devRemindersOnly.showResidentDevices = true;
    CHECK(evaluateProbes(visibleVis, devRemindersOnly).sampleDesktopBattery,
          "visible island with showResidentDevices=true allows 30s battery polling");

    // enabled == false 同样拦截任务栏/侧边栏模式与 OSD
    vis.manualHidden = false;
    vis.enabled = false;
    vis.dockMode = DockMode::Side;
    const auto dDisabled = evaluateProbes(vis, withDesktop);
    CHECK(!vis.islandVisible(), "disabled island is invisible");
    CHECK(vis.inStandby(), "disabled island enters standby");
    CHECK(!dDisabled.sampleDockIdleMetrics && !dDisabled.sampleDockIdleBattery,
          "disabled island blocks Side mode idle polling");
    CHECK(!dDisabled.pollOsd, "disabled island blocks OSD polling");
    CHECK(dDisabled.sampleTickMetrics && dDisabled.collectDisk && !dDisabled.collectMic,
          "disabled island still samples desktop widgets when not locked");
    CHECK(dDisabled.sampleDesktopBattery && dDisabled.sampleSnapshotMetrics && dDisabled.sampleSnapshotVolume,
          "disabled island still allows desktop battery/metrics/volume when not locked");

    vis.locked = true;
    const auto dLocked = evaluateProbes(vis, withDesktop);
    CHECK(!dLocked.sampleTickMetrics && !dLocked.sampleSnapshotMetrics &&
          !dLocked.sampleSnapshotVolume && !dLocked.sampleDesktopBattery,
          "locked=true skips all desktop probes even when disabled with desktop widgets");
}

void testDockModesAndProductionFlag() {
    const auto flags = makeAllEnabledFlags();

    VisibilityState vis{};
    vis.production = true;
    vis.dockMode = DockMode::Top;
    const auto dTop = evaluateProbes(vis, flags);
    CHECK(!dTop.sampleDockIdleMetrics && !dTop.sampleDockIdleBattery,
          "Top mode does not run dock idle poll");
    CHECK(dTop.sampleTickMetrics && dTop.collectGpu && dTop.collectNet && dTop.collectDisk && dTop.collectMic,
          "Top visible mode collects requested island and desktop metrics");
    CHECK(dTop.sampleDesktopBattery, "Top visible production mode allows 30s battery");

    vis.dockMode = DockMode::Taskbar;
    const auto dTaskbar = evaluateProbes(vis, flags);
    CHECK(dTaskbar.sampleDockIdleMetrics && dTaskbar.sampleDockIdleBattery,
          "Taskbar visible production mode enables dock idle metrics and battery");

    vis.dockMode = DockMode::Side;
    const auto dSide = evaluateProbes(vis, flags);
    CHECK(dSide.sampleDockIdleMetrics && dSide.sampleDockIdleBattery,
          "Side visible production mode enables dock idle metrics and battery");

    vis.production = false;
    const auto dNonProd = evaluateProbes(vis, flags);
    CHECK(!dNonProd.sampleDesktopBattery, "non-production blocks 30s battery");
    CHECK(!dNonProd.sampleDockIdleMetrics && !dNonProd.sampleDockIdleBattery,
          "non-production blocks dock idle polling");
    CHECK(!dNonProd.pollOsd, "non-production blocks OSD polling");
}

void testOsdIndependentTogglesAndBackoff() {
    VisibilityState vis{};
    vis.production = true;

    FeatureFlags flags{};
    flags.osdEnabled = true;

    // 仅开启麦克风提示
    flags.micHintEnabled = true;
    flags.touchpadHintEnabled = false;
    auto d = evaluateProbes(vis, flags);
    CHECK(d.pollOsd && d.pollOsdMic && !d.pollOsdTouchpad,
          "OSD mic-only enables mic poll and skips touchpad");

    // 仅开启触控板提示
    flags.micHintEnabled = false;
    flags.touchpadHintEnabled = true;
    d = evaluateProbes(vis, flags);
    CHECK(d.pollOsd && !d.pollOsdMic && d.pollOsdTouchpad,
          "OSD touchpad-only enables touchpad poll and skips mic");

    // 两者均关闭时完全跳过 OSD 轮询
    flags.micHintEnabled = false;
    flags.touchpadHintEnabled = false;
    d = evaluateProbes(vis, flags);
    CHECK(!d.pollOsd && !d.pollOsdMic && !d.pollOsdTouchpad,
          "OSD skips polling when both mic and touchpad hints are disabled");

    // OSD 总开关关闭
    flags.osdEnabled = false;
    flags.micHintEnabled = true;
    flags.touchpadHintEnabled = true;
    d = evaluateProbes(vis, flags);
    CHECK(!d.pollOsd && !d.pollOsdMic && !d.pollOsdTouchpad,
          "OSD master toggle off blocks both mic and touchpad");

    // 动态轮询间隔边界验证
    static_assert(kOsdIdlePollMs == 2000, "OSD idle interval constant is 2000ms aligned to 1s model tick grid");
    CHECK(computeOsdPollIntervalMs(1000, 0, false) == kOsdActivePollMs,
          "OSD without baseline uses active 700ms interval");
    CHECK(computeOsdPollIntervalMs(1000, 0, true) == kOsdActivePollMs,
          "OSD with baseline and lastChange=0 uses active 700ms interval");
    CHECK(computeOsdPollIntervalMs(5000, 5000, true) == kOsdActivePollMs,
          "OSD right after state change stays at 700ms");
    CHECK(computeOsdPollIntervalMs(5000 + kOsdQuietThresholdMs - 1, 5000, true) == kOsdActivePollMs,
          "OSD 1ms before quiet threshold stays at 700ms");
    CHECK(computeOsdPollIntervalMs(5000 + kOsdQuietThresholdMs, 5000, true) == kOsdIdlePollMs &&
          computeOsdPollIntervalMs(5000 + kOsdQuietThresholdMs, 5000, true) == 2000,
          "OSD at quiet threshold stretches to idle 2000ms");
    CHECK(computeOsdPollIntervalMs(1000, 5000, true) == kOsdActivePollMs,
          "OSD handles clock regression safely without underflow");
}

void testStandbyDelayBoundsAndPrecedence() {
    // 锁屏待机（即使桌面消费者活跃）-> >= 5000ms
    DelayContext ctx{};
    ctx.visibility.locked = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs && computeModelDelayMs(ctx) >= 5000,
          "locked standby delay is 5000ms");
    CHECK(computeNotificationDelayMs(false, true) == kStandbyIdleDelayMs,
          "notification standby delay without pending listener is 5000ms");

    ctx.visibility.desktopConsumersActive = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "locked standby stays 5000ms even with active desktop consumers");

    // 全屏抑制且无桌面消费者 -> 5000ms
    ctx = DelayContext{};
    ctx.visibility.fullscreen = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "fullscreen standby delay without desktop consumers is 5000ms");

    // 手动隐藏且无桌面消费者 -> 5000ms
    ctx = DelayContext{};
    ctx.visibility.manualHidden = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "manualHidden standby delay without desktop consumers is 5000ms");

    // 禁用状态且无桌面消费者 -> 5000ms
    ctx = DelayContext{};
    ctx.visibility.enabled = false;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "disabled standby delay without desktop consumers is 5000ms");

    // 非锁屏待机 + 活跃桌面消费者 -> 保持 1000ms，避免桌面组件 5s 才刷新一次
    for (int mode = 0; mode < 3; ++mode) {
        ctx = DelayContext{};
        ctx.visibility.desktopConsumersActive = true;
        if (mode == 0) ctx.visibility.manualHidden = true;
        else if (mode == 1) ctx.visibility.enabled = false;
        else ctx.visibility.fullscreen = true;
        CHECK(computeModelDelayMs(ctx) == kDefaultIdleDelayMs && computeModelDelayMs(ctx) == 1000,
              "unlocked standby with active desktop consumers keeps 1000ms model delay");
        ctx.visibility.locked = true;
        CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs && computeModelDelayMs(ctx) == 5000,
              "locked standby with active desktop consumers still uses 5000ms");
        ctx.visibility.locked = false;
        ctx.pendingNotificationListener = true;
        CHECK(computeModelDelayMs(ctx) == kPendingNotificationDelayMs,
              "pending notification listener still wins over desktop-consumer delay");
    }

    // 优先级：声音活动 (50ms) > 待处理通知监听器 (50ms) > 计时器/通知展示 (100ms) > 可见空闲 (1000ms) > 待机 (5000ms)
    ctx = DelayContext{};
    ctx.visibility.locked = true;
    ctx.timerRunning = true;
    CHECK(computeModelDelayMs(ctx) == kActiveTimerOrNoticeDelayMs,
          "running timer overrides standby cap to 100ms");

    ctx.timerRunning = false;
    ctx.noticeActive = true;
    CHECK(computeModelDelayMs(ctx) == kActiveTimerOrNoticeDelayMs,
          "active notice overrides standby cap to 100ms");

    ctx.pendingNotificationListener = true;
    CHECK(computeModelDelayMs(ctx) == kPendingNotificationDelayMs,
          "pending notification listener overrides notice/standby to 50ms");
    CHECK(computeNotificationDelayMs(true, true) == kPendingNotificationDelayMs,
          "notification delay with pending listener is 50ms even in standby");

    ctx.pendingNotificationListener = false;
    ctx.noticeActive = false;
    ctx.soundsActive = true;
    CHECK(computeModelDelayMs(ctx) == kActiveSoundDelayMs,
          "active sound overrides standby cap to 50ms");

    // 退出锁屏/全屏后立即恢复 1000ms 可见空闲间隔
    ctx = DelayContext{};
    CHECK(computeModelDelayMs(ctx) == kDefaultIdleDelayMs,
          "unlock / fullscreen exit restores 1000ms visible idle delay");
    CHECK(computeNotificationDelayMs(false, false) == kDefaultIdleDelayMs,
          "notification non-standby delay is 1000ms");
}

void testAgentProcessSnapshotThrottling() {
    // 1. 待机态（锁屏/全屏抑制/禁用/手动隐藏）必须始终跳过全量进程快照
    CHECK(!shouldTakeAgentProcessSnapshot(1000, 0, true, /*standby=*/true),
          "standby skips snapshot even on cold start with foreground change");
    CHECK(!shouldTakeAgentProcessSnapshot(100000, 1000, true, /*standby=*/true),
          "standby skips snapshot even after long interval");

    // 2. 活跃态冷启动（lastSnapshotMs==0）与时钟回拨必须立即允许一次基线快照
    CHECK(shouldTakeAgentProcessSnapshot(1000, 0, false, /*standby=*/false),
          "active cold start allows initial process snapshot");
    CHECK(shouldTakeAgentProcessSnapshot(500, 1000, false, /*standby=*/false),
          "clock rollback safely triggers fresh process snapshot");

    // 3. 前台未变化时，500ms 高频轮询必须在 5000ms 周期内被节流
    CHECK(!shouldTakeAgentProcessSnapshot(1500, 1000, false, /*standby=*/false),
          "unchanged foreground throttled at 500ms");
    CHECK(!shouldTakeAgentProcessSnapshot(5999, 1000, false, /*standby=*/false),
          "unchanged foreground throttled at 4999ms");
    CHECK(shouldTakeAgentProcessSnapshot(6000, 1000, false, /*standby=*/false),
          "unchanged foreground allowed at 5000ms active interval");

    // 4. 前台切换时受 2000ms 冷却保护，防抖动高频切窗刷爆 CreateToolhelp32Snapshot
    CHECK(!shouldTakeAgentProcessSnapshot(2500, 1000, true, /*standby=*/false),
          "foreground change throttled within 2000ms cooldown");
    CHECK(!shouldTakeAgentProcessSnapshot(2999, 1000, true, /*standby=*/false),
          "foreground change throttled at 1999ms");
    CHECK(shouldTakeAgentProcessSnapshot(3000, 1000, true, /*standby=*/false),
          "foreground change allowed at 2000ms cooldown");
}

} // namespace

int main() {
    testCleanColdStart();
    testLockedBlocksAllProbes();
    testFullscreenSuppressionKeepsDesktopProbes();
    testManualHideAndDisabledBehavior();
    testDockModesAndProductionFlag();
    testOsdIndependentTogglesAndBackoff();
    testStandbyDelayBoundsAndPrecedence();
    testAgentProcessSnapshotThrottling();

    std::printf("telemetry_policy_test: PASS=%d FAIL=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
