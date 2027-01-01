#include "idle_fallback.h"
#include "fullscreen_guard.h"
#include "taskbar.h"
#include "sidedock.h"
#include "handles.h"
#include <dwmapi.h>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace island;

namespace {
int g_checks = 0;
int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] idle_and_taskbar_test.cpp:%d: %s\n", line, expr);
    }
}
} // namespace

// 始终生效的断言宏（Release /DNDEBUG 下同样执行，禁止使用会被预处理器移除的 assert）
#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)
#define CHECK_RET(expr) do { \
    const bool _ok = static_cast<bool>(expr); \
    checkImpl(_ok, #expr, __LINE__); \
    if (!_ok) return; \
} while (0)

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
    CHECK(d.phase == idle::Phase::Playing);
    CHECK(!d.stopMediaAnimation);
    CHECK(d.aiReady && d.batteryReady && d.systemReady);

    // 2. 暂停宽限（0..14.9s）：保留曲目但立即停止动画
    in.mediaPlaying = false;
    in.nowMs = 2000;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::PausedGrace);
    CHECK(d.stopMediaAnimation);

    in.nowMs = 16999;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::PausedGrace);

    // 3. 超过 15s 进入 Idle，优先命中优先级 1：AI 配额
    in.nowMs = 17000;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::Idle);
    CHECK(d.activeSource == idle::Source::AiQuota);
    CHECK(d.percent == 78);
    CHECK(!d.lowAlert);

    // 4. 悬停滚轮临时切换：AI -> 外设电量（最低电量 18% 优先 + 低电告警） -> 系统性能 -> 回到 AI
    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::WirelessBattery);
    CHECK(d.percent == 18);
    CHECK(d.lowAlert);
    CHECK(d.wheelOverridden);

    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::SystemMetrics);
    CHECK(d.percent == 22);

    engine.wheelStep(1);
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::AiQuota);
    CHECK(!d.wheelOverridden);

    // 5. AI 单次失败容错（failures == 1 < 2，仍沿用上次快照）
    in.aiConsecutiveFailures = 1;
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::AiQuota);

    // 6. AI 连续失败 >= 2，平滑降级至优先级 2：无线外设电量
    in.aiConsecutiveFailures = 2;
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::WirelessBattery);
    CHECK(d.percent == 18);

    // 7. 无线外设断开：2s 内保持宽限，满 2s 后降级至优先级 3：系统性能
    in.wirelessBatteries.clear();
    in.nowMs = 20000;
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::WirelessBattery);
    in.nowMs = 21999;
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::WirelessBattery);
    in.nowMs = 22000;
    d = engine.evaluate(cfg, in);
    CHECK(d.activeSource == idle::Source::SystemMetrics);

    // 8. 切歌离场防抖（1800ms）：先恢复播放，再突然丢失会话
    in.hasMediaSession = true;
    in.mediaPlaying = true;
    in.nowMs = 23000;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::Playing);

    in.hasMediaSession = false;
    in.mediaPlaying = false;
    in.nowMs = 23500;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::Debounce);
    in.nowMs = 25299;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::Debounce);
    in.nowMs = 25300;
    d = engine.evaluate(cfg, in);
    CHECK(d.phase == idle::Phase::Idle);
}

static void testTaskbarFittsAndAvoidance() {
    // 1. 三级空间分级
    CHECK(classifyTaskbarSpace(300.0) == TaskbarSpaceTier::Full);
    CHECK(classifyTaskbarSpace(260.0) == TaskbarSpaceTier::Full);
    CHECK(classifyTaskbarSpace(259.0) == TaskbarSpaceTier::Compact);
    CHECK(classifyTaskbarSpace(150.0) == TaskbarSpaceTier::Compact);
    CHECK(classifyTaskbarSpace(149.0) == TaskbarSpaceTier::Hidden);

    // 2. 底部任务栏 0px 费茨定律热区 + 自动避让应用图标区
    TaskbarProbe probe{};
    probe.taskbar = {0, 1032, 1920, 1080}; // 48px 高
    probe.tray = RECT{1720, 1032, 1920, 1080};
    probe.appIcons = RECT{700, 1032, 1220, 1080};
    probe.centered = true;

    auto dock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    CHECK(dock.spaceTier == TaskbarSpaceTier::Full);
    auto geom = computeTaskbarGeometry(dock, false, 340.0f);
    CHECK(geom.showControls);
    // 视觉胶囊居中留白，但命中盒下沿必须严格贴齐画布底边（即屏幕底边 0px）
    CHECK(geom.capsule.top + geom.capsule.height < taskbarCanvasHeight);
    CHECK(std::abs((geom.capsuleHit.top + geom.capsuleHit.height) - taskbarCanvasHeight) < 0.01f);
    CHECK(geom.capsuleHit.contains(geom.capsule.left + 10.f, taskbarCanvasHeight - 0.5f));

    // 3. 顶部任务栏 0px 贴边热区
    auto topGeom = computeTaskbarGeometry(dock, true, 340.0f);
    CHECK(topGeom.capsuleHit.top == 0.f);
    CHECK(topGeom.capsuleHit.contains(topGeom.capsule.left + 10.f, 0.5f));

    // 4. 空间紧张（200dp）折叠控制按钮
    probe.appIcons = RECT{220, 1032, 1540, 1080};
    auto compactDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    CHECK(compactDock.spaceTier == TaskbarSpaceTier::Compact);
    auto compactGeom = computeTaskbarGeometry(compactDock, false, 340.0f);
    CHECK(!compactGeom.showControls);

    // 5. 空间不足（<150dp）自动暂隐，关闭自动避让则回退 Full
    probe.appIcons = RECT{120, 1032, 1620, 1080};
    auto hiddenDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    CHECK(hiddenDock.spaceTier == TaskbarSpaceTier::Hidden);
    auto manualDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, false);
    CHECK(manualDock.spaceTier == TaskbarSpaceTier::Full);

    // 6. Win11 小任务栏（32dp）适配
    probe.taskbar = {0, 1048, 1920, 1080};
    probe.appIcons = RECT{700, 1048, 1220, 1080};
    auto smallDock = computeDockPlacement(probe, L"Auto", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    CHECK(std::abs(smallDock.taskbarHeightDp - 32.0) < 0.1);
    auto smallGeom = computeTaskbarGeometry(smallDock, false, 340.0f);
    CHECK(smallGeom.capsule.height <= 30.f);

    // 7. 缺陷 #10：Full 档位但可用空间在 [260, 340) 之间时，胶囊宽度必须按 effectiveCapsuleWidthDp 收窄，禁止溢出遮挡应用图标
    probe.taskbar = {0, 1032, 1920, 1080};
    probe.tray = RECT{1720, 1032, 1920, 1080};
    probe.appIcons = RECT{290, 1032, 1500, 1080}; // 左侧可用空间约 290dp，属于 Full 档但 < 340dp
    auto constrainedFullDock = computeDockPlacement(probe, L"Left", 0.0, taskbarCanvasWidth, 340.0, 404.0, 1.0, true);
    CHECK(constrainedFullDock.spaceTier == TaskbarSpaceTier::Full);
    CHECK(constrainedFullDock.effectiveCapsuleWidthDp > 0.0);
    CHECK(constrainedFullDock.effectiveCapsuleWidthDp < 340.0);
    auto constrainedFullGeom = computeTaskbarGeometry(constrainedFullDock, false, 340.0f);
    CHECK(constrainedFullGeom.showControls);
    CHECK(constrainedFullGeom.capsule.width <= static_cast<float>(constrainedFullDock.effectiveCapsuleWidthDp) + 0.5f);
    CHECK(constrainedFullGeom.capsule.width < 340.0f);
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
    CHECK_RET(hwnd != nullptr);

    auto base = captureResourceSnapshot();
    WindowRegionKey cache{};
    for (int i = 0; i < 300; ++i) {
        UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        CHECK(static_cast<bool>(ev));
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
        CHECK(applyWindowRegion(hwnd, key, cache));
        // 重复相同键应直接命中脏标记去重
        CHECK(applyWindowRegion(hwnd, key, cache));
    }
    auto after = captureResourceSnapshot();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    long diffKernel = static_cast<long>(after.kernelHandles) - static_cast<long>(base.kernelHandles);
    long diffGdi = static_cast<long>(after.gdiObjects) - static_cast<long>(base.gdiObjects);
    long diffUser = static_cast<long>(after.userObjects) - static_cast<long>(base.userObjects);
    std::printf("[HandleStress] kernel=%+ld gdi=%+ld user=%+ld\n", diffKernel, diffGdi, diffUser);
    CHECK(diffKernel <= 2);
    CHECK(diffGdi <= 2);
    CHECK(diffUser <= 2);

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
        CHECK(rgn);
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
    CHECK(std::abs(dk2) <= 2);
    CHECK(dg2 == 0);
    CHECK(du2 == 0);
}

static void testSideDockLayoutAndLatin() {
    // 1. 纯英文 / 中英混排判定
    CHECK(!sidedock::isLatinDominant(L"晚风经过海岸"));
    CHECK(!sidedock::isLatinDominant(L"夜の向こう 2026"));
    CHECK(sidedock::isLatinDominant(L"Never Gonna Give You Up"));
    CHECK(sidedock::isLatinDominant(L"Hello World 123"));

    // 2. 上半屏贴左：36dp 严格宽度 + 10dp 呼吸缝 + 向下展开
    RECT work{0, 0, 1920, 1032};
    auto topLeft = sidedock::computePlacement(work, false, 0.15, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.0);
    CHECK(topLeft.capsule.width == 36.f);
    CHECK(topLeft.capsule.left == 0.f);
    CHECK(topLeft.card.left == 10.f);
    CHECK(!topLeft.stackUp);

    // 3. 下半屏贴右：自动向上堆叠，窗口底边严禁越过 work.bottom（任务栏上沿）
    auto botRight = sidedock::computePlacement(work, true, 0.95, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.0);
    CHECK(botRight.capsule.width == 36.f);
    CHECK(botRight.capsule.left + botRight.capsule.width == sidedock::kCanvasWidth);
    CHECK(botRight.card.left + botRight.card.width == sidedock::kCanvasWidth - 10.f);
    CHECK(botRight.stackUp);
    CHECK(botRight.winY + botRight.winH <= work.bottom);
}

static void testFullscreenGuardStateMachine() {
    using namespace island::fullscreen;

    constexpr MonitorId mon1 = 0x1001;
    constexpr MonitorId mon2 = 0x2002;
    constexpr Rect bounds1{0, 0, 1920, 1080};
    constexpr Rect bounds2{1920, 0, 3840, 1080};
    constexpr Rect windowed1{200, 120, 1480, 840};
    constexpr Rect windowed2{2100, 120, 3300, 840};

    // 0a. coversMonitor 容差与无效矩形边界校验
    CHECK(coversMonitor(bounds1, bounds1, 2));
    CHECK(coversMonitor(bounds1, bounds1, 0));
    CHECK(coversMonitor({2, 2, 1918, 1078}, bounds1, 2));
    CHECK(!coversMonitor({2, 2, 1918, 1078}, bounds1, 1));
    CHECK(!coversMonitor({3, 0, 1920, 1080}, bounds1, 2));
    CHECK(!coversMonitor({0, 3, 1920, 1080}, bounds1, 2));
    CHECK(!coversMonitor({0, 0, 1917, 1080}, bounds1, 2));
    CHECK(!coversMonitor({0, 0, 1920, 1077}, bounds1, 2));
    CHECK(coversMonitor(bounds1, bounds1, -5));
    CHECK(!coversMonitor({1, 0, 1920, 1080}, bounds1, -5));
    CHECK(!coversMonitor({0, 0, 0, 1080}, bounds1, 2));
    CHECK(!coversMonitor({1920, 0, 0, 1080}, bounds1, 2));
    CHECK(!coversMonitor(bounds1, {0, 0, 1920, 0}, 2));
    CHECK(!coversMonitor(bounds1, {1920, 1080, 0, 0}, 2));

    // 0b. 窗口身份分类器校验：普通 UWP CoreWindow（如系统设置）归 NormalApp，仅确切 Shell 宿主归 SystemTransient
    CHECK(classifyWindowRoleByIdentity(L"Windows.UI.Core.CoreWindow", L"SystemSettings.exe", false, false) == WindowRole::NormalApp);
    CHECK(classifyWindowRoleByIdentity(L"Windows.UI.Core.CoreWindow", L"Video.UI.exe", false, false) == WindowRole::NormalApp);
    CHECK(classifyWindowRoleByIdentity(L"ApplicationFrameWindow", L"ApplicationFrameHost.exe", false, false) == WindowRole::NormalApp);
    CHECK(classifyWindowRoleByIdentity(L"CabinetWClass", L"explorer.exe", false, false) == WindowRole::NormalApp);
    CHECK(classifyWindowRoleByIdentity(L"Windows.UI.Core.CoreWindow", L"StartMenuExperienceHost.exe", false, false) == WindowRole::SystemTransient);
    CHECK(classifyWindowRoleByIdentity(L"Windows.UI.Core.CoreWindow", L"ShellExperienceHost.exe", false, false) == WindowRole::SystemTransient);
    CHECK(classifyWindowRoleByIdentity(L"Windows.UI.Core.CoreWindow", L"SearchHost.exe", false, false) == WindowRole::SystemTransient);
    CHECK(classifyWindowRoleByIdentity(L"Shell_TrayWnd", L"explorer.exe", false, false) == WindowRole::SystemTransient);
    CHECK(classifyWindowRoleByIdentity(L"Progman", L"explorer.exe", false, false) == WindowRole::DesktopShell);
    CHECK(classifyWindowRoleByIdentity(L"Chrome_WidgetWin_1", L"LyricIsland.Center.exe", false, false) == WindowRole::ControlCenter);
    CHECK(classifyWindowRoleByIdentity(L"AnyClass", L"LyricIsland.exe", true, false) == WindowRole::DotIsleSelf);

    auto makeWin = [](WindowHandle h, MonitorId m, Rect b, WindowRole role = WindowRole::NormalApp,
                      bool exists = true, bool visible = true, bool minimized = false,
                      bool captionedMax = false, bool cloaked = false,
                      std::uint32_t pid = 1000, std::uint64_t createTime = 900001) {
        WindowSnapshot s{};
        s.handle = h;
        s.monitor = m;
        s.processId = pid;
        s.processCreateTime = createTime;
        s.bounds = b;
        s.role = role;
        s.exists = exists;
        s.visible = visible;
        s.minimized = minimized;
        s.cloaked = cloaked;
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
        CHECK(!r.active && !r.fullscreenDetected && r.triggerWindow == 0 && r.reason == TransitionReason::Inactive);
    }

    // 1b. DWM cloaked 全屏窗口（另一虚拟桌面或挂起 UWP）不可触发免打扰
    in.foreground = makeWin(0xA1, mon1, bounds1, WindowRole::NormalApp, true, true, false, false, true);
    auto cloakInit = guard.evaluate(in);
    CHECK(!cloakInit.active && !cloakInit.fullscreenDetected && cloakInit.triggerWindow == 0 && cloakInit.reason == TransitionReason::Inactive);

    // 2. 前台全屏窗口触发免打扰并记忆句柄、显示器与进程身份
    const auto game1 = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, false, false, false, 4100, 111111);
    in.foreground = game1;
    in.remembered = {};
    auto r = guard.evaluate(in);
    CHECK(r.active && r.fullscreenDetected && r.triggerWindow == 0x101 && r.triggerMonitor == mon1);
    CHECK(r.reason == TransitionReason::EnteredFromForeground);
    CHECK(guard.triggerProcessId() == 4100 && guard.triggerProcessCreateTime() == 111111);

    // 3. 同一全屏窗口保持前台 -> 维持免打扰
    in.remembered = game1;
    r = guard.evaluate(in);
    CHECK(r.active && r.fullscreenDetected && r.triggerWindow == 0x101 && r.reason == TransitionReason::HeldSameTarget);

    // 4. 焦点短暂切至 DotIsle 小岛 / 控制中心 / 系统托盘弹窗 / 临时空前台，记忆窗口仍全屏 -> 维持免打扰不抖动
    in.remembered = game1;
    for (auto role : {WindowRole::DotIsleSelf, WindowRole::ControlCenter, WindowRole::SystemTransient}) {
        in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, role);
        r = guard.evaluate(in);
        CHECK(r.active && r.fullscreenDetected && r.triggerWindow == 0x101 && r.reason == TransitionReason::HeldTransientFocus);
    }
    in.foreground = {};
    r = guard.evaluate(in);
    CHECK(r.active && r.fullscreenDetected && r.triggerWindow == 0x101 && r.reason == TransitionReason::HeldTransientFocus);

    // 4b. 记忆窗口被 DWM cloak（如切至其他虚拟桌面）-> 立即退出免打扰并清空记忆
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, false, false, true, 4100, 111111);
    r = guard.evaluate(in);
    CHECK(!r.active && !r.fullscreenDetected && r.triggerWindow == 0 && !guard.active());
    CHECK(r.reason == TransitionReason::ExitedTargetInvalid);

    // 5. 记忆窗口被最小化 -> 立即退出免打扰并清空记忆
    in.foreground = game1;
    in.remembered = {};
    CHECK(guard.evaluate(in).active);
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, true, false, false, 4100, 111111);
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && !guard.active() && r.reason == TransitionReason::ExitedTargetInvalid);

    // 6. 记忆窗口被隐藏 / 销毁 -> 立即退出免打扰
    in.foreground = game1;
    in.remembered = {};
    CHECK(guard.evaluate(in).active);
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::SystemTransient);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, false, false, false, false, 4100, 111111);
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetInvalid);

    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    in.foreground = {};
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, false, false, false, false, false, 4100, 111111);
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetInvalid);

    // 6b. 防 HWND 复用：句柄值相同但 PID 或进程创建时间变化 -> 立即判定目标失效并退出
    in.foreground = game1;
    in.remembered = {};
    CHECK(guard.evaluate(in).active);
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, false, false, false, 9999, 111111);
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetInvalid);

    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, false, false, false, 4100, 222222);
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetInvalid);

    // 7. 记忆窗口退出全屏尺寸或退化为带标题栏最大化窗口 -> 立即退出免打扰
    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    in.foreground = makeWin(0x101, mon1, windowed1, WindowRole::NormalApp, true, true, false, false, false, 4100, 111111);
    in.remembered = in.foreground;
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetNotFullscreen);

    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    in.foreground = makeWin(0x101, mon1, bounds1, WindowRole::NormalApp, true, true, false, true, false, 4100, 111111);
    in.remembered = in.foreground;
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetNotFullscreen);

    // 8. 同显示器切换到常规非全屏窗口或普通 UWP CoreWindow（如 SystemSettings）-> 正确退出免打扰
    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    const WindowRole uwpSettingsRole = classifyWindowRoleByIdentity(
        L"Windows.UI.Core.CoreWindow", L"SystemSettings.exe", false, false);
    in.foreground = makeWin(0x301, mon1, windowed1, uwpSettingsRole, true, true, false, false, false, 5200, 333333);
    in.remembered = game1;
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedReplacedByNormalWindow);

    // 9. 同显示器切换到另一全屏窗口（含全屏 UWP CoreWindow）-> 平滑更新记忆句柄
    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    const WindowRole uwpPlayerRole = classifyWindowRoleByIdentity(
        L"Windows.UI.Core.CoreWindow", L"Video.UI.exe", false, false);
    const auto game2 = makeWin(0x102, mon1, bounds1, uwpPlayerRole, true, true, false, false, false, 5300, 444444);
    in.foreground = game2;
    in.remembered = game1;
    r = guard.evaluate(in);
    CHECK(r.active && r.fullscreenDetected && r.triggerWindow == 0x102 && r.triggerMonitor == mon1);
    CHECK(r.reason == TransitionReason::SwitchedFullscreenTarget);

    // 10. 多显示器场景：
    // 10a. 本显示器（mon1）全屏，前台焦点切到副屏（mon2）普通窗口 -> 本屏继续维持免打扰
    in.foreground = makeWin(0x401, mon2, windowed2, WindowRole::NormalApp, true, true, false, false, false, 6100, 555555);
    in.remembered = game2;
    r = guard.evaluate(in);
    CHECK(r.active && r.fullscreenDetected && r.triggerWindow == 0x102 && r.reason == TransitionReason::HeldOtherMonitorFocus);

    // 10b. 记忆窗口移至副屏（mon2） -> 本屏退出免打扰
    in.remembered = makeWin(0x102, mon2, bounds2, WindowRole::NormalApp, true, true, false, false, false, 5300, 444444);
    r = guard.evaluate(in);
    CHECK(!r.active && r.triggerWindow == 0 && r.reason == TransitionReason::ExitedTargetNotFullscreen);

    // 10c. 副屏（mon2）全屏不会误隐藏主屏（mon1）小岛
    in.islandMonitor = mon1;
    in.islandMonitorBounds = bounds1;
    in.foreground = makeWin(0x501, mon2, bounds2, WindowRole::NormalApp, true, true, false, false, false, 6200, 666666);
    in.remembered = {};
    r = guard.evaluate(in);
    CHECK(!r.active && !r.fullscreenDetected && r.triggerWindow == 0 && r.reason == TransitionReason::Inactive);

    // 11. 配置关闭全屏免打扰 -> 立即清理记忆状态且 active=false，但 fullscreenDetected 仍真实反映前台全屏状态；重新开启后不复活过期句柄
    in.foreground = game1;
    CHECK(guard.evaluate(in).active);
    in.enabled = false;
    r = guard.evaluate(in);
    CHECK(!r.active && r.fullscreenDetected && r.triggerWindow == 0 && !guard.active());
    CHECK(r.reason == TransitionReason::DisabledByConfig);

    in.foreground = makeWin(0x301, mon1, windowed1, WindowRole::NormalApp);
    r = guard.evaluate(in);
    CHECK(!r.active && !r.fullscreenDetected && r.triggerWindow == 0 && r.reason == TransitionReason::DisabledByConfig);

    in.enabled = true;
    in.foreground = makeWin(0x201, mon1, {700, 0, 1220, 80}, WindowRole::DotIsleSelf);
    in.remembered = game1;
    r = guard.evaluate(in);
    CHECK(!r.active && !r.fullscreenDetected && r.triggerWindow == 0 && r.reason == TransitionReason::Inactive);
}

static void testFullscreenSuppressionDecouplingAndOptOutGating() {
    using namespace island::fullscreen;

    const Rect monBounds{0, 0, 1920, 1080};
    const MonitorId mon1 = 101;
    WindowSnapshot fullscreenApp{};
    fullscreenApp.handle = 0x501;
    fullscreenApp.monitor = mon1;
    fullscreenApp.processId = 5001;
    fullscreenApp.processCreateTime = 100001;
    fullscreenApp.exists = true;
    fullscreenApp.visible = true;
    fullscreenApp.bounds = monBounds;
    fullscreenApp.role = WindowRole::NormalApp;

    WindowSnapshot normalApp{};
    normalApp.handle = 0x502;
    normalApp.monitor = mon1;
    normalApp.processId = 5002;
    normalApp.processCreateTime = 100002;
    normalApp.exists = true;
    normalApp.visible = true;
    normalApp.bounds = {120, 120, 1200, 800};
    normalApp.role = WindowRole::NormalApp;

    // 1. Opt-out（HideIslandWhenFullscreen=false）：前景为全屏应用时，fullscreenDetected=true 但 suppressedByFullscreen=false
    //    告警通知、OSD、Quick Open、实时更新均不得被裸全屏检测误拦截。
    FullscreenGuard guard;
    EvaluationInput evalIn{};
    evalIn.enabled = false; // HideIslandWhenFullscreen = false
    evalIn.islandMonitor = mon1;
    evalIn.islandMonitorBounds = monBounds;
    evalIn.foreground = fullscreenApp;

    auto optOutRes = guard.evaluate(evalIn);
    CHECK(optOutRes.fullscreenDetected);
    CHECK(!optOutRes.active);
    CHECK(optOutRes.reason == TransitionReason::DisabledByConfig);

    bool userMasterEnabled = true;
    RuntimeGateInput gate{};
    gate.enabled = userMasterEnabled;
    gate.suppressedByFullscreen = optOutRes.active;
    gate.osdEnabled = true;
    gate.pauseNotifications = false;

    CHECK(allowAlerts(gate));
    CHECK(allowOsd(gate));
    CHECK(allowQuickOpen(gate));
    CHECK(allowLiveUpdates(gate));

    // 2. 开启全屏免打扰（HideIslandWhenFullscreen=true）：suppressedByFullscreen=true 与用户主开关 enabled 解耦
    evalIn.enabled = true;
    auto activeRes = guard.evaluate(evalIn);
    CHECK(activeRes.fullscreenDetected);
    CHECK(activeRes.active);
    CHECK(userMasterEnabled); // 全屏抑制不得改写用户主开关 enabled

    gate.enabled = userMasterEnabled;
    gate.suppressedByFullscreen = activeRes.active;
    CHECK(!allowAlerts(gate));
    CHECK(!allowOsd(gate));
    CHECK(!allowQuickOpen(gate));
    CHECK(!allowLiveUpdates(gate));

    // 3. 退出全屏后恢复：suppressedByFullscreen=false，用户主开关仍保持 true，四类门控全部恢复放行
    evalIn.foreground = normalApp;
    evalIn.remembered = fullscreenApp;
    auto exitRes = guard.evaluate(evalIn);
    CHECK(!exitRes.active);
    CHECK(userMasterEnabled);

    gate.suppressedByFullscreen = exitRes.active;
    CHECK(allowAlerts(gate));
    CHECK(allowOsd(gate));
    CHECK(allowQuickOpen(gate));
    CHECK(allowLiveUpdates(gate));

    // 4. 负向边界校验：主开关关闭、锁屏、手动隐藏、暂停通知、关闭 OSD 各自按语义精确拦截
    RuntimeGateInput disabledGate = gate;
    disabledGate.enabled = false;
    CHECK(!allowAlerts(disabledGate));
    CHECK(!allowOsd(disabledGate));

    RuntimeGateInput lockedGate = gate;
    lockedGate.sessionLocked = true;
    CHECK(!allowAlerts(lockedGate));
    CHECK(!allowOsd(lockedGate));
    CHECK(!allowQuickOpen(lockedGate));
    CHECK(!allowLiveUpdates(lockedGate));

    RuntimeGateInput manualGate = gate;
    manualGate.manualHidden = true;
    CHECK(!allowAlerts(manualGate));
    CHECK(!allowOsd(manualGate));
    CHECK(!allowQuickOpen(manualGate));
    CHECK(!allowLiveUpdates(manualGate));

    RuntimeGateInput pausedNotifGate = gate;
    pausedNotifGate.pauseNotifications = true;
    CHECK(!allowAlerts(pausedNotifGate));
    CHECK(allowOsd(pausedNotifGate));
    CHECK(allowQuickOpen(pausedNotifGate));

    RuntimeGateInput osdOffGate = gate;
    osdOffGate.osdEnabled = false;
    CHECK(allowAlerts(osdOffGate));
    CHECK(!allowOsd(osdOffGate));
    CHECK(allowQuickOpen(osdOffGate));
}

static void testFullscreenWin32SnapshotAndGuard() {
    HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    CHECK_RET(primary != nullptr && GetMonitorInfoW(primary, &mi));
    const fullscreen::MonitorId monId = static_cast<fullscreen::MonitorId>(reinterpret_cast<std::uintptr_t>(primary));
    const fullscreen::Rect monBounds{mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};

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
        mi.rcMonitor.left,
        mi.rcMonitor.top,
        mi.rcMonitor.right - mi.rcMonitor.left,
        mi.rcMonitor.bottom - mi.rcMonitor.top,
        nullptr, nullptr, wc.hInstance, nullptr);
    CHECK_RET(hwnd != nullptr);

    auto snap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    CHECK(snap.exists);
    CHECK(snap.visible);
    CHECK(!snap.minimized);
    CHECK(!snap.cloaked);
    CHECK(snap.processId == static_cast<std::uint32_t>(GetCurrentProcessId()));
    CHECK(snap.processCreateTime != 0);
    CHECK(snap.role == fullscreen::WindowRole::DotIsleSelf);
    CHECK(snap.bounds.valid());

    // 真实 Win32 DWM cloak 测试：被 DWM cloak 的全屏窗口不可触发也不可维持免打扰
    BOOL cloak = TRUE;
    HRESULT cloakHr = DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    CHECK(SUCCEEDED(cloakHr));
    auto cloakedSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    CHECK(cloakedSnap.exists && cloakedSnap.visible && cloakedSnap.cloaked);

    // 模拟外部应用角色验证状态机对真实 cloaked 快照的拦截（不触发 + 不维持）
    auto externalVisible = snap;
    externalVisible.role = fullscreen::WindowRole::NormalApp;
    auto externalCloaked = cloakedSnap;
    externalCloaked.role = fullscreen::WindowRole::NormalApp;
    CHECK(fullscreen::isEligibleFullscreenWindow(externalVisible, monId, monBounds));
    CHECK(!fullscreen::isEligibleFullscreenWindow(externalCloaked, monId, monBounds));

    fullscreen::FullscreenGuard cloakGuard;
    fullscreen::EvaluationInput cloakIn{};
    cloakIn.enabled = true;
    cloakIn.islandMonitor = monId;
    cloakIn.islandMonitorBounds = monBounds;
    cloakIn.foreground = externalCloaked;
    CHECK(!cloakGuard.evaluate(cloakIn).active);

    cloakIn.foreground = externalVisible;
    CHECK(cloakGuard.evaluate(cloakIn).active);
    cloakIn.foreground = snap; // DotIsleSelf 短暂抢焦
    cloakIn.remembered = externalCloaked;
    auto cloakHold = cloakGuard.evaluate(cloakIn);
    CHECK(!cloakHold.active && cloakHold.triggerWindow == 0);
    CHECK(cloakHold.reason == fullscreen::TransitionReason::ExitedTargetInvalid);

    cloak = FALSE;
    CHECK(SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak))));
    auto uncloakedSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    CHECK(!uncloakedSnap.cloaked);

    ShowWindow(hwnd, SW_MINIMIZE);
    auto minSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    CHECK(minSnap.exists && minSnap.minimized);

    ShowWindow(hwnd, SW_HIDE);
    auto hiddenSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    CHECK(hiddenSnap.exists && !hiddenSnap.visible);

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    auto destroyedSnap = collectFullscreenWindowSnapshot(hwnd, nullptr);
    CHECK(!destroyedSnap.exists);

    fullscreen::FullscreenGuard guard;
    auto disabledRes = evaluateFullscreenOnMonitor(primary, nullptr, false, guard);
    CHECK(!disabledRes.active && disabledRes.triggerWindow == 0);
    CHECK(disabledRes.reason == fullscreen::TransitionReason::DisabledByConfig);
}

int main() {
    testIdleStateMachineAndFallback();
    testTaskbarFittsAndAvoidance();
    testSideDockLayoutAndLatin();
    testFullscreenGuardStateMachine();
    testFullscreenSuppressionDecouplingAndOptOutGating();
    testFullscreenWin32SnapshotAndGuard();
    testHandleLeakZeroRegression();
    if (g_failures > 0) {
        std::fprintf(stderr, "idle_and_taskbar_test: FAILED (%d/%d checks failed)\n", g_failures, g_checks);
        return 1;
    }
    std::printf("idle_and_taskbar_test: ALL PASS (%d checks)\n", g_checks);
    return 0;
}
