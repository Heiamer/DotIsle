#include "idle_fallback.h"
#include "taskbar.h"
#include "fullscreen_detector.h"
#include "surface_visibility.h"
#include "sidedock.h"
#include "handles.h"
#include "loop_cache.h"
#include "widget_grid.h"
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace island;

static void checkImpl(bool condition, const char* expr, const char* file, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
        std::exit(1);
    }
}
#define TEST_CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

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
    TEST_CHECK(d.phase == idle::Phase::Playing);
    TEST_CHECK(!d.stopMediaAnimation);
    TEST_CHECK(d.aiReady && d.batteryReady && d.systemReady);

    // 2. 暂停宽限（0..14.9s）：保留曲目但立即停止动画
    in.mediaPlaying = false;
    in.nowMs = 2000;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::PausedGrace);
    TEST_CHECK(d.stopMediaAnimation);

    in.nowMs = 16999;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::PausedGrace);

    // 3. 超过 15s 进入 Idle，优先命中优先级 1：AI 配额
    in.nowMs = 17000;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::Idle);
    TEST_CHECK(d.activeSource == idle::Source::AiQuota);
    TEST_CHECK(d.percent == 78);
    TEST_CHECK(!d.lowAlert);

    // 4. 悬停滚轮临时切换：AI -> 外设电量（最低电量 18% 优先 + 低电告警） -> 系统性能 -> 回到 AI
    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::WirelessBattery);
    TEST_CHECK(d.percent == 18);
    TEST_CHECK(d.lowAlert);
    TEST_CHECK(d.wheelOverridden);

    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::SystemMetrics);
    TEST_CHECK(d.percent == 22);
    TEST_CHECK(d.title == L"CPU 22% · RAM 54%");
    TEST_CHECK(d.subtitle == L"↓128K ↑16K");

    // 验证 MB/s 与边界网速格式化
    in.netRxKbps = 2560.0;
    in.netTxKbps = 1536.0;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::SystemMetrics);
    TEST_CHECK(d.subtitle == L"↓2.5M ↑1.5M");

    in.netRxKbps = 1024.0;
    in.netTxKbps = 0.0;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.subtitle == L"↓1.0M ↑0K");

    in.netRxKbps = 128.0;
    in.netTxKbps = 16.0;

    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::AiQuota);
    TEST_CHECK(!d.wheelOverridden);

    // 5. AI 单次失败容错（failures == 1 < 2，仍沿用上次快照）
    in.aiConsecutiveFailures = 1;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::AiQuota);

    // 6. AI 连续失败 >= 2，平滑降级至优先级 2：无线外设电量
    in.aiConsecutiveFailures = 2;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::WirelessBattery);
    TEST_CHECK(d.percent == 18);

    // 7. 无线外设断开：2s 内保持宽限，满 2s 后降级至优先级 3：系统性能
    in.wirelessBatteries.clear();
    in.nowMs = 20000;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::WirelessBattery);
    in.nowMs = 21999;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::WirelessBattery);
    in.nowMs = 22000;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.activeSource == idle::Source::SystemMetrics);

    // 8. 切歌离场防抖（1800ms）：先恢复播放，再突然丢失会话
    in.hasMediaSession = true;
    in.mediaPlaying = true;
    in.nowMs = 23000;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::Playing);

    in.hasMediaSession = false;
    in.mediaPlaying = false;
    in.nowMs = 23500;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::Debounce);
    in.nowMs = 25299;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::Debounce);
    in.nowMs = 25300;
    d = engine.evaluate(cfg, in);
    TEST_CHECK(d.phase == idle::Phase::Idle);
}

static void testTaskbarFittsAndAvoidance() {
    // 1. 三级空间分级
    TEST_CHECK(classifyTaskbarSpace(300.0) == TaskbarSpaceTier::Full);
    TEST_CHECK(classifyTaskbarSpace(260.0) == TaskbarSpaceTier::Full);
    TEST_CHECK(classifyTaskbarSpace(259.0) == TaskbarSpaceTier::Compact);
    TEST_CHECK(classifyTaskbarSpace(150.0) == TaskbarSpaceTier::Compact);
    TEST_CHECK(classifyTaskbarSpace(149.0) == TaskbarSpaceTier::Hidden);

    // 2. 底部任务栏 0px 费茨定律热区 + 自动避让应用图标区
    TaskbarProbe probe{};
    probe.taskbar = {0, 1032, 1920, 1080}; // 48px 高
    probe.tray = RECT{1720, 1032, 1920, 1080};
    probe.appIcons = RECT{700, 1032, 1220, 1080};
    probe.centered = true;

    auto dock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    TEST_CHECK(dock.spaceTier == TaskbarSpaceTier::Full);
    auto geom = computeTaskbarGeometry(dock, false, 340.0f);
    TEST_CHECK(geom.showControls);
    // 视觉胶囊居中留白，但命中盒下沿必须严格贴齐画布底边（即屏幕底边 0px）
    TEST_CHECK(geom.capsule.top + geom.capsule.height < taskbarCanvasHeight);
    TEST_CHECK(std::abs((geom.capsuleHit.top + geom.capsuleHit.height) - taskbarCanvasHeight) < 0.01f);
    TEST_CHECK(geom.capsuleHit.contains(geom.capsule.left + 10.f, taskbarCanvasHeight - 0.5f));

    // 3. 顶部任务栏 0px 贴边热区
    auto topGeom = computeTaskbarGeometry(dock, true, 340.0f);
    TEST_CHECK(topGeom.capsuleHit.top == 0.f);
    TEST_CHECK(topGeom.capsuleHit.contains(topGeom.capsule.left + 10.f, 0.5f));

    // 4. 空间紧张（200dp）折叠控制按钮
    probe.appIcons = RECT{220, 1032, 1540, 1080};
    auto compactDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    TEST_CHECK(compactDock.spaceTier == TaskbarSpaceTier::Compact);
    auto compactGeom = computeTaskbarGeometry(compactDock, false, 340.0f);
    TEST_CHECK(!compactGeom.showControls);

    // 5. 空间不足（<150dp）自动暂隐，关闭自动避让则回退 Full
    probe.appIcons = RECT{120, 1032, 1620, 1080};
    auto hiddenDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    TEST_CHECK(hiddenDock.spaceTier == TaskbarSpaceTier::Hidden);
    auto manualDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, false);
    TEST_CHECK(manualDock.spaceTier == TaskbarSpaceTier::Full);

    // 6. Win11 小任务栏（32dp）适配
    probe.taskbar = {0, 1048, 1920, 1080};
    probe.appIcons = RECT{700, 1048, 1220, 1080};
    auto smallDock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    TEST_CHECK(std::abs(smallDock.taskbarHeightDp - 32.0) < 0.1);
    auto smallGeom = computeTaskbarGeometry(smallDock, false, 340.0f);
    TEST_CHECK(smallGeom.capsule.height <= 30.f);
}

static void testHandleLeakZeroRegression() {
    // 压测 300 次内核事件句柄 + GDI 区域创建销毁 + 窗口区域脏标记去重，验证句柄与 GDI 零泄露
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"DotIsle.HandleStressTest";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 400, 200, nullptr, nullptr,
                                wc.hInstance, nullptr);
    TEST_CHECK(hwnd != nullptr);

    auto base = captureResourceSnapshot();
    WindowRegionKey cache{};
    for (int i = 0; i < 300; ++i) {
        UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        TEST_CHECK(static_cast<bool>(ev));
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
        TEST_CHECK(applyWindowRegion(hwnd, key, cache));
        // 重复相同键应直接命中脏标记去重
        TEST_CHECK(applyWindowRegion(hwnd, key, cache));
    }
    auto after = captureResourceSnapshot();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    long diffKernel = static_cast<long>(after.kernelHandles) - static_cast<long>(base.kernelHandles);
    long diffGdi = static_cast<long>(after.gdiObjects) - static_cast<long>(base.gdiObjects);
    long diffUser = static_cast<long>(after.userObjects) - static_cast<long>(base.userObjects);
    std::printf("[HandleStress] kernel=%+ld gdi=%+ld user=%+ld\n", diffKernel, diffGdi, diffUser);
    TEST_CHECK(std::abs(diffKernel) <= 2);
    TEST_CHECK(std::abs(diffGdi) <= 2);
    TEST_CHECK(std::abs(diffUser) <= 2);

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
        TEST_CHECK(rgn);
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
    TEST_CHECK(std::abs(dk2) <= 2);
    TEST_CHECK(dg2 == 0);
    TEST_CHECK(du2 == 0);
}

static void testSideDockLayoutAndLatin() {
    // 1. 纯英文 / 中英混排判定
    TEST_CHECK(!sidedock::isLatinDominant(L"晚风经过海岸"));
    TEST_CHECK(!sidedock::isLatinDominant(L"夜の向こう 2026"));
    TEST_CHECK(sidedock::isLatinDominant(L"Never Gonna Give You Up"));
    TEST_CHECK(sidedock::isLatinDominant(L"Hello World 123"));

    // 2. 上半屏贴左：36dp 严格宽度 + 10dp 呼吸缝 + 向下展开
    RECT work{0, 0, 1920, 1032};
    auto topLeft = sidedock::computePlacement(work, false, 0.15, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.0);
    TEST_CHECK(topLeft.capsule.width == 36.f);
    TEST_CHECK(topLeft.capsule.left == 0.f);
    TEST_CHECK(topLeft.card.left == 10.f);
    TEST_CHECK(!topLeft.stackUp);

    // 3. 下半屏贴右：自动向上堆叠，窗口底边严禁越过 work.bottom（任务栏上沿）
    auto botRight = sidedock::computePlacement(work, true, 0.95, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.0);
    TEST_CHECK(botRight.capsule.width == 36.f);
    TEST_CHECK(botRight.capsule.left + botRight.capsule.width == sidedock::kCanvasWidth);
    TEST_CHECK(botRight.card.left + botRight.card.width == sidedock::kCanvasWidth - 10.f);
    TEST_CHECK(botRight.stackUp);
    TEST_CHECK(botRight.winY + botRight.winH <= work.bottom);
}

static void testLoopCachesAndGates() {
    // 1. DisplayCache: 首次枚举后缓存，空闲唤醒零枚举，WM_DISPLAYCHANGE / WM_DPICHANGED / SPI_SETWORKAREA 失效后重新枚举
    struct MockDisplay {
        int id = 0;
        uint32_t dpi = 96;
    };
    DisplayCache<MockDisplay> dispCache;
    int enumCalls = 0;
    auto fetchDisplays = [&]() -> std::vector<MockDisplay> {
        ++enumCalls;
        return {{1, 96}};
    };
    const auto& firstList = dispCache.get(fetchDisplays);
    TEST_CHECK(enumCalls == 1);
    TEST_CHECK(firstList.size() == 1);
    const uint64_t gen1 = dispCache.generation();
    for (int i = 0; i < 50; ++i) {
        const auto& cached = dispCache.get(fetchDisplays);
        TEST_CHECK(cached.size() == 1);
    }
    TEST_CHECK(enumCalls == 1); // 50 次空闲唤醒零次重新枚举
    TEST_CHECK(dispCache.generation() == gen1);

    dispCache.invalidate(); // 模拟 WM_DISPLAYCHANGE / WM_DPICHANGED / SPI_SETWORKAREA
    TEST_CHECK(dispCache.isDirty());
    (void)dispCache.get(fetchDisplays);
    TEST_CHECK(enumCalls == 2);
    TEST_CHECK(dispCache.generation() > gen1);

    // 2. TaskbarSystemCache: 缓存 isSystemLightTaskbar / isTaskbarCentered，仅在 WM_SETTINGCHANGE / TaskbarCreated 失效后重读注册表
    TaskbarSystemCache sysCache;
    int lightReads = 0, centeredReads = 0;
    bool mockLight = false, mockCentered = true;
    auto readLight = [&]() {
        ++lightReads;
        return mockLight;
    };
    auto readCentered = [&]() {
        ++centeredReads;
        return mockCentered;
    };

    TEST_CHECK(!sysCache.lightTheme(readLight));
    TEST_CHECK(sysCache.centered(readCentered));
    for (int i = 0; i < 50; ++i) {
        TEST_CHECK(!sysCache.lightTheme(readLight));
        TEST_CHECK(sysCache.centered(readCentered));
    }
    TEST_CHECK(lightReads == 1);
    TEST_CHECK(centeredReads == 1);

    mockLight = true;
    mockCentered = false;
    sysCache.invalidate(); // 模拟 WM_SETTINGCHANGE / TaskbarCreated
    TEST_CHECK(!sysCache.hasLightTheme());
    TEST_CHECK(!sysCache.hasCentered());
    TEST_CHECK(sysCache.lightTheme(readLight));
    TEST_CHECK(!sysCache.centered(readCentered));
    TEST_CHECK(lightReads == 2);
    TEST_CHECK(centeredReads == 2);

    // 3. TaskbarProbeThrottle: 节流至 200ms 探测节拍 + 单次探测复用 + 变更检测
    TaskbarProbeThrottle<HMONITOR, TaskbarProbe> probeThrottle;
    HMONITOR mon1 = reinterpret_cast<HMONITOR>(static_cast<uintptr_t>(1));
    HMONITOR mon2 = reinterpret_cast<HMONITOR>(static_cast<uintptr_t>(2));
    int probeCalls = 0, suppressCalls = 0;
    TaskbarProbe mockProbe{};
    mockProbe.hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x100));
    mockProbe.taskbar = {0, 1032, 1920, 1080};
    mockProbe.tray = RECT{1720, 1032, 1920, 1080};
    mockProbe.centered = true;
    bool mockSuppressed = false;

    auto runProbe = [&](HMONITOR) -> std::optional<TaskbarProbe> {
        ++probeCalls;
        return mockProbe;
    };
    auto runSuppress = [&](HMONITOR, const std::optional<TaskbarProbe>&) -> bool {
        ++suppressCalls;
        return mockSuppressed;
    };

    // 首次必须探测并标记变更
    TEST_CHECK(probeThrottle.refreshIfNeeded(false, mon1, runProbe, runSuppress));
    TEST_CHECK(probeCalls == 1 && suppressCalls == 1);
    TEST_CHECK(probeThrottle.probe().has_value());
    TEST_CHECK(*probeThrottle.probe() == mockProbe);

    // 60Hz 动画帧期间（shellProbeTick == false）跳过探测，复用单次探测结果
    for (int f = 0; f < 12; ++f) {
        TEST_CHECK(!probeThrottle.refreshIfNeeded(false, mon1, runProbe, runSuppress));
    }
    TEST_CHECK(probeCalls == 1 && suppressCalls == 1);

    // 200ms 节拍到达但任务栏未变化：探测 1 次且返回 false（不触发重绘）
    TEST_CHECK(!probeThrottle.refreshIfNeeded(true, mon1, runProbe, runSuppress));
    TEST_CHECK(probeCalls == 2 && suppressCalls == 2);

    // 200ms 节拍检测到托盘移动或抑制变化：返回 true（触发脏重绘）
    mockProbe.tray = RECT{1680, 1032, 1920, 1080};
    TEST_CHECK(probeThrottle.refreshIfNeeded(true, mon1, runProbe, runSuppress));
    TEST_CHECK(probeCalls == 3 && suppressCalls == 3);

    // 切换显示器立即重新探测
    TEST_CHECK(probeThrottle.refreshIfNeeded(false, mon2, runProbe, runSuppress));
    TEST_CHECK(probeCalls == 4 && suppressCalls == 4);

    // 显式失效（如 TaskbarCreated / WM_DISPLAYCHANGE）后下次立即探测
    probeThrottle.invalidate();
    TEST_CHECK(probeThrottle.shouldRunProbe(false, mon2));
    mockSuppressed = true;
    TEST_CHECK(probeThrottle.refreshIfNeeded(false, mon2, runProbe, runSuppress));
    TEST_CHECK(probeThrottle.suppressed());
    TEST_CHECK(probeCalls == 5 && suppressCalls == 5);

    // 4. WindowPlacementCache: 窗口边界/DPI/可见性一致时跳过 SetWindowPos
    WindowPlacementCache placeCache{};
    TEST_CHECK(placeCache.needsUpdate(100, 200, 720, 260, 96, true));
    placeCache.record(100, 200, 720, 260, 96, true);
    TEST_CHECK(!placeCache.needsUpdate(100, 200, 720, 260, 96, true));
    TEST_CHECK(placeCache.needsUpdate(104, 200, 720, 260, 96, true));  // X 变化
    TEST_CHECK(placeCache.needsUpdate(100, 200, 720, 260, 120, true)); // DPI 变化
    TEST_CHECK(placeCache.needsUpdate(100, 200, 720, 260, 96, false)); // 窗口当前不可见
    placeCache.reset();
    TEST_CHECK(placeCache.needsUpdate(100, 200, 720, 260, 96, true));

    // 5. FrameGate: 空闲脏门控零重绘 + 60Hz 动画截止时间防空转
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    const auto interval60 = std::chrono::nanoseconds(16666667);
    auto deadline = t0;

    // 空闲状态（visible=true, dirty=false, animate=false）：60s 内 300 次 200ms 唤醒均应跳过渲染
    int idleDraws = 0;
    for (int tick = 1; tick <= 300; ++tick) {
        auto now = t0 + std::chrono::milliseconds(tick * 200);
        if (FrameGate::shouldRender(true, false, false, now, deadline)) ++idleDraws;
    }
    TEST_CHECK(idleDraws == 0);

    // 脏标记置位或窗口尚未可见时必须渲染
    TEST_CHECK(FrameGate::shouldRender(true, true, false, t0, deadline));
    TEST_CHECK(FrameGate::shouldRender(false, false, false, t0, deadline));

    // 60Hz 动画态：提前消息唤醒不重绘且不推迟截止时间，到点渲染并推进 deadline
    deadline = FrameGate::advanceDeadline(t0, deadline, interval60, true);
    TEST_CHECK(!FrameGate::shouldRender(true, false, true, t0 + std::chrono::milliseconds(5), deadline));
    auto kept = FrameGate::advanceDeadline(t0 + std::chrono::milliseconds(5), deadline, interval60, false);
    TEST_CHECK(kept == deadline);
    TEST_CHECK(FrameGate::shouldRender(true, false, true, deadline, deadline));
    auto nextDeadline = FrameGate::advanceDeadline(deadline, deadline, interval60, true);
    TEST_CHECK(nextDeadline == deadline + interval60);

    // 6. SideDockSpringGate: 弹簧收敛且目标未变时跳过 7 轴弹簧步进，目标变更或重置后恢复步进
    SideDockSpringGate springGate{};
    TEST_CHECK(springGate.needsStep(0.f, 16.f, 36.f, 168.f, 18.0, 0.0, 0.0, false, false));
    springGate.recordResult(0.f, 16.f, 36.f, 168.f, 18.0, 0.0, 0.0, true);
    TEST_CHECK(springGate.isMoving());
    TEST_CHECK(springGate.needsStep(0.f, 16.f, 36.f, 168.f, 18.0, 0.0, 0.0, true, false)); // 仍在运动
    springGate.recordResult(0.f, 16.f, 36.f, 168.f, 18.0, 0.0, 0.0, false);
    TEST_CHECK(!springGate.isMoving());
    TEST_CHECK(
        !springGate.needsStep(0.f, 16.f, 36.f, 168.f, 18.0, 0.0, 0.0, true, false)); // 已收敛且目标一致，跳过步进
    TEST_CHECK(springGate.needsStep(10.f, 16.f, 404.f, 168.f, 22.0, 1.0, 0.0, true, false)); // 展开目标变化，恢复步进
    springGate.reset();
    TEST_CHECK(springGate.needsStep(0.f, 16.f, 36.f, 168.f, 18.0, 0.0, 0.0, true, false));
}

static void testUnifiedIdleVisibilityAndNoticeOverride() {
    // 1. Unified 3-mode idle auto-hide when IslandKeepVisibleEnabled == false (passive clock / collapsed clipboard / idle music)
    for (Card passiveCard : {Card::music, Card::clock, Card::clipboard}) {
        SurfaceVisibilityInputs in{};
        in.card = passiveCard;
        in.cardId =
            (passiveCard == Card::clock) ? L"resident" : (passiveCard == Card::clipboard ? L"clipboard" : L"music");
        in.tier = 0;
        in.keepVisible = false;
        in.persistentMode = persistent::Mode::AlwaysOn;
        in.hasMediaService = true;
        in.liveReady = true;
        in.liveHasTrack = false;
        in.playing = false;
        in.idlePhase = idle::Phase::Idle;
        in.idleActiveSource = idle::Source::None;
        in.taskbarEnabled = true;
        in.taskbarAlwaysShow = false;
        in.sideDockActive = true;
        in.sideModeActive = true;

        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(!vis.residentEnabled);
        TEST_CHECK(vis.idleEligibleCard);
        TEST_CHECK(vis.topQuiet);
        TEST_CHECK(vis.islandQuietHidden);
        TEST_CHECK(vis.tbQuiet);
        TEST_CHECK(vis.sideIdleHidden);
        TEST_CHECK(vis.paused);
        TEST_CHECK(vis.renderPaused);
    }

    // 2. ActiveOnly mode with keepVisible == true still auto-hides Top / SideDock / Taskbar
    {
        SurfaceVisibilityInputs in{};
        in.card = Card::clock;
        in.cardId = L"resident";
        in.tier = 0;
        in.keepVisible = true;
        in.persistentMode = persistent::Mode::ActiveOnly;
        in.hasMediaService = true;
        in.liveReady = true;
        in.liveHasTrack = false;
        in.idlePhase = idle::Phase::Idle;
        in.idleActiveSource = idle::Source::None;
        in.taskbarEnabled = true;
        in.taskbarAlwaysShow = false;
        in.sideDockActive = true;
        in.sideModeActive = true;

        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(!vis.residentEnabled);
        TEST_CHECK(vis.islandQuietHidden);
        TEST_CHECK(vis.tbQuiet);
        TEST_CHECK(vis.sideIdleHidden);
    }

    // 3. Real active foreground tasks (timer / todo / aiSession / im / shelf / extension / practice) never idle-hide
    for (Card activeCard :
         {Card::timer, Card::todo, Card::aiSession, Card::im, Card::shelf, Card::extension, Card::quota, Card::inbox}) {
        SurfaceVisibilityInputs in{};
        in.card = activeCard;
        in.tier = 0;
        in.keepVisible = false;
        in.persistentMode = persistent::Mode::ActiveOnly;
        in.hasMediaService = true;
        in.liveReady = true;
        in.liveHasTrack = false;
        in.idlePhase = idle::Phase::Idle;
        in.idleActiveSource = idle::Source::None;
        in.idleHideCapsule = true;
        in.sideDockActive = true;
        in.sideModeActive = true;

        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(!vis.idleEligibleCard);
        TEST_CHECK(!vis.topQuiet);
        TEST_CHECK(!vis.islandQuietHidden);
        TEST_CHECK(!vis.tbQuiet);
        TEST_CHECK(!vis.sideIdleHidden);
    }
    {
        // Practice tutorial uses Card::clock with id "practice:first" -> never idle-hidden
        SurfaceVisibilityInputs in{};
        in.card = Card::clock;
        in.cardId = L"practice:first";
        in.keepVisible = false;
        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(!vis.idleEligibleCard);
        TEST_CHECK(!vis.islandQuietHidden);
    }

    // 4. Taskbar tbQuiet + residentEnabled == true: primary top island MUST stay hidden (no resurrection!)
    {
        SurfaceVisibilityInputs in{};
        in.card = Card::music;
        in.cardId = L"music";
        in.tier = 0;
        in.keepVisible = true;
        in.persistentMode = persistent::Mode::AlwaysOn;
        in.hasMediaService = true;
        in.liveReady = true;
        in.liveHasTrack = false;
        in.playing = false;
        in.idlePhase = idle::Phase::Idle;
        in.idleActiveSource = idle::Source::None;
        in.idleHideCapsule = false;
        in.taskbarEnabled = true;
        in.taskbarAlwaysShow = false;
        in.taskbarShown = false; // taskbar.clear() hid the taskbar window

        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(vis.residentEnabled);
        TEST_CHECK(!vis.islandQuietHidden);
        TEST_CHECK(vis.tbQuiet);
        TEST_CHECK(vis.mainHiddenForTaskbar);
        TEST_CHECK(vis.paused);
        TEST_CHECK(vis.renderPaused);
        TEST_CHECK(vis.secondarySuspended);
    }

    // 5. Card::notice penetrates Taskbar and SideDock suppression to display high-priority alerts on primary island
    {
        SurfaceVisibilityInputs in{};
        in.card = Card::notice;
        in.cardId = L"notice";
        in.keepVisible = true;
        in.persistentMode = persistent::Mode::AlwaysOn;
        in.taskbarEnabled = true;
        in.taskbarShown = true;
        in.sideDockActive = true;
        in.sideShown = true;

        const auto vis = evaluateSurfaceVisibility(in);
        TEST_CHECK(!vis.mainHiddenForTaskbar);
        TEST_CHECK(!vis.mainHiddenForSide);
        TEST_CHECK(!vis.paused);
        TEST_CHECK(!vis.renderPaused);
    }
}

static void testTaskbarHoverCollapseAndDpiRegion() {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    TaskbarHoverState hs{};

    // 1. 150ms hover expand
    hs.onPointerEnter(true, false, L"Hover", t0);
    TEST_CHECK(hs.hoverEntering && !hs.hoverLeaving);
    TEST_CHECK(hs.nextDeadline().has_value() && *hs.nextDeadline() == t0 + std::chrono::milliseconds(150));
    TEST_CHECK(hs.poll(t0 + std::chrono::milliseconds(149), true, 0u, L"Hover", false, false) ==
               TaskbarHoverAction::None);
    TEST_CHECK(hs.poll(t0 + std::chrono::milliseconds(150), true, 0u, L"Hover", false, false) ==
               TaskbarHoverAction::Expand);
    TEST_CHECK(!hs.hoverEntering);

    // 2. 380ms leave collapse
    const auto tLeave = t0 + std::chrono::milliseconds(500);
    hs.onPointerLeave(true, L"Hover", false, false, tLeave);
    TEST_CHECK(hs.hoverLeaving && !hs.hoverEntering);
    TEST_CHECK(hs.nextDeadline().has_value() && *hs.nextDeadline() == tLeave + std::chrono::milliseconds(380));
    TEST_CHECK(hs.poll(tLeave + std::chrono::milliseconds(379), false, 2u, L"Hover", false, false) ==
               TaskbarHoverAction::None);
    TEST_CHECK(hs.poll(tLeave + std::chrono::milliseconds(380), false, 2u, L"Hover", false, false) ==
               TaskbarHoverAction::Collapse);
    TEST_CHECK(!hs.hoverLeaving);

    // 3. Pointer re-entry before 380ms cancels collapse
    hs.onPointerLeave(true, L"Hover", false, false, tLeave);
    TEST_CHECK(hs.hoverLeaving);
    hs.onPointerEnter(false, true, L"Hover", tLeave + std::chrono::milliseconds(200));
    TEST_CHECK(!hs.hoverLeaving);
    TEST_CHECK(!hs.nextDeadline().has_value());
    TEST_CHECK(hs.poll(tLeave + std::chrono::milliseconds(500), false, 2u, L"Hover", false, false) ==
               TaskbarHoverAction::None);

    // 4. Click mode / pointer pressed / keyboard focus protection
    hs.reset();
    hs.onPointerEnter(true, false, L"Click", t0);
    TEST_CHECK(!hs.hoverEntering);
    hs.onPointerLeave(true, L"Click", false, false, t0);
    TEST_CHECK(!hs.hoverLeaving);
    hs.onPointerLeave(true, L"Hover", true, false, t0); // pointer pressed
    TEST_CHECK(!hs.hoverLeaving);
    hs.onPointerLeave(true, L"Hover", false, true, t0); // keyboard focused
    TEST_CHECK(!hs.hoverLeaving);

    // 5. Physical-pixel HRGN WindowRegionKey updates across 100% (96), 125% (120), 150% (144) DPI
    TaskbarProbe probe{};
    probe.taskbar = {0, 1032, 1920, 1080};
    probe.tray = RECT{1720, 1032, 1920, 1080};
    probe.appIcons = RECT{700, 1032, 1220, 1080};
    probe.centered = true;
    const auto dock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    const auto geom = computeTaskbarGeometry(dock, false, 340.0f);

    const WindowRegionKey key96Collapsed = buildTaskbarInputRegionKey(geom, 96u, false);
    const WindowRegionKey key120Collapsed = buildTaskbarInputRegionKey(geom, 120u, false);
    const WindowRegionKey key144Collapsed = buildTaskbarInputRegionKey(geom, 144u, false);
    TEST_CHECK(key96Collapsed.valid && !key96Collapsed.hasSecond);
    TEST_CHECK(key120Collapsed.valid && key120Collapsed != key96Collapsed);
    TEST_CHECK(key144Collapsed.valid && key144Collapsed != key120Collapsed);
    TEST_CHECK(key96Collapsed.b1 < key120Collapsed.b1 && key120Collapsed.b1 < key144Collapsed.b1);
    TEST_CHECK(key96Collapsed.r1 < key120Collapsed.r1 && key120Collapsed.r1 < key144Collapsed.r1);

    const WindowRegionKey key96Expanded = buildTaskbarInputRegionKey(geom, 96u, true);
    const WindowRegionKey key144Expanded = buildTaskbarInputRegionKey(geom, 144u, true);
    TEST_CHECK(key96Expanded.hasSecond && key144Expanded.hasSecond);
    TEST_CHECK(key144Expanded.r2 > key96Expanded.r2 && key144Expanded.b2 > key96Expanded.b2);
}

static void testVerticalSuppressionAutoHideAndStackedMonitors() {
    // 1. Vertical taskbar detection (1-arg and 2-arg) + defensive Hidden tier in computeDockPlacement.
    const RECT primaryMon{0, 0, 1920, 1080};
    const RECT leftTb{0, 0, 62, 1080};
    const RECT rightTb{1858, 0, 1920, 1080};
    const RECT bottomTb{0, 1032, 1920, 1080};
    TEST_CHECK(isVerticalTaskbar(leftTb));
    TEST_CHECK(isVerticalTaskbar(rightTb));
    TEST_CHECK(!isVerticalTaskbar(bottomTb));
    TEST_CHECK(isVerticalTaskbar(leftTb, primaryMon));
    TEST_CHECK(isVerticalTaskbar(rightTb, primaryMon));
    TEST_CHECK(!isVerticalTaskbar(bottomTb, primaryMon));

    TaskbarProbe verticalProbe{};
    verticalProbe.taskbar = leftTb;
    verticalProbe.centered = false;
    const DockPlacement verticalDock =
        computeDockPlacement(verticalProbe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    TEST_CHECK(verticalDock.spaceTier == TaskbarSpaceTier::Hidden);
    TEST_CHECK(verticalDock.availableWidthDp == 0.0);

    // 2. Auto-hide taskbar with maximized captioned window vs borderless fullscreen.
    TEST_CHECK(!fullscreenFrame(primaryMon, primaryMon, true));
    TEST_CHECK(fullscreenFrame(primaryMon, primaryMon, false));
    TEST_CHECK(!fullscreenFrame(RECT{0, 0, 1920, 1040}, primaryMon, false));

    // 3. Vertically stacked monitors: top [0, 0, 1920, 1080] and bottom [0, 1080, 1920, 2160].
    const RECT stacked[2] = {
        RECT{0, 0, 1920, 1080},
        RECT{0, 1080, 1920, 2160},
    };
    // Collapsed auto-hide strip at bottom of top monitor (2px inside top monitor).
    const RECT topCollapsed{0, 1078, 1920, 1080};
    TEST_CHECK(rectIntersectionArea(topCollapsed, stacked[0]) == 1920LL * 2LL);
    TEST_CHECK(rectIntersectionArea(topCollapsed, stacked[1]) == 0);
    TEST_CHECK(selectMonitorByIntersectionArea(topCollapsed, stacked, 2) == 0);

    // Collapsed auto-hide strip at top of bottom monitor (2px inside bottom monitor).
    const RECT bottomTopCollapsed{0, 1080, 1920, 1082};
    TEST_CHECK(selectMonitorByIntersectionArea(bottomTopCollapsed, stacked, 2) == 1);

    // Shared-edge straddling strip with larger area in bottom monitor (1px top, 3px bottom).
    const RECT straddleBottom{0, 1079, 1920, 1083};
    TEST_CHECK(selectMonitorByIntersectionArea(straddleBottom, stacked, 2) == 1);

    // Off-screen rect returns -1 so caller falls back to MonitorFromWindow.
    const RECT offscreen{5000, 5000, 5100, 5048};
    TEST_CHECK(selectMonitorByIntersectionArea(offscreen, stacked, 2) == -1);
}

static void testWidgetWorkAreaClampingAndFullscreenDecoupling() {
    // 1. Primary monitor work area [0, 0, 1920, 1040]
    const RECT primaryWork{0, 0, 1920, 1040};
    TEST_CHECK(!widget_grid::isOutsideWorkArea(RECT{24, 24, 224, 224}, primaryWork));
    TEST_CHECK(!widget_grid::isOutsideWorkArea(RECT{0, 0, 1920, 1040}, primaryWork));
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{1800, 24, 2000, 224}, primaryWork));  // right overflow
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{24, 900, 224, 1100}, primaryWork));   // bottom overflow
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{-10, 24, 190, 224}, primaryWork));    // left overflow
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{24, -10, 224, 190}, primaryWork));    // top overflow
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{2200, 100, 2400, 300}, primaryWork)); // unplugged right monitor

    // 2. Left secondary monitor with negative coordinates [-1920, 0, 0, 1040]
    const RECT leftWork{-1920, 0, 0, 1040};
    TEST_CHECK(!widget_grid::isOutsideWorkArea(RECT{-1800, 40, -1600, 240}, leftWork)); // valid negative position
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{-2000, 40, -1800, 240}, leftWork));  // off left edge
    TEST_CHECK(widget_grid::isOutsideWorkArea(RECT{-100, 40, 100, 240}, leftWork));     // straddling right edge

    // 3. Right secondary monitor [1920, 0, 3840, 1040] & empty work area guard
    const RECT rightWork{1920, 0, 3840, 1040};
    TEST_CHECK(!widget_grid::isOutsideWorkArea(RECT{2000, 40, 2200, 240}, rightWork));
    TEST_CHECK(!widget_grid::isOutsideWorkArea(RECT{100, 100, 300, 300}, RECT{0, 0, 0, 0}));

    // 4. Clamping off-screen widget via widget_grid::place brings it strictly inside work area
    const SIZE widgetSize{200, 200};
    const RECT clamped = widget_grid::place(primaryWork, POINT{2200, 100}, widgetSize, 1.0f, {}, false, false);
    TEST_CHECK(!widget_grid::isOutsideWorkArea(clamped, primaryWork));

    const RECT lockedClamped = widget_grid::place(primaryWork, POINT{2200, 100}, widgetSize, 1.0f, {}, false, true);
    TEST_CHECK(!widget_grid::isOutsideWorkArea(lockedClamped, primaryWork));

    // Preserving valid negative-coordinate widget on unaffected left monitor
    const RECT leftKept = widget_grid::place(leftWork, POINT{-1800, 40}, widgetSize, 1.0f, {}, false, true);
    TEST_CHECK(leftKept.left == -1800 && leftKept.top == 40);
    TEST_CHECK(!widget_grid::isOutsideWorkArea(leftKept, leftWork));

    // 5. Fullscreen detector & primaryFullscreenSuspended decoupling checks
    TEST_CHECK(fullscreen_detector::isExcludedFullscreenWindowClass(L"Shell_SecondaryTrayWnd"));
    TEST_CHECK(fullscreen_detector::boundsCoverMonitor({2, 2, 1918, 1078}, {0, 0, 1920, 1080}));
    TEST_CHECK(fullscreen_detector::isFullscreenNotificationState(
        fullscreen_detector::NotificationState::RunningD3DFullScreen));

    SurfaceVisibilityInputs visIn{};
    visIn.card = Card::music;
    visIn.cardId = L"music";
    visIn.hasMediaService = true;
    visIn.liveReady = true;
    visIn.liveHasTrack = true;
    visIn.playing = true;
    visIn.primaryFullscreenSuspended = true;
    const auto vis = evaluateSurfaceVisibility(visIn);
    TEST_CHECK(vis.paused);
    TEST_CHECK(vis.renderPaused);
    TEST_CHECK(!vis.secondarySuspended);
}

int main() {
    testIdleStateMachineAndFallback();
    testTaskbarFittsAndAvoidance();
    testSideDockLayoutAndLatin();
    testLoopCachesAndGates();
    testUnifiedIdleVisibilityAndNoticeOverride();
    testTaskbarHoverCollapseAndDpiRegion();
    testVerticalSuppressionAutoHideAndStackedMonitors();
    testWidgetWorkAreaClampingAndFullscreenDecoupling();
    testHandleLeakZeroRegression();
    std::puts("idle_and_taskbar_test: ALL PASS");
    return 0;
}
