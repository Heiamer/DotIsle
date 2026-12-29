// 批次 2 纯 C++23 跨平台核心单元测试（零 Win32 依赖，支持 Linux ASan/UBSan 与 Windows MSVC CTest）：
// 覆盖：
// 1. AiSessionTracker 待机挂起零唤醒与空扫指数退避策略核（ai_session_poll_policy.h + AiSessionTracker::setSuspended）；
// 2. host_idle 展开态 45ms 轮询门控（isExpandedClickPollEligible）；
// 3. desktop_widget_scheduler 锁屏无限等待、遮挡超时下界防 600ms 反转与非玻璃跳过 EnumWindows；
// 4. desktop_widget_session_core 系统事件恢复状态机（锁屏/解锁、休眠/唤醒、RDP 重连、TaskbarCreated）；
// 5. desktop_widget_sync 混合 DPI 热插拔先同步 DPI 再投影落位 & arrangeWidgets 原始工作区同屏匹配；
// 6. session_lifecycle 可取消可 join 退出看门狗（ShutdownWatchdog）与 COM 配对判定（shouldCallCoUninitialize）；
// 7. notification_lifecycle_core 便携模式临时通知库 PID 隔离与 RAII 清理；
// 8. calendar_reminder_core 有界且带过期淘汰的日程提醒队列（BoundedCalendarReminderQueue）。

#include "ai_session.h"
#include "ai_session_poll_policy.h"
#include "calendar_reminder_core.h"
#include "desktop_widget_scheduler.h"
#include "desktop_widget_session_core.h"
#include "desktop_widget_sync.h"
#include "host_idle_scheduler.h"
#include "notification_lifecycle_core.h"
#include "session_lifecycle.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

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

void testAiSessionPollPolicyAndSuspend() {
    using namespace island::ai_session;

    // 1. 禁用态与挂起态均禁止探测并进入无限等待
    {
        PollScheduleInput in{};
        in.enabled = false;
        in.suspended = false;
        const auto d = evaluatePollSchedule(in);
        CHECK(!d.shouldPoll && d.indefiniteWait && d.nextWaitMs == 0u,
              "disabled AI session enters indefinite wait");
    }
    {
        PollScheduleInput in{};
        in.enabled = true;
        in.suspended = true;
        in.hasActiveOrMatchedProcess = true;
        const auto d = evaluatePollSchedule(in);
        CHECK(!d.shouldPoll && d.indefiniteWait && d.nextWaitMs == 0u,
              "suspended AI session enters indefinite wait even if previously active");
    }

    // 2. 连续空探测指数退避阶梯：1500 -> 3000 -> 6000 -> 12000 -> 15000 (封顶)
    std::uint32_t emptyCount = 0;
    const std::uint32_t expectedLadder[] = {3000u, 6000u, 12000u, 15000u, 15000u};
    for (std::uint32_t expected : expectedLadder) {
        emptyCount = nextConsecutiveEmptyProbes(emptyCount, false, false);
        PollScheduleInput in{};
        in.enabled = true;
        in.suspended = false;
        in.consecutiveEmptyProbes = emptyCount;
        const auto d = evaluatePollSchedule(in);
        CHECK(d.shouldPoll && !d.indefiniteWait && d.nextWaitMs == expected,
              "empty probe backoff follows deterministic exponential ladder");
    }

    // 3. 收到 Hook 事件或检测到真实活跃进程立即重置至 1500ms
    CHECK(nextConsecutiveEmptyProbes(5u, true, false) == 0u,
          "matched process resets consecutive empty probe counter");
    CHECK(nextConsecutiveEmptyProbes(5u, false, true) == 0u,
          "pending hook event resets consecutive empty probe counter");
    {
        PollScheduleInput in{};
        in.enabled = true;
        in.consecutiveEmptyProbes = 5u;
        in.hookEventPending = true;
        CHECK(evaluatePollSchedule(in).nextWaitMs == kAiSessionActivePollMs,
              "hook event immediately resets wait interval to 1500ms");
    }

    // 4. 真实后台线程挂起零周期唤醒测试
    AiSessionTracker tracker;
    Config cfg{};
    cfg.enabled = true;
    std::atomic<int> probeCalls{0};
    tracker.setProcessProbe([&]() -> std::vector<RunningProcess> {
        probeCalls.fetch_add(1, std::memory_order_relaxed);
        return {};
    });
    tracker.setConfig(cfg);
    tracker.setSuspended(true);
    tracker.startBackground([] {});

    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    const int callsWhileSuspended1 = probeCalls.load(std::memory_order_relaxed);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    const int callsWhileSuspended2 = probeCalls.load(std::memory_order_relaxed);
    CHECK(callsWhileSuspended1 == 0 && callsWhileSuspended2 == 0,
          "suspended background worker executes zero process probes");

    // 解除挂起后立即执行探测，并在空扫后退避至 3000ms
    tracker.setSuspended(false);
    for (int i = 0; i < 40 && probeCalls.load(std::memory_order_relaxed) == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(probeCalls.load(std::memory_order_relaxed) >= 1,
          "unsuspending background worker immediately triggers probe");
    for (int i = 0; i < 40 && tracker.bgLastWaitMsForTesting() == 0u; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(tracker.bgLastWaitMsForTesting() == 3000u,
          "first empty background probe backs off to 3000ms");

    // 快速连续挂起/恢复交替无死锁
    tracker.setSuspended(true);
    tracker.setSuspended(false);
    tracker.setSuspended(true);
    tracker.stopBackground();
}

void testHostExpandedClickPollGating() {
    using namespace island::host_idle;

    ExpandedPollInput base{};
    base.expanded = true;
    base.cardEnabled = true;
    CHECK(isExpandedClickPollEligible(base),
          "visible enabled expanded card is eligible for 45ms click poll");

    auto locked = base;
    locked.locked = true;
    CHECK(!isExpandedClickPollEligible(locked),
          "expanded + locked blocks 45ms click poll");

    auto fs = base;
    fs.fullscreenSuppressed = true;
    CHECK(!isExpandedClickPollEligible(fs),
          "expanded + fullscreenSuppressed blocks 45ms click poll");

    auto paused = base;
    paused.paused = true;
    CHECK(!isExpandedClickPollEligible(paused),
          "expanded + paused blocks 45ms click poll");

    auto manual = base;
    manual.manualHidden = true;
    CHECK(!isExpandedClickPollEligible(manual),
          "expanded + manualHidden blocks 45ms click poll");

    auto disabled = base;
    disabled.cardEnabled = false;
    CHECK(!isExpandedClickPollEligible(disabled),
          "expanded + cardEnabled=false blocks 45ms click poll");

    auto collapsed = base;
    collapsed.expanded = false;
    CHECK(!isExpandedClickPollEligible(collapsed),
          "collapsed card blocks 45ms click poll");
}

void testDesktopOcclusionAndLockScheduler() {
    using namespace island::desktop_widget;

    LocalClockTime now{};
    now.hour = 10;
    now.minute = 20;
    now.second = 30;
    now.millisecond = 200;

    // 非玻璃且非 Live 场景跳过全量 EnumWindows
    CHECK(!shouldCheckOcclusion(true, true, false, false, false),
          "non-glass non-live widgets skip redundant EnumWindows occlusion check");
    CHECK(shouldCheckOcclusion(true, true, true, false, false),
          "glass widget with pauseOnOccluded runs occlusion check");
    CHECK(!shouldCheckOcclusion(true, true, true, true, true),
          "sessionSuspended skips occlusion check even for Live glass");

    // 静态组件遮挡休眠不再反相降为 600ms，保持 kInfiniteWaitMs
    WidgetScheduleEntry staticWidgets[] = {
        WidgetScheduleEntry{TimeGranularity::None, false, false, 0u},
    };
    DesktopEffectiveWaitInput occStatic{};
    occStatic.occludedSleep = true;
    occStatic.anyGlassWidget = true;
    occStatic.liveModeRequested = false;
    CHECK(computeEffectiveDesktopWaitTimeoutMs(staticWidgets, now, occStatic) == kInfiniteWaitMs,
          "occluded static glass widgets keep kInfiniteWaitMs instead of inverting to 600ms");

    // 分钟级组件遮挡休眠不短于自然调度周期（此处距离下一分钟 29800ms）
    WidgetScheduleEntry minuteWidgets[] = {
        WidgetScheduleEntry{TimeGranularity::Minute, false, false, 0u},
    };
    const std::uint32_t naturalMin = computeDesktopWaitTimeoutMs(minuteWidgets, now);
    CHECK(naturalMin == 29800u, "minute widget natural wait is 29800ms");
    CHECK(computeEffectiveDesktopWaitTimeoutMs(minuteWidgets, now, occStatic) == naturalMin,
          "occluded minute widget keeps natural 29800ms wait instead of 600ms");

    // 秒级组件遮挡休眠抬升至 kOccludedTimedRecheckFloorMs (2000ms)
    WidgetScheduleEntry secondWidgets[] = {
        WidgetScheduleEntry{TimeGranularity::Second, false, false, 0u},
    };
    CHECK(computeEffectiveDesktopWaitTimeoutMs(secondWidgets, now, occStatic) == kOccludedTimedRecheckFloorMs,
          "occluded second widget stretches wait to 2000ms floor");

    // Live 玻璃模式遮挡休眠按 kOccludedLiveRecheckMs (600ms) 复查
    DesktopEffectiveWaitInput occLive = occStatic;
    occLive.liveModeRequested = true;
    occLive.liveIntervalMs = 33u;
    CHECK(computeEffectiveDesktopWaitTimeoutMs(staticWidgets, now, occLive) == kOccludedLiveRecheckMs,
          "occluded live glass widget rechecks at 600ms");

    // 锁屏/挂起态一律返回 kInfiniteWaitMs
    DesktopEffectiveWaitInput lockedIn = occLive;
    lockedIn.sessionSuspended = true;
    CHECK(computeEffectiveDesktopWaitTimeoutMs(secondWidgets, now, lockedIn) == kInfiniteWaitMs,
          "sessionSuspended always returns kInfiniteWaitMs");
}

void testDesktopSessionRecoveryStateMachine() {
    using namespace island::desktop_widget;

    DesktopSessionState state;
    CHECK(!state.isSuspended(), "initial desktop session state is active");

    auto tr = state.onEvent(DesktopSystemEvent::SessionLock);
    CHECK(tr.suspended && tr.wakeLoop && !tr.invalidateWallpaper,
          "SessionLock suspends desktop loop without premature wallpaper invalidation");

    tr = state.onEvent(DesktopSystemEvent::PowerSuspend);
    CHECK(state.isSessionLocked() && state.isPowerSuspended() && tr.suspended,
          "PowerSuspend while locked keeps suspended");

    tr = state.onEvent(DesktopSystemEvent::PowerResume);
    CHECK(tr.suspended && !tr.invalidateWallpaper,
          "PowerResume while still locked remains suspended");

    tr = state.onEvent(DesktopSystemEvent::SessionUnlock);
    CHECK(!tr.suspended && tr.invalidateWallpaper && tr.reanchorBottom && tr.markNeedsPlacement && tr.markDirty,
          "SessionUnlock resumes and triggers wallpaper invalidation, reanchor, and placement");

    tr = state.onEvent(DesktopSystemEvent::RemoteConnect);
    CHECK(!tr.suspended && tr.invalidateWallpaper && tr.reanchorBottom && tr.markNeedsPlacement && tr.markDirty,
          "RDP RemoteConnect triggers full recovery");

    tr = state.onEvent(DesktopSystemEvent::TaskbarCreated);
    CHECK(!tr.suspended && tr.invalidateWallpaper && tr.reanchorBottom && tr.markNeedsPlacement && tr.markDirty,
          "TaskbarCreated triggers wallpaper invalidation, reanchor, and placement");
}

void testMixedDpiReconnectAndArrangeRawWorkArea() {
    using namespace island::desktop_widget;

    // 1. 混合 DPI（96 -> 144）负坐标副屏热插拔重连：先同步目标屏 144 DPI 再投影落位
    WidgetDisplayDescriptor secondary144{};
    secondary144.id = "DISP-144";
    secondary144.device = "\\\\.\\DISPLAY2";
    secondary144.workArea = {-1920, 0, 0, 1040};
    secondary144.monitorBounds = {-1920, 0, 0, 1080};
    secondary144.dpi = 144;

    WidgetDisplayDescriptor primary96{};
    primary96.id = "DISP-96";
    primary96.device = "\\\\.\\DISPLAY1";
    primary96.workArea = {0, 0, 1920, 1040};
    primary96.monitorBounds = {0, 0, 1920, 1080};
    primary96.primary = true;
    primary96.dpi = 96;

    const std::vector<WidgetDisplayDescriptor> displays{primary96, secondary144};
    const auto match = resolveTargetMonitorMatch(displays, "DISP-144", 100, 100);
    CHECK(match.matchedSavedDisplay && match.monitor.has_value(),
          "matched reconnected 144 DPI secondary monitor");

    // 旧坐标在主屏右缘附近（x=100, y=100, 旧 DPI=96），重连回负坐标 144 DPI 副屏
    const auto prep = prepareTargetMonitorPlacement(
        100, 100, /*currentDpi=*/96u,
        /*logicalW=*/320, /*logicalH=*/152, /*userScale=*/1.0f,
        "DISP-144", match, primary96.workArea);
    CHECK(prep.dpi == 144u && prep.dpiChanged,
          "DPI synced to 144 before placement");
    CHECK(prep.pixelWidth == 480 && prep.pixelHeight == 228,
          "pixel size computed with target 144 DPI (480x228, not 96 DPI 320x152)");
    CHECK(prep.projected, "widget projected onto reconnected monitor");
    CHECK(prep.x >= secondary144.workArea.left &&
          prep.x + prep.pixelWidth <= secondary144.workArea.right &&
          prep.y >= secondary144.workArea.top &&
          prep.y + prep.pixelHeight <= secondary144.workArea.bottom,
          "projected widget stays 100% inside negative-coordinate 144 DPI workArea");

    // 2. 144 -> 96 缩回主屏同样正确更新 DPI 与像素尺寸
    const auto matchBack = resolveTargetMonitorMatch(displays, "DISP-96", -500, 100);
    const auto prepBack = prepareTargetMonitorPlacement(
        -500, 100, /*currentDpi=*/144u,
        320, 152, 1.0f, "DISP-96", matchBack, secondary144.workArea);
    CHECK(prepBack.dpi == 96u && prepBack.dpiChanged && prepBack.pixelWidth == 320 && prepBack.pixelHeight == 152,
          "144->96 transition updates DPI and pixel dimensions before placement");

    // 3. arrangeWidgets 原始工作区同屏匹配 vs 扣除边距后的布局工作区
    const RectInt rawWork{0, 0, 1920, 1040};
    const RectInt marginedWork{16, 16, 1904, 1024};
    CHECK(isSameRawWorkArea(rawWork, rawWork),
          "same-monitor peers match when comparing raw workArea");
    CHECK(!isSameRawWorkArea(rawWork, marginedWork),
          "raw workArea does not equal margin-inset workArea (reproduces old EqualRect bug)");
}

void testWatchdogAndComPairing() {
    using namespace island::session_lifecycle;

    // 1. COM 配对判定
    CHECK(shouldCallCoUninitialize(0), "S_OK (0) requires CoUninitialize");
    CHECK(shouldCallCoUninitialize(1), "S_FALSE (1) requires CoUninitialize");
    CHECK(!shouldCallCoUninitialize(static_cast<std::int32_t>(0x80010106u)),
          "RPC_E_CHANGED_MODE must NOT call CoUninitialize");
    CHECK(!shouldCallCoUninitialize(static_cast<std::int32_t>(0x80004005u)),
          "E_FAIL must NOT call CoUninitialize");

    // 2. ShutdownWatchdog 快速取消并立即 join（不触发超时回调）
    std::atomic<bool> fired{false};
    const auto t0 = std::chrono::steady_clock::now();
    {
        ShutdownWatchdog wd(5000u, [&]() { fired.store(true, std::memory_order_release); });
        wd.cancelAndJoin();
        CHECK(!wd.timedOut(), "cancelled watchdog did not time out");
    }
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    CHECK(!fired.load(std::memory_order_acquire), "cancelled watchdog never fires timeout callback");
    CHECK(elapsedMs < 1000, "cancelled watchdog joins promptly without waiting for 5000ms timeout");

    // 3. ShutdownWatchdog 真实超时触发回调
    std::atomic<bool> timeoutFired{false};
    {
        ShutdownWatchdog wd(40u, [&]() { timeoutFired.store(true, std::memory_order_release); });
        for (int i = 0; i < 40 && !timeoutFired.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(timeoutFired.load(std::memory_order_acquire) && wd.timedOut(),
              "un-cancelled watchdog fires callback on timeout");
    }
}

void testWpnTempSnapshotIsolationAndCleanup() {
    using namespace island::notification_lifecycle;

    const auto tmpRoot = std::filesystem::temp_directory_path() / "dotisle_wpn_cleanup_test";
    std::error_code ec;
    std::filesystem::create_directories(tmpRoot, ec);

    const auto p1 = makeWpnTempSnapshotPaths(tmpRoot, 12345u);
    const auto p2 = makeWpnTempSnapshotPaths(tmpRoot, 67890u);
    CHECK(p1.mainDb != p2.mainDb && p1.walFile != p2.walFile && p1.shmFile != p2.shmFile,
          "WPN temp snapshot paths are isolated by process ID");
    CHECK(p1.mainDb.filename().string() == "dotisle_wpn_ro_12345.db",
          "main DB temp filename includes PID");

    {
        std::ofstream(p1.mainDb) << "db";
        std::ofstream(p1.walFile) << "wal";
        std::ofstream(p1.shmFile) << "shm";
    }
    CHECK(std::filesystem::exists(p1.mainDb) &&
          std::filesystem::exists(p1.walFile) &&
          std::filesystem::exists(p1.shmFile),
          "temp snapshot files created");

    CHECK(cleanupWpnTempSnapshotFiles(p1), "cleanupWpnTempSnapshotFiles succeeds");
    CHECK(!std::filesystem::exists(p1.mainDb) &&
          !std::filesystem::exists(p1.walFile) &&
          !std::filesystem::exists(p1.shmFile),
          "all three WPN temp files (.db, -wal, -shm) removed cleanly");

    // 幂等清理（文件已不存在时不报错）
    CHECK(cleanupWpnTempSnapshotFiles(p1), "idempotent cleanup succeeds when files already deleted");
    std::filesystem::remove_all(tmpRoot, ec);
}

void testBoundedCalendarReminderQueue() {
    using namespace island::calendar_reminder;

    BoundedCalendarReminderQueue<std::string> q(4);
    const int64_t now = 1'700'000'000;

    // 1. 超过容量上限时淘汰最旧项，严格维持 size <= 4
    for (int i = 0; i < 6; ++i) {
        CHECK(q.enqueue("k" + std::to_string(i), now + 600 + i * 60, now + 3600 + i * 60, "m" + std::to_string(i), now),
              "future reminder enqueued");
    }
    CHECK(q.size() == 4 && q.evictedCount() == 2,
          "bounded queue caps at 4 and evicts 2 oldest entries");

    // 2. 去重更新不增加队列长度
    CHECK(q.enqueue("k5", now + 900, now + 3900, "m5-updated", now),
          "duplicate dedupeKey updates in place");
    CHECK(q.size() == 4, "duplicate dedupeKey does not grow queue");

    // 3. 已结束日程入队被拒绝
    CHECK(!q.enqueue("expired", now - 3600, now - 10, "old", now),
          "already-ended reminder is rejected on enqueue");

    // 4. 出队前自动跳过已过期项，仅弹出仍有效日程
    BoundedCalendarReminderQueue<std::string> q2(8);
    q2.enqueue("soon-end", now + 60, now + 120, "ended-by-resume", now);
    q2.enqueue("no-end-old", now + 60, 0, "stale-no-end", now);
    q2.enqueue("still-valid", now + 300, now + 7200, "valid-meeting", now);

    std::string popped;
    const int64_t resumeNow = now + 2000; // soon-end 已结束，no-end-old 超过 900s 宽限期，still-valid 仍有效
    CHECK(q2.popNextValid(resumeNow, popped) && popped == "valid-meeting",
          "popNextValid skips expired entries and returns first valid meeting");
    CHECK(q2.expiredDroppedCount() == 2, "expiredDroppedCount tracks skipped expired items");
    CHECK(!q2.popNextValid(resumeNow, popped), "queue is empty after popping last valid entry");
}

} // namespace

int main() {
    testAiSessionPollPolicyAndSuspend();
    testHostExpandedClickPollGating();
    testDesktopOcclusionAndLockScheduler();
    testDesktopSessionRecoveryStateMachine();
    testMixedDpiReconnectAndArrangeRawWorkArea();
    testWatchdogAndComPairing();
    testWpnTempSnapshotIsolationAndCleanup();
    testBoundedCalendarReminderQueue();

    std::printf("batch2_power_lifecycle_cleanup_test: PASS=%d FAIL=%d\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
