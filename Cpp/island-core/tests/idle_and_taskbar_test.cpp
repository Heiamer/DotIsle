#include "idle_fallback.h"
#include "taskbar.h"
#include "sidedock.h"
#include "handles.h"
#include "host.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>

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

static void testRestartArgsAndWakeEvent() {
    // 1. 正整数 PID 解析边界
    assert(!parsePositivePid(L"").has_value());
    assert(!parsePositivePid(L"0").has_value());
    assert(!parsePositivePid(L"-12").has_value());
    assert(!parsePositivePid(L"123abc").has_value());
    assert(!parsePositivePid(L"99999999999999999999").has_value());
    assert(parsePositivePid(L"4242").value_or(0) == 4242u);

    // 2. --restart-wait-pid <pid> 与 --restart-wait-pid=<pid> 解析
    const wchar_t* argvSplit[] = {L"LyricIsland.exe", L"--restart-wait-pid", L"8812"};
    assert(parseRestartWaitPid(3, argvSplit).value_or(0) == 8812u);

    const wchar_t* argvEq[] = {L"LyricIsland.exe", L"--demo", L"--restart-wait-pid=9901"};
    assert(parseRestartWaitPid(3, argvEq).value_or(0) == 9901u);

    const wchar_t* argvMissing[] = {L"LyricIsland.exe", L"--restart-wait-pid"};
    assert(!parseRestartWaitPid(2, argvMissing).has_value());

    const wchar_t* argvBad[] = {L"LyricIsland.exe", L"--restart-wait-pid", L"0"};
    assert(!parseRestartWaitPid(3, argvBad).has_value());

    // 3. 安全引号重启命令行构造
    const std::wstring cmd = buildRestartCommandLine(L"C:\\Program Files\\DotIsle\\LyricIsland.exe", 5520);
    assert(cmd == L"\"C:\\Program Files\\DotIsle\\LyricIsland.exe\" --restart-wait-pid 5520");

    // 4. 生产/测试管道唤醒事件名隔离
    assert(instanceWakeEventName(L"LyricIsland.Native.Settings.v1") == L"Local\\DotIsle.Island.Wake");
    assert(instanceWakeEventName(L"LyricIsland.Settings.test.cpp.123") ==
        L"Local\\DotIsle.Island.Wake.LyricIsland.Settings.test.cpp.123");
}

static void testCanSeekAndHitGating() {
    // 1. 演示模式（无媒体后端）允许拖动
    assert(isMediaSeekAllowed(false, nullptr));

    // 2. 真实媒体后端：无快照或 canSeek==false（即使 duration > 0）严禁拖动
    assert(!isMediaSeekAllowed(true, nullptr));
    auto live = std::make_shared<Playback>();
    live->key = L"track-1";
    live->duration = 240.0;
    live->canSeek = false; // 例如直播流、合成时间轴或 IsPlaybackPositionEnabled()==false
    assert(!isMediaSeekAllowed(true, live));
    assert(filterMusicHit(Control::seek, true, true, live, false, true) == Control::none);
    assert(filterMusicHit(Control::seek, true, true, live, false, false) == Control::none);
    // 非 seek 控件（播放/切歌）仍正常放行
    assert(filterMusicHit(Control::play, true, true, live, false, false) == Control::play);

    // 3. 真实可拖动播放器（canSeek==true）允许 Top / Taskbar / SideDock 三处拖动
    live->canSeek = true;
    assert(isMediaSeekAllowed(true, live));
    assert(filterMusicHit(Control::seek, true, true, live, false, true) == Control::seek);
    assert(filterMusicHit(Control::seek, true, true, live, false, false) == Control::seek);

    // 4. 空曲目 key 时禁用全部媒体控制
    auto emptyTrack = std::make_shared<Playback>();
    emptyTrack->canSeek = true;
    assert(filterMusicHit(Control::seek, true, true, emptyTrack, false, false) == Control::none);
    assert(filterMusicHit(Control::play, true, true, emptyTrack, false, false) == Control::none);
    assert(filterMusicHit(Control::surface, true, true, emptyTrack, false, false) == Control::surface);
}

static void testFramePacerAndDockDirtyGuards() {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    FramePacer pacer;

    // 1. 静止态：不装填定时器（waitDue100ns == 0），零 -1 忙等钳制
    pacer.schedule(t0, PaceTier::Idle);
    assert(!pacer.armed);
    assert(pacer.waitDue100ns(t0) == 0);
    assert(pacer.clampCount == 0);

    // 2. Taskbar / SideDock 展开 30Hz 连续步进：每次推进 next > now，永不触发 -1 钳制
    auto now = t0;
    for (int step = 0; step < 60; ++step) {
        pacer.schedule(now, PaceTier::Hz30);
        assert(pacer.armed);
        const int64_t due = pacer.waitDue100ns(now);
        assert(due < -10000); // > 1ms，绝非 -1 (100ns)
        now = pacer.next;
    }
    assert(pacer.clampCount == 0);

    // 3. 1Hz 时钟模式中途 200ms 探针唤醒：pacer.due() 为 false（跳过 D2D 重绘），且不提前推移 deadline
    pacer.schedule(now, PaceTier::Hz1, true);
    const auto target1Hz = pacer.next;
    const auto midWake = now + std::chrono::milliseconds(200);
    assert(!pacer.due(midWake));
    pacer.schedule(midWake, PaceTier::Hz1);
    assert(pacer.next == target1Hz);
    assert(pacer.waitDue100ns(midWake) < -7000000); // 约剩 800ms

    // 4. 从 1Hz 切入 120Hz Morph：立刻收紧 deadline 至 ~8.33ms
    pacer.schedule(midWake, PaceTier::Hz120);
    assert(pacer.next <= midWake + std::chrono::milliseconds(9));
    assert(pacer.waitDue100ns(midWake) < -10000);
    assert(pacer.clampCount == 0);

    // 5. 动画结束后回到 Idle：立即解除定时器
    pacer.schedule(pacer.next, PaceTier::Idle);
    assert(!pacer.armed);
    assert(pacer.waitDue100ns(midWake) == 0);

    // 6. SetWindowPos 坐标/尺寸/可见性去重守卫 + Z-Order 覆盖
    WindowBoundsState bounds{};
    assert(shouldApplyWindowPos(bounds, 100, 200, 720, 260, true));
    bounds = {true, 100, 200, 720, 260, true};
    assert(!shouldApplyWindowPos(bounds, 100, 200, 720, 260, true, false));
    assert(shouldApplyWindowPos(bounds, 100, 200, 720, 260, true, true)); // Z-order 需置顶
    assert(shouldApplyWindowPos(bounds, 104, 200, 720, 260, true, false)); // 坐标变化

    // 7. SystemUsesLightTheme 缓存失效与读取稳定性
    invalidateSystemLightTaskbarCache();
    const bool firstLight = isSystemLightTaskbar();
    const bool secondLight = isSystemLightTaskbar();
    assert(firstLight == secondLight);
    invalidateSystemLightTaskbarCache();
    const bool thirdLight = isSystemLightTaskbar();
    assert(thirdLight == firstLight);

    // 8. TaskbarProbe 相等性比较（用于 200ms 探针变更置脏）
    std::optional<TaskbarProbe> p1 = TaskbarProbe{nullptr, RECT{0, 1032, 1920, 1080}, RECT{1720, 1032, 1920, 1080}, true, std::nullopt};
    std::optional<TaskbarProbe> p2 = p1;
    assert(sameTaskbarProbe(p1, p2));
    p2->centered = false;
    assert(!sameTaskbarProbe(p1, p2));
}

int main() {
    testIdleStateMachineAndFallback();
    testTaskbarFittsAndAvoidance();
    testSideDockLayoutAndLatin();
    testRestartArgsAndWakeEvent();
    testCanSeekAndHitGating();
    testFramePacerAndDockDirtyGuards();
    testHandleLeakZeroRegression();
    std::puts("idle_and_taskbar_test: ALL PASS");
    return 0;
}
