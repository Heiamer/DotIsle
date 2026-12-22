#include "idle_fallback.h"
#include "fullscreen_guard.h"
#include "taskbar.h"
#include "sidedock.h"
#include "handles.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace island;

static void testIdleStateMachineAndFallback() {
    idle::Engine engine;
    idle::Config cfg{};
    cfg.mode = idle::IdleMode::FallbackChain;
    cfg.pauseGraceSeconds = 15;
    cfg.sessionDebounceMs = 1800;
    cfg.aiFailureTolerance = 2;
    cfg.batteryDisconnectGraceMs = 2000;
    cfg.allowWheelSwitch = true;

    idle::Inputs in{};
    in.nowMs = 1000;
    in.hasMediaSession = true;
    in.mediaPlaying = true;
    in.aiConfigured = true;
    in.aiAvailable = true;
    in.aiName = L"Codex";
    in.aiRemainingPct = 78;
    in.aiResetLabel = L"3h 10m 后重置";
    in.wirelessBatteries = {{L"MX Master", 64}, {L"WH-1000XM5", 18}};
    in.cpuPercent = 22;
    in.memPercent = 54;
    in.netRxKbps = 128.0;
    in.netTxKbps = 16.0;

    // 1. 播放态
    auto d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::Playing);
    assert(!d.stopMediaAnimation);
    assert(d.aiReady && d.batteryReady && d.systemReady);

    // 2. 暂停宽限（0..14.9s）：保留曲目但立即停止动画
    in.mediaPlaying = false;
    in.nowMs = 2000;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::PausedGrace);
    assert(d.stopMediaAnimation);

    in.nowMs = 16999;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::PausedGrace);

    // 3. 超过 15s 进入 Idle，优先命中优先级 1：AI 配额
    in.nowMs = 17000;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::Idle);
    assert(d.activeSource == idle::Source::AiQuota);
    assert(d.percent == 78);
    assert(!d.lowAlert);

    // 4. 悬停滚轮临时切换：AI -> 外设电量（最低电量 18% 优先 + 低电告警） -> 系统性能 -> 回到 AI
    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::WirelessBattery);
    assert(d.percent == 18);
    assert(d.lowAlert);
    assert(d.wheelOverridden);

    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::SystemMetrics);
    assert(d.percent == 22);

    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::AiQuota);
    assert(!d.wheelOverridden);

    // 5. AI 单次失败容错（failures == 1 < 2，仍沿用上次快照）
    in.aiConsecutiveFailures = 1;
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::AiQuota);

    // 6. AI 连续失败 >= 2，平滑降级至优先级 2：无线外设电量
    in.aiConsecutiveFailures = 2;
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::WirelessBattery);
    assert(d.percent == 18);

    // 7. 无线外设断开：2s 内保持宽限，满 2s 后降级至优先级 3：系统性能
    in.wirelessBatteries.clear();
    in.nowMs = 20000;
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::WirelessBattery);
    in.nowMs = 21999;
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::WirelessBattery);
    in.nowMs = 22000;
    d = engine.evaluate(cfg, in);
    assert(d.activeSource == idle::Source::SystemMetrics);

    // 8. 切歌离场防抖（1800ms）：先恢复播放，再突然丢失会话
    in.hasMediaSession = true;
    in.mediaPlaying = true;
    in.nowMs = 23000;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::Playing);

    in.hasMediaSession = false;
    in.mediaPlaying = false;
    in.nowMs = 23500;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::Debounce);
    in.nowMs = 25299;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::Debounce);
    in.nowMs = 25300;
    d = engine.evaluate(cfg, in);
    assert(d.phase == idle::Phase::Idle);
}

static void testTaskbarFittsAndAvoidance() {
    // 1. 三级空间分级
    assert(classifyTaskbarSpace(300.0) == TaskbarSpaceTier::Full);
    assert(classifyTaskbarSpace(260.0) == TaskbarSpaceTier::Full);
    assert(classifyTaskbarSpace(259.0) == TaskbarSpaceTier::Compact);
    assert(classifyTaskbarSpace(150.0) == TaskbarSpaceTier::Compact);
    assert(classifyTaskbarSpace(149.0) == TaskbarSpaceTier::Hidden);

    // 2. 底部任务栏 0px 费茨定律热区 + 自动避让应用图标区
    TaskbarProbe probe{};
    probe.taskbar = {0, 1032, 1920, 1080}; // 48px 高
    probe.tray = RECT{1720, 1032, 1920, 1080};
    probe.appIcons = RECT{700, 1032, 1220, 1080};
    probe.centered = true;

    auto dock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    assert(dock.spaceTier == TaskbarSpaceTier::Full);
    auto geom = computeTaskbarGeometry(dock, false, 340.0f);
    assert(geom.showControls);
    // 视觉胶囊居中留白，但命中盒下沿必须严格贴齐画布底边（即屏幕底边 0px）
    assert(geom.capsule.top + geom.capsule.height < taskbarCanvasHeight);
    assert(std::abs((geom.capsuleHit.top + geom.capsuleHit.height) - taskbarCanvasHeight) < 0.01f);
    assert(geom.capsuleHit.contains(geom.capsule.left + 10.f, taskbarCanvasHeight - 0.5f));

    // 3. 顶部任务栏 0px 贴边热区
    auto topGeom = computeTaskbarGeometry(dock, true, 340.0f);
    assert(topGeom.capsuleHit.top == 0.f);
    assert(topGeom.capsuleHit.contains(topGeom.capsule.left + 10.f, 0.5f));

    // 4. 空间紧张（200dp）折叠控制按钮
    probe.appIcons = RECT{220, 1032, 1540, 1080};
    auto compactDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    assert(compactDock.spaceTier == TaskbarSpaceTier::Compact);
    auto compactGeom = computeTaskbarGeometry(compactDock, false, 340.0f);
    assert(!compactGeom.showControls);

    // 5. 空间不足（<150dp）自动暂隐，关闭自动避让则回退 Full
    probe.appIcons = RECT{120, 1032, 1620, 1080};
    auto hiddenDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    assert(hiddenDock.spaceTier == TaskbarSpaceTier::Hidden);
    auto manualDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, false);
    assert(manualDock.spaceTier == TaskbarSpaceTier::Full);

    // 6. Win11 小任务栏（32dp）适配
    probe.taskbar = {0, 1048, 1920, 1080};
    probe.appIcons = RECT{700, 1048, 1220, 1080};
    auto smallDock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    assert(std::abs(smallDock.taskbarHeightDp - 32.0) < 0.1);
    auto smallGeom = computeTaskbarGeometry(smallDock, false, 340.0f);
    assert(smallGeom.capsule.height <= 30.f);
}

static void testHandleLeakZeroRegression() {
    // 压测 300 次内核事件句柄 + GDI 区域创建销毁 + 窗口区域脏标记去重，验证句柄与 GDI 零泄露
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"DotIsle.HandleStressTest";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 400, 200,
        nullptr, nullptr, wc.hInstance, nullptr);
    assert(hwnd != nullptr);

    auto base = captureResourceSnapshot();
    WindowRegionKey cache{};
    for (int i = 0; i < 300; ++i) {
        UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        assert(static_cast<bool>(ev));
        WindowRegionKey key{};
        key.valid = true;
        key.l1 = 10 + (i % 5);
        key.t1 = 10;
        key.r1 = 260 + (i % 5);
        key.b1 = 52;
        key.d1 = 42;
        key.hasSecond = (i % 2 == 0);
        key.secondElliptic = true;
        key.l2 = 270;
        key.t2 = 10;
        key.r2 = 312;
        key.b2 = 52;
        assert(applyWindowRegion(hwnd, key, cache));
        // 重复相同键应直接命中脏标记去重
        assert(applyWindowRegion(hwnd, key, cache));
    }
    auto after = captureResourceSnapshot();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    long diffKernel = static_cast<long>(after.kernelHandles) - static_cast<long>(base.kernelHandles);
    long diffGdi = static_cast<long>(after.gdiObjects) - static_cast<long>(base.gdiObjects);
    long diffUser = static_cast<long>(after.userObjects) - static_cast<long>(base.userObjects);
    std::printf("[HandleStress] kernel=%+ld gdi=%+ld user=%+ld\n", diffKernel, diffGdi, diffUser);
    assert(std::abs(diffKernel) <= 2);
    assert(std::abs(diffGdi) <= 2);
    assert(std::abs(diffUser) <= 2);

    // 1000 次注册表 + DIB/DC + HRGN 混合零泄漏压测（先预热 1 次消除 Windows 首次根键缓存噪音）
    {
        UniqueRegKey warm;
        RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, warm.put());
    }
    auto regBase = captureResourceSnapshot();
    for (int i = 0; i < 1000; ++i) {
        UniqueRegKey rk;
        RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, rk.put());
        UniqueGdiObj<HRGN> rgn(CreateRoundRectRgn(0, 0, 64, 64, 16, 16));
        assert(rgn);
        HDC sdc = GetDC(nullptr);
        if (sdc) {
            HDC mdc = CreateCompatibleDC(sdc);
            if (mdc) DeleteDC(mdc);
            ReleaseDC(nullptr, sdc);
        }
    }
    auto regAfter = captureResourceSnapshot();
    long dk2 = static_cast<long>(regAfter.kernelHandles) - static_cast<long>(regBase.kernelHandles);
    long dg2 = static_cast<long>(regAfter.gdiObjects) - static_cast<long>(regBase.gdiObjects);
    long du2 = static_cast<long>(regAfter.userObjects) - static_cast<long>(regBase.userObjects);
    std::printf("[HandleStress1000] kernel=%+ld gdi=%+ld user=%+ld\n", dk2, dg2, du2);
    assert(std::abs(dk2) <= 2);
    assert(dg2 == 0);
    assert(du2 == 0);
}

static void testSideDockLayoutAndLatin() {
    // 1. 纯英文 / 中英混排判定
    assert(!sidedock::isLatinDominant(L"晚风经过海岸"));
    assert(!sidedock::isLatinDominant(L"夜の向こう 2026"));
    assert(sidedock::isLatinDominant(L"Never Gonna Give You Up"));
    assert(sidedock::isLatinDominant(L"Hello World 123"));

    // 2. 上半屏贴左：36dp 严格宽度 + 10dp 呼吸缝 + 向下展开
    RECT work{0, 0, 1920, 1032};
    auto topLeft = sidedock::computePlacement(work, false, 0.15, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.0);
    assert(topLeft.capsule.width == 36.f);
    assert(topLeft.capsule.left == 0.f);
    assert(topLeft.card.left == 10.f);
    assert(!topLeft.stackUp);

    // 3. 下半屏贴右：自动向上堆叠，窗口底边严禁越过 work.bottom（任务栏上沿）
    auto botRight = sidedock::computePlacement(work, true, 0.95, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.0);
    assert(botRight.capsule.width == 36.f);
    assert(botRight.capsule.left + botRight.capsule.width == sidedock::kCanvasWidth);
    assert(botRight.card.left + botRight.card.width == sidedock::kCanvasWidth - 10.f);
    assert(botRight.stackUp);
    assert(botRight.winY + botRight.winH <= work.bottom);
}

static void testFullscreenGuardStateMachine() {
    using namespace island::fullscreen;

    constexpr MonitorId mon1 = 0x1001;
    constexpr MonitorId mon2 = 0x2002;
    constexpr Rect bounds1{0, 0, 1920, 1080};
    constexpr Rect bounds2{1920, 0, 3840, 1080};
    constexpr Rect windowed1{200, 120, 1480, 840};
    constexpr Rect windowed2{2100, 120, 3300, 840};

    auto makeWin = [](WindowHandle h, MonitorId m, Rect b, WindowRole role = WindowRole::NormalApp,
                      bool exists = true, bool visible = true, bool minimized = false,
                      bool captionedMax = false) {
        WindowSnapshot s{};
        s.handle = h;
        s.monitor = m;
        s.bounds = b;
        s.role = role;
        s.exists = exists;
        s.visible = visible;
        s.minimized = minimized;
        s.captionedMaximized = captionedMax;
        return s;
    };

    FullscreenGuard guard;
    EvaluationInput in{};
    in.enabled = true;
    in.islandMonitor = mon1;
    in.islandMonitorBounds = bounds1;
    in.coverTolerancePx = 2;

    // 1. 桌面壳层、DotIsle 自身、控制中心、系统临时浮层即使铺满屏幕也不可触发全屏免打扰
    for (auto role : {WindowRole::DesktopShell, WindowRole::DotIsleSelf, WindowRole::ControlCenter, WindowRole::SystemTransient}) {
        in.foreground = makeWin(0xA0, mon1, bounds1, role);
        auto r = guard.evaluate(in);
        assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::Inactive);
    }

    // 2. 前台全屏窗口触发免打扰并记忆句柄与显示器标识
    const auto game1 = makeWin(0x101, mon1, bounds1);
    in.foreground = game1;
    in.remembered = {};
    auto r = guard.evaluate(in);
    assert(r.active && r.triggerWindow == 0x101 && r.triggerMonitor == mon1);
    assert(r.reason == TransitionReason::EnteredFromForeground);

    // 3. 同一全屏窗口保持前台 -> 维持免打扰
    in.remembered = game1;
    r = guard.evaluate(in);
    assert(r.active && r.triggerWindow == 0x101 && r.reason == TransitionReason::HeldSameTarget);

    // 4. 焦点短暂切至 DotIsle 小岛 / 控制中心 / 系统托盘弹窗 / 临时空前台，记忆窗口仍全屏 -> 维持免打扰不抖动
    in.remembered = game1;
    for (auto role : {WindowRole::DotIsleSelf, WindowRole::ControlCenter, WindowRole::SystemTransient}) {
        in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, role);
        r = guard.evaluate(in);
        assert(r.active && r.triggerWindow == 0x101 && r.reason == TransitionReason::HeldTransientFocus);
    }
    in.foreground = {};
    r = guard.evaluate(in);
    assert(r.active && r.triggerWindow == 0x101 && r.reason == TransitionReason::HeldTransientFocus);

    // 5. 记忆窗口被最小化 -> 立即退出免打扰并清空记忆
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, true, false);
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && !guard.active() && r.reason == TransitionReason::ExitedTargetInvalid);

    // 6. 记忆窗口被隐藏 / 销毁 -> 立即退出免打扰
    in.foreground = game1;
    in.remembered = {};
    assert(guard.evaluate(in).active);
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::SystemTransient);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, false, false, false);
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetInvalid);

    in.foreground = game1;
    assert(guard.evaluate(in).active);
    in.foreground = {};
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, false, false, false, false);
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetInvalid);

    // 7. 记忆窗口退出全屏尺寸或退化为带标题栏最大化窗口 -> 立即退出免打扰
    in.foreground = game1;
    assert(guard.evaluate(in).active);
    in.foreground = makeWin(0x101, mon1, windowed1);
    in.remembered = in.foreground;
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetNotFullscreen);

    in.foreground = game1;
    assert(guard.evaluate(in).active);
    in.foreground = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, false, true);
    in.remembered = in.foreground;
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetNotFullscreen);

    // 8. 同显示器切换到另一常规非全屏窗口覆盖时 -> 正确退出免打扰
    in.foreground = game1;
    assert(guard.evaluate(in).active);
    in.foreground = makeWin(0x301, mon1, windowed1, WindowRole::NormalApp);
    in.remembered = game1;
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedReplacedByNormalWindow);

    // 9. 同显示器切换到另一全屏窗口 -> 平滑更新记忆句柄
    in.foreground = game1;
    assert(guard.evaluate(in).active);
    const auto game2 = makeWin(0x102, mon1, bounds1);
    in.foreground = game2;
    in.remembered = game1;
    r = guard.evaluate(in);
    assert(r.active && r.triggerWindow == 0x102 && r.triggerMonitor == mon1);
    assert(r.reason == TransitionReason::SwitchedFullscreenTarget);

    // 10. 多显示器场景：
    // 10a. 本显示器（mon1）全屏，前台焦点切到副屏（mon2）普通窗口 -> 本屏继续维持免打扰
    in.foreground = makeWin(0x401, mon2, windowed2, WindowRole::NormalApp);
    in.remembered = game2;
    r = guard.evaluate(in);
    assert(r.active && r.triggerWindow == 0x102 && r.reason == TransitionReason::HeldOtherMonitorFocus);

    // 10b. 记忆窗口移至副屏（mon2） -> 本屏退出免打扰
    in.remembered = makeWin(0x102, mon2, bounds2, WindowRole::NormalApp);
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetNotFullscreen);

    // 10c. 副屏（mon2）全屏不会误隐藏主屏（mon1）小岛
    in.islandMonitor = mon1;
    in.islandMonitorBounds = bounds1;
    in.foreground = makeWin(0x501, mon2, bounds2, WindowRole::NormalApp);
    in.remembered = {};
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::Inactive);

    // 11. 配置关闭全屏免打扰 -> 立即清理记忆状态，重新开启后不复活过期句柄
    in.foreground = game1;
    assert(guard.evaluate(in).active);
    in.enabled = false;
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && !guard.active() && r.reason == TransitionReason::DisabledByConfig);

    in.enabled = true;
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = game1;
    r = guard.evaluate(in);
    assert(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::Inactive);
}

static void testFullscreenWin32SnapshotAndGuard() {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"DotIsle.FullscreenSnapshotTest";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        wc.lpszClassName,
        L"DotIsle Fullscreen Snapshot Test",
        WS_POPUP | WS_VISIBLE,
        40, 40, 320, 200,
        nullptr, nullptr, wc.hInstance, nullptr);
    assert(hwnd != nullptr);

    auto snap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    assert(snap.exists);
    assert(snap.visible);
    assert(!snap.minimized);
    assert(snap.role == fullscreen::WindowRole::DotIsleSelf);
    assert(snap.bounds.valid());

    ShowWindow(hwnd, SW_MINIMIZE);
    auto minSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    assert(minSnap.exists && minSnap.minimized);

    ShowWindow(hwnd, SW_HIDE);
    auto hiddenSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    assert(hiddenSnap.exists && !hiddenSnap.visible);

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    auto destroyedSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    assert(!destroyedSnap.exists);

    fullscreen::FullscreenGuard guard;
    HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    auto disabledRes = evaluateFullscreenOnMonitor(primary, nullptr, false, guard);
    assert(!disabledRes.active && disabledRes.triggerWindow == 0);
    assert(disabledRes.reason == fullscreen::TransitionReason::DisabledByConfig);
}

int main() {
    testIdleStateMachineAndFallback();
    testTaskbarFittsAndAvoidance();
    testSideDockLayoutAndLatin();
    testFullscreenGuardStateMachine();
    testFullscreenWin32SnapshotAndGuard();
    testHandleLeakZeroRegression();
    std::puts("idle_and_taskbar_test: ALL PASS");
    return 0;
}
