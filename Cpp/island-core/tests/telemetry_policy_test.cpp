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
}

void testFullscreenBlocksAllProbes() {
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
    CHECK(!d.sampleTickMetrics, "fullscreen blocks tick metrics");
    CHECK(!d.collectGpu && !d.collectNet && !d.collectDisk && !d.collectMic,
          "fullscreen blocks all metric sub-collectors");
    CHECK(!d.sampleDesktopBattery, "fullscreen blocks 30s wireless battery poll");
    CHECK(!d.sampleDockIdleMetrics, "fullscreen blocks Side mode 1.5s metrics poll");
    CHECK(!d.sampleDockIdleBattery, "fullscreen blocks Side mode 10s battery poll");
    CHECK(!d.sampleSnapshotMetrics, "fullscreen blocks snapshot metrics.sample");
    CHECK(!d.sampleSnapshotVolume, "fullscreen blocks snapshot desktopVolume.apply");
    CHECK(!d.pollOsd && !d.pollOsdMic && !d.pollOsdTouchpad,
          "fullscreen blocks OSD polling");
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
          "manualHidden still allows Control Center snapshot when not locked/fullscreen");

    // 桌面小组件开启且未锁屏/未全屏时，仅采集桌面小组件所需项，不采集岛内专属项
    FeatureFlags withDesktop = islandOnly;
    withDesktop.desktopDisk = true;
    withDesktop.desktopAudio = true;
    withDesktop.showDevicesOrReminders = true;
    const auto dDesktop = evaluateProbes(vis, withDesktop);
    CHECK(dDesktop.sampleTickMetrics, "desktop widget still samples when only manualHidden");
    CHECK(!dDesktop.collectGpu && !dDesktop.collectNet && dDesktop.collectDisk && !dDesktop.collectMic,
          "manualHidden collects only desktopDisk, not island GPU/Net/Mic");
    CHECK(dDesktop.sampleDesktopBattery, "desktop battery allowed when unsuppressed");
    CHECK(dDesktop.sampleSnapshotVolume, "desktop volume allowed when unsuppressed");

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
    CHECK(computeOsdPollIntervalMs(1000, 0, false) == kOsdActivePollMs,
          "OSD without baseline uses active 700ms interval");
    CHECK(computeOsdPollIntervalMs(1000, 0, true) == kOsdIdlePollMs,
          "OSD with baseline and no change stretches to idle 2500ms interval");
    CHECK(computeOsdPollIntervalMs(5000, 5000, true) == kOsdActivePollMs,
          "OSD right after state change stays at 700ms");
    CHECK(computeOsdPollIntervalMs(5000 + kOsdQuietThresholdMs - 1, 5000, true) == kOsdActivePollMs,
          "OSD 1ms before quiet threshold stays at 700ms");
    CHECK(computeOsdPollIntervalMs(5000 + kOsdQuietThresholdMs, 5000, true) == kOsdIdlePollMs,
          "OSD at quiet threshold stretches to 2500ms");
    CHECK(computeOsdPollIntervalMs(1000, 5000, true) == kOsdActivePollMs,
          "OSD handles clock regression safely without underflow");
}

void testStandbyDelayBoundsAndPrecedence() {
    // 锁屏待机 -> >= 5000ms
    DelayContext ctx{};
    ctx.visibility.locked = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs && computeModelDelayMs(ctx) >= 5000,
          "locked standby delay is 5000ms");
    CHECK(computeNotificationDelayMs(false, true) == kStandbyIdleDelayMs,
          "notification standby delay without pending listener is 5000ms");

    // 全屏待机 -> 5000ms
    ctx = DelayContext{};
    ctx.visibility.fullscreen = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "fullscreen standby delay is 5000ms");

    // 手动隐藏待机 -> 5000ms
    ctx = DelayContext{};
    ctx.visibility.manualHidden = true;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "manualHidden standby delay is 5000ms");

    // 禁用状态待机 -> 5000ms
    ctx = DelayContext{};
    ctx.visibility.enabled = false;
    CHECK(computeModelDelayMs(ctx) == kStandbyIdleDelayMs,
          "disabled standby delay is 5000ms");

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

} // namespace

int main() {
    testCleanColdStart();
    testLockedBlocksAllProbes();
    testFullscreenBlocksAllProbes();
    testManualHideAndDisabledBehavior();
    testDockModesAndProductionFlag();
    testOsdIndependentTogglesAndBackoff();
    testStandbyDelayBoundsAndPrecedence();

    std::printf("telemetry_policy_test: PASS=%d FAIL=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
