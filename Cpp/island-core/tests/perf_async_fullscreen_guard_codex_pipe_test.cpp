#include "codex_pipe_state_machine.h"
#include "multi_monitor_fullscreen_cache.h"
#include "pipe_security_core.h"
#ifdef _WIN32
#include "pipe_security_win32.h"
#include <bcrypt.h>
#else
#include <cerrno>
#include <sys/random.h>
#endif

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

using namespace island::fullscreen;
using namespace island::codex_pipe;

constexpr MonitorId kMon1 = 0x10001;
constexpr MonitorId kMon2 = 0x20002;
constexpr MonitorId kMon3 = 0x30003;

constexpr Rect kMon1Rect{0, 0, 1920, 1080};
constexpr Rect kMon2Rect{1920, 0, 4480, 1440};
constexpr Rect kMon3Rect{-1920, 0, 0, 1080};

WindowSnapshot makeNormalWindow(
    WindowHandle handle,
    MonitorId monitor,
    Rect bounds,
    std::uint32_t pid = 4000,
    std::uint64_t createTime = 123456789ULL) {
    WindowSnapshot s{};
    s.handle = handle;
    s.monitor = monitor;
    s.processId = pid;
    s.processCreateTime = createTime;
    s.exists = true;
    s.visible = true;
    s.minimized = false;
    s.cloaked = false;
    s.captionedMaximized = false;
    s.bounds = bounds;
    s.role = WindowRole::NormalApp;
    return s;
}

void testPerMonitorIndependentFullscreenAndCrossMonitorFocus() {
    MultiMonitorFullscreenCache cache;
    CHECK(cache.isDirty());
    CHECK(cache.monitorCount() == 0);
    CHECK(cache.generation() == 0);
    cache.clear();
    CHECK(!cache.isDirty());
    cache.invalidateTopology();
    CHECK(cache.isDirty());

    const std::vector<MonitorDescriptor> monitors = {
        {kMon1, L"DISPLAY-1", kMon1Rect},
        {kMon2, L"DISPLAY-2", kMon2Rect},
    };

    // 1. 副屏进入全屏视频窗口，主屏无全屏
    const auto mon2FsWin = makeNormalWindow(0x2001, kMon2, kMon2Rect, 5001, 100001);
    int snapshotCalls = 0;
    cache.refresh(monitors, mon2FsWin, true, [&](WindowHandle) {
        ++snapshotCalls;
        return WindowSnapshot{};
    });
    CHECK(!cache.isDirty());
    CHECK(snapshotCalls == 0); // 首次进入无需回查历史记忆窗口
    CHECK(cache.monitorCount() == 2);
    CHECK(cache.generation() == 1);
    CHECK(cache.activeMonitorId() == kMon2);
    CHECK(cache.activeDisplayKey() == L"DISPLAY-2");

    const auto st1 = cache.queryByMonitor(kMon1);
    const auto st2 = cache.queryByMonitor(kMon2);
    CHECK(st1.valid && !st1.fullscreen && st1.triggerWindow == 0);
    CHECK(st2.valid && st2.fullscreen && st2.triggerWindow == 0x2001);
    CHECK(st2.reason == TransitionReason::EnteredFromForeground);
    CHECK(cache.firstActiveTriggerWindow(0) == 0x2001);
    CHECK(cache.firstActiveTriggerWindow(0x2001) == 0);

    // 2. 焦点切回主屏普通非全屏应用，副屏通过单窗口记忆快照维持全屏（HeldOtherMonitorFocus，零 EnumWindows）
    cache.markDirty();
    CHECK(cache.isDirty());
    const auto mon1Normal = makeNormalWindow(0x1001, kMon1, {100, 100, 1000, 700}, 4001, 200001);
    WindowHandle queriedHandle = 0;
    cache.refresh(monitors, mon1Normal, true, [&](WindowHandle h) {
        ++snapshotCalls;
        queriedHandle = h;
        cache.markDirty(); // An event during refresh must not be overwritten.
        return h == 0x2001 ? mon2FsWin : WindowSnapshot{};
    });
    CHECK(snapshotCalls == 1);
    CHECK(queriedHandle == 0x2001);
    CHECK(cache.isDirty());
    CHECK(cache.activeDisplayKey() == L"DISPLAY-1");
    CHECK(!cache.isFullscreen(kMon1));
    CHECK(cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::HeldOtherMonitorFocus);
    CHECK(cache.firstActiveTriggerWindow(mon1Normal.handle) == 0x2001);

    // 3. 焦点短暂切至系统临时浮层 / 控制中心（复用 classifyWindowRoleByIdentity）
    WindowSnapshot transientFg = makeNormalWindow(0x9001, kMon2, {2000, 1300, 2400, 1440}, 900, 1);
    transientFg.role = classifyWindowRoleByIdentity(L"Shell_TrayWnd", L"explorer.exe", false, false);
    CHECK(transientFg.role == WindowRole::SystemTransient);
    cache.refresh(monitors, transientFg, true, [&](WindowHandle h) {
        return h == 0x2001 ? mon2FsWin : WindowSnapshot{};
    });
    CHECK(cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::HeldTransientFocus);
    CHECK(!cache.isDirty());

    // 4. 副屏被常规非全屏前台窗口替代 -> 立即退出全屏并清空记忆
    const auto mon2Normal = makeNormalWindow(0x2002, kMon2, {2000, 100, 3200, 900}, 5002, 100002);
    cache.refresh(monitors, mon2Normal, true, [&](WindowHandle h) {
        return h == 0x2001 ? mon2FsWin : WindowSnapshot{};
    });
    CHECK(!cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::ExitedReplacedByNormalWindow);
    CHECK(cache.queryByMonitor(kMon2).triggerWindow == 0);
    CHECK(cache.firstActiveTriggerWindow() == 0);
}

void testHotplugUnplugAndInvalidMonitorHandles() {
    MultiMonitorFullscreenCache cache;
    const std::vector<MonitorDescriptor> twoMonitors = {
        {kMon1, L"DISPLAY-1", kMon1Rect},
        {kMon2, L"DISPLAY-2", kMon2Rect},
        // 含非法句柄与无效矩形的噪声条目必须被忽略
        {0, L"INVALID-HANDLE", kMon3Rect},
        {0x9999, L"INVALID-RECT", {100, 100, 100, 50}},
    };

    const auto mon2Fs = makeNormalWindow(0x2001, kMon2, kMon2Rect, 5001, 100001);
    cache.refresh(twoMonitors, mon2Fs, true, [](WindowHandle) { return WindowSnapshot{}; });
    CHECK(cache.monitorCount() == 2);
    CHECK(cache.isFullscreen(kMon2));
    CHECK(!cache.queryByMonitor(0).valid);
    CHECK(!cache.queryByMonitor(0x9999).valid);

    // 拔出副屏 kMon2（拓扑热拔插）
    cache.invalidateTopology();
    CHECK(cache.isDirty());
    const std::vector<MonitorDescriptor> oneMonitor = {
        {kMon1, L"DISPLAY-1", kMon1Rect},
    };
    const auto mon1Normal = makeNormalWindow(0x1001, kMon1, {100, 100, 900, 600}, 4001, 200001);
    cache.refresh(oneMonitor, mon1Normal, true, [](WindowHandle) { return WindowSnapshot{}; });
    CHECK(cache.monitorCount() == 1);
    const auto unplugged = cache.queryByMonitor(kMon2);
    CHECK(!unplugged.valid);
    CHECK(!unplugged.fullscreen);
    CHECK(unplugged.triggerWindow == 0);
    CHECK(!cache.isFullscreen(kMon2));

    const auto byKey = cache.snapshotByDisplayKey();
    CHECK(byKey.size() == 1);
    CHECK(byKey.contains(L"DISPLAY-1"));
    CHECK(!byKey.contains(L"DISPLAY-2"));

    // 新插入 kMon3（负坐标副屏）进入全屏
    const std::vector<MonitorDescriptor> replugged = {
        {kMon1, L"DISPLAY-1", kMon1Rect},
        {kMon3, L"DISPLAY-3", kMon3Rect},
    };
    const auto mon3Fs = makeNormalWindow(0x3001, kMon3, kMon3Rect, 6001, 300001);
    cache.refresh(replugged, mon3Fs, true, [](WindowHandle) { return WindowSnapshot{}; });
    CHECK(cache.monitorCount() == 2);
    CHECK(cache.isFullscreen(kMon3));
    CHECK(!cache.isFullscreen(kMon1));
    CHECK(cache.activeDisplayKey() == L"DISPLAY-3");
}

void testInvalidatedOrReusedWindowHandleNeverReturnsFakeState() {
    MultiMonitorFullscreenCache cache;
    const std::vector<MonitorDescriptor> monitors = {
        {kMon1, L"DISPLAY-1", kMon1Rect},
        {kMon2, L"DISPLAY-2", kMon2Rect},
    };
    const auto mon1Normal = makeNormalWindow(0x1001, kMon1, {100, 100, 900, 600}, 4001, 200001);
    const auto mon2Fs = makeNormalWindow(0x2001, kMon2, kMon2Rect, 5001, 100001);

    auto enterMon2Fs = [&] {
        cache.refresh(monitors, mon2Fs, true, [](WindowHandle) { return WindowSnapshot{}; });
        CHECK(cache.isFullscreen(kMon2));
    };

    // A. 记忆句柄已销毁（exists=false）
    enterMon2Fs();
    cache.refresh(monitors, mon1Normal, true, [](WindowHandle h) {
        WindowSnapshot dead{};
        dead.handle = h;
        dead.exists = false;
        return dead;
    });
    CHECK(!cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::ExitedTargetInvalid);

    // B. 记忆窗口被最小化
    enterMon2Fs();
    cache.refresh(monitors, mon1Normal, true, [&](WindowHandle) {
        auto s = mon2Fs;
        s.minimized = true;
        return s;
    });
    CHECK(!cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::ExitedTargetInvalid);

    // C. 记忆窗口被 DWM cloaked（切换虚拟桌面或 UWP 挂起）
    enterMon2Fs();
    cache.refresh(monitors, mon1Normal, true, [&](WindowHandle) {
        auto s = mon2Fs;
        s.cloaked = true;
        return s;
    });
    CHECK(!cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::ExitedTargetInvalid);

    // D. HWND 被另一进程复用（PID 或 CreateTime 不匹配）
    enterMon2Fs();
    cache.refresh(monitors, mon1Normal, true, [&](WindowHandle) {
        auto s = mon2Fs;
        s.processId = 5002;
        s.processCreateTime = 999999;
        return s;
    });
    CHECK(!cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::ExitedTargetInvalid);

    // E. 记忆窗口退出全屏尺寸
    enterMon2Fs();
    cache.refresh(monitors, mon1Normal, true, [&](WindowHandle) {
        auto s = mon2Fs;
        s.bounds = {2000, 100, 3000, 800};
        return s;
    });
    CHECK(!cache.isFullscreen(kMon2));
    CHECK(cache.queryByMonitor(kMon2).reason == TransitionReason::ExitedTargetNotFullscreen);

    // F. 配置关闭 perMonitorFullscreenHide=false 时清空记忆，仍保留 activeDisplayKey 与 fullscreenDetected
    enterMon2Fs();
    cache.refresh(monitors, mon2Fs, false, [](WindowHandle) { return WindowSnapshot{}; });
    const auto disabledSt = cache.queryByMonitor(kMon2);
    CHECK(disabledSt.valid);
    CHECK(!disabledSt.fullscreen);
    CHECK(disabledSt.fullscreenDetected);
    CHECK(disabledSt.triggerWindow == 0);
    CHECK(disabledSt.reason == TransitionReason::DisabledByConfig);
    CHECK(cache.activeDisplayKey() == L"DISPLAY-2");
}

void testConcurrentReadWriteAndHotplugStress() {
    MultiMonitorFullscreenCache cache;
    std::atomic<bool> done{false};

    std::thread writer([&] {
        for (int i = 0; i < 400; ++i) {
            cache.markDirty();
            std::vector<MonitorDescriptor> mons;
            mons.push_back({kMon1, L"DISPLAY-1", kMon1Rect});
            if (i % 3 != 0) {
                mons.push_back({kMon2, L"DISPLAY-2", kMon2Rect});
            }
            if (i % 5 == 0) {
                mons.push_back({kMon3, L"DISPLAY-3", kMon3Rect});
            }

            const WindowSnapshot fg = (i % 2 == 0)
                ? makeNormalWindow(0x2001, kMon2, kMon2Rect, 5001, 100001)
                : makeNormalWindow(0x1001, kMon1, {100, 100, 900, 600}, 4001, 200001);

            cache.refresh(mons, fg, (i % 7) != 0, [&](WindowHandle h) {
                if (h == 0x2001 && (i % 4 != 0)) {
                    return makeNormalWindow(0x2001, kMon2, kMon2Rect, 5001, 100001);
                }
                WindowSnapshot dead{};
                dead.handle = h;
                dead.exists = false;
                return dead;
            });
        }
        done.store(true, std::memory_order_release);
    });

    std::vector<std::thread> readers;
    readers.reserve(4);
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&] {
            std::uint64_t lastGen = 0;
            while (!done.load(std::memory_order_acquire)) {
                const auto gen = cache.generation();
                CHECK(gen >= lastGen);
                lastGen = gen;

                const auto s1 = cache.queryByMonitor(kMon1);
                const auto s2 = cache.queryByMonitor(kMon2);
                const auto s3 = cache.queryByMonitor(kMon3);
                if (!s1.valid) CHECK(!s1.fullscreen);
                if (!s2.valid) CHECK(!s2.fullscreen);
                if (!s3.valid) CHECK(!s3.fullscreen);
                (void)cache.isFullscreen(kMon2);
                (void)cache.snapshotByDisplayKey();
                (void)cache.activeDisplayKey();
                (void)cache.firstActiveTriggerWindow();
                (void)cache.monitorCount();
                (void)cache.isDirty();
            }
        });
    }

    writer.join();
    for (auto& t : readers) t.join();
    CHECK(cache.generation() == 400);
}

void testCodexOverlappedReadFlowAndLineFraming() {
    CodexPipeStateMachine sm;
    CHECK(sm.state() == PipeState::Idle);
    CHECK(!sm.pendingIo());
    CHECK(!sm.isTerminal());

    // 1. 发起异步读 -> ERROR_IO_PENDING -> WaitForMultipleObjects 收到 ReadSignaled -> 分片数据到达
    CHECK(sm.beginReadStep(false, 7000) == PipeAction::IssueRead);
    CHECK(sm.onReadPending() == PipeAction::WaitEvents);
    CHECK(sm.pendingIo());
    CHECK(sm.state() == PipeState::WaitingRead);

    CHECK(sm.onWaitResult(WaitEvent::ReadSignaled) == PipeAction::CompleteRead);
    CHECK(sm.onReadCompleted("{\"id\":1,\"result\":", false) == PipeAction::IssueRead);
    CHECK(!sm.pendingIo());
    CHECK(!sm.takeLine().has_value());
    CHECK(sm.hasIncompleteTrailingData());

    // 2. 同步 ReadFile 补齐第一行（CRLF）并携带第二行完整响应（LF）
    CHECK(sm.beginReadStep(false, 6500) == PipeAction::IssueRead);
    CHECK(sm.onReadCompleted("{}}\r\n{\"id\":2,\"result\":{\"rateLimits\":{}}}\n", false) == PipeAction::IssueRead);
    auto line1 = sm.takeLine();
    CHECK(line1.has_value() && *line1 == "{\"id\":1,\"result\":{}}");
    auto line2 = sm.takeLine();
    CHECK(line2.has_value() && *line2 == "{\"id\":2,\"result\":{\"rateLimits\":{}}}");
    CHECK(!sm.takeLine().has_value());
    CHECK(!sm.hasIncompleteTrailingData());

    sm.markCompleted();
    CHECK(sm.state() == PipeState::Completed);
    CHECK(sm.isTerminal());
    CHECK(sm.beginReadStep(false, 5000) == PipeAction::ExitSuccess);
}

void testCodexCancelSignalImmediateWakeAndPendingDrain() {
    CodexPipeStateMachine sm;
    CHECK(sm.beginReadStep(false, 7000) == PipeAction::IssueRead);
    CHECK(sm.onReadPending() == PipeAction::WaitEvents);
    CHECK(sm.pendingIo());

    // 取消事件触发：要求先执行 CancelIoEx + GetOverlappedResult 排空再退出，防止悬垂 OVERLAPPED
    CHECK(sm.onWaitResult(WaitEvent::CancelSignaled) == PipeAction::CancelPendingAndExit);
    CHECK(sm.state() == PipeState::Cancelled);
    CHECK(sm.pendingIo());

    // 取消态下即便排空返回字节也不应再解析，实现即时取消
    sm.onPendingCancelled("{\"id\":2,\"result\":{}}\n");
    CHECK(!sm.pendingIo());
    CHECK(!sm.takeLine().has_value());
    CHECK(sm.isTerminal());
    CHECK(sm.beginReadStep(true, 5000) == PipeAction::ExitFailure);

    // 发起前已取消：直接退出，不发起 ReadFile
    CodexPipeStateMachine sm2;
    CHECK(sm2.beginReadStep(true, 7000) == PipeAction::ExitFailure);
    CHECK(sm2.state() == PipeState::Cancelled);
    CHECK(!sm2.pendingIo());
}

void testCodexPipeHalfCloseDrainsCompleteLinesAndRejectsTruncatedTail() {
    CodexPipeStateMachine sm;
    CHECK(sm.beginReadStep(false, 7000) == PipeAction::IssueRead);
    // 收到一行完整响应 + 一段截断不完整 JSON
    CHECK(sm.onReadCompleted("{\"id\":1}\n{\"id\":2,\"trunc", false) == PipeAction::IssueRead);

    // 对端半关闭（ERROR_BROKEN_PIPE / 0 字节 EOF）
    CHECK(sm.onReadCompleted({}, true) == PipeAction::DrainLinesThenExit);
    CHECK(sm.state() == PipeState::HalfClosed);
    CHECK(sm.isTerminal());

    // 完整行可正常排空，截断尾行绝不伪造返回
    auto line1 = sm.takeLine();
    CHECK(line1.has_value() && *line1 == "{\"id\":1}");
    CHECK(!sm.takeLine().has_value());
    CHECK(sm.hasIncompleteTrailingData());

    // 同步 0 字节读也必须视为 HalfClosed，绝不死循环
    CodexPipeStateMachine smZero;
    CHECK(smZero.onReadCompleted("", false) == PipeAction::DrainLinesThenExit);
    CHECK(smZero.state() == PipeState::HalfClosed);
}

void testCodexProcessExitAndTimeoutAndOverflow() {
    // 1. 子进程先退出，但 CancelIoEx 排空时读到最后一行完整响应 -> 完整保留不丢失
    CodexPipeStateMachine smProc;
    CHECK(smProc.onReadPending() == PipeAction::WaitEvents);
    CHECK(smProc.onWaitResult(WaitEvent::ProcessSignaled) == PipeAction::CancelPendingAndExit);
    CHECK(smProc.state() == PipeState::ProcessExited);
    smProc.onPendingCancelled("{\"id\":2,\"result\":{}}\n");
    CHECK(!smProc.pendingIo());
    auto finalLine = smProc.takeLine();
    CHECK(finalLine.has_value() && *finalLine == "{\"id\":2,\"result\":{}}");

    // 2. 超时计算与边界溢出保护
    CHECK(computeRemainingTimeoutMs(1000, 1000) == 0);
    CHECK(computeRemainingTimeoutMs(1500, 1000) == 0);
    CHECK(computeRemainingTimeoutMs(1000, 8000) == 7000);
    CHECK(computeRemainingTimeoutMs(0, 0xFFFFFFFFFFFFULL) == 0x7FFFFFFFu);

    CodexPipeStateMachine smTimeout;
    CHECK(smTimeout.beginReadStep(false, 0) == PipeAction::ExitFailure);
    CHECK(smTimeout.state() == PipeState::TimedOut);

    CodexPipeStateMachine smWaitTimeout;
    CHECK(smWaitTimeout.onReadPending() == PipeAction::WaitEvents);
    CHECK(smWaitTimeout.onWaitResult(WaitEvent::Timeout) == PipeAction::CancelPendingAndExit);
    CHECK(smWaitTimeout.state() == PipeState::TimedOut);
    smWaitTimeout.onPendingCancelled();
    CHECK(!smWaitTimeout.pendingIo());

    CodexPipeStateMachine smWaitFail;
    CHECK(smWaitFail.onReadPending() == PipeAction::WaitEvents);
    CHECK(smWaitFail.onWaitResult(WaitEvent::WaitFailed) == PipeAction::CancelPendingAndExit);
    CHECK(smWaitFail.state() == PipeState::Error);
    smWaitFail.onPendingCancelled();
    CHECK(!smWaitFail.pendingIo());

    // 3. 缓冲区溢出保护
    CodexPipeStateMachine smSmall(32);
    CHECK(smSmall.onReadCompleted(std::string(64, 'x'), false) == PipeAction::ExitFailure);
    CHECK(smSmall.overflowed());
    CHECK(smSmall.state() == PipeState::Error);
    CHECK(smSmall.bufferedBytes() == 0);
}

bool fillOsSecureRandom(std::span<std::uint8_t> out) {
#ifdef _WIN32
    return BCRYPT_SUCCESS(BCryptGenRandom(
        nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
#else
    std::size_t filled = 0;
    while (filled < out.size()) {
        const ssize_t n = ::getrandom(out.data() + filled, out.size() - filled, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        filled += static_cast<std::size_t>(n);
    }
    return true;
#endif
}

bool containsIllegalPipeSuffixChar(std::wstring_view suffix) noexcept {
    constexpr std::wstring_view kIllegal = L"\\/:*?\"<>| \t\r\n";
    for (wchar_t ch : suffix) {
        if (static_cast<std::uint32_t>(ch) < 0x20u || kIllegal.find(ch) != std::wstring_view::npos) {
            return true;
        }
    }
    return false;
}

void testCodexPipeNameEntropyAndFormatValidation() {
    // 1. 正向：128-bit 与 256-bit 高熵随机字节生成合法管道名
    const std::array<std::uint8_t, 16> rnd128{
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
    };
    const auto name128 = makeCodexPipeName(4242, rnd128);
    CHECK(name128.has_value());
    CHECK(*name128 == L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdeffedcba9876543210");
    CHECK(isValidCodexPipeName(*name128));
    CHECK(!containsIllegalPipeSuffixChar(std::wstring_view(*name128).substr(kCodexPipePrefix.size())));

    std::array<std::uint8_t, 32> rnd256{};
    for (std::size_t i = 0; i < rnd256.size(); ++i) {
        rnd256[i] = static_cast<std::uint8_t>((i * 19u + 7u) & 0xFFu);
    }
    const auto name256 = makeCodexPipeName(0xFFFFFFFFu, rnd256);
    CHECK(name256.has_value());
    CHECK(isValidCodexPipeName(*name256));
    CHECK(name256->size() == kCodexPipePrefix.size() + 10u + 1u + 64u);

    // 2. 负向：无效 PID（0）必须 fail-closed 拒绝
    CHECK(!makeCodexPipeName(0, rnd128).has_value());

    // 3. 负向：随机字节长度不足 128-bit 或超过上限必须拒绝
    CHECK(!hasSufficientPipeEntropy(std::span<const std::uint8_t>{}));
    CHECK(!makeCodexPipeName(4242, std::span<const std::uint8_t>{}).has_value());
    const std::array<std::uint8_t, 8> short8{1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(!makeCodexPipeName(4242, short8).has_value());
    const std::array<std::uint8_t, 15> short15{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    CHECK(!makeCodexPipeName(4242, short15).has_value());
    std::array<std::uint8_t, 65> tooLong65{};
    for (std::size_t i = 0; i < tooLong65.size(); ++i) {
        tooLong65[i] = static_cast<std::uint8_t>(i + 1u);
    }
    CHECK(!makeCodexPipeName(4242, tooLong65).has_value());

    // 4. 负向：全零 / 全常量 / 低熵退化随机缓冲必须 fail-closed 拒绝
    const std::array<std::uint8_t, 16> allZero{};
    CHECK(!hasSufficientPipeEntropy(allZero));
    CHECK(!makeCodexPipeName(4242, allZero).has_value());

    std::array<std::uint8_t, 16> allOnes{};
    allOnes.fill(0xFFu);
    CHECK(!hasSufficientPipeEntropy(allOnes));
    CHECK(!makeCodexPipeName(4242, allOnes).has_value());

    const std::array<std::uint8_t, 16> twoVal{
        0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55,
        0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55,
    };
    CHECK(!hasSufficientPipeEntropy(twoVal));
    CHECK(!makeCodexPipeName(4242, twoVal).has_value());

    const std::array<std::uint8_t, 16> threeVal{
        1, 2, 3, 1, 2, 3, 1, 2, 3, 1, 2, 3, 1, 2, 3, 1,
    };
    CHECK(!hasSufficientPipeEntropy(threeVal));
    CHECK(!makeCodexPipeName(4242, threeVal).has_value());

    // 5. 负向：isValidCodexPipeName 拒绝旧版可预测序号、格式异常、低熵及非法路径字符
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.1"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.123456"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.LyricStdout.4242.0123456789abcdeffedcba9876543210"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.0.0123456789abcdeffedcba9876543210"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.042.0123456789abcdeffedcba9876543210"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4294967296.0123456789abcdeffedcba9876543210"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789ABCDEFfedcba98765432"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdef0123456789abcde"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdef0123456789abcdef0"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.00000000000000000000000000000000"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdeffedcba9876543210\\evil"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdeffedcba9876543210/.."));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdeffedcba9876543210:stream"));
    CHECK(!isValidCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242.0123456789abcdeffedcba9876543210 "));
    std::wstring withNul = *name128;
    withNul.push_back(L'\0');
    CHECK(!isValidCodexPipeName(withNul));
}

void testCodexPipePeerAuthorizationPolicy() {
    CHECK(isAuthorizedCodexPipePeer(4242, 4242, 0, true));
    CHECK(isAuthorizedCodexPipePeer(9001, 4242, 9001, true));
    CHECK(isAuthorizedCodexPipePeer(4242, 4242, 9001, true));
    // 未通过同用户/同会话/完整性校验即使 PID 匹配也必须拒绝
    CHECK(!isAuthorizedCodexPipePeer(4242, 4242, 9001, false));
    CHECK(!isAuthorizedCodexPipePeer(9001, 4242, 9001, false));
    // PID 为 0 或第三方恶意进程 PID 必须拒绝
    CHECK(!isAuthorizedCodexPipePeer(0, 4242, 9001, true));
    CHECK(!isAuthorizedCodexPipePeer(7777, 4242, 9001, true));
    CHECK(!isAuthorizedCodexPipePeer(4242, 0, 0, true));
}

void testCodexConcurrentUniquePipeNames() {
    constexpr int kThreads = 4;
    constexpr int kPerThread = 500;
    std::vector<std::vector<std::wstring>> perThreadNames(kThreads);
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            perThreadNames[static_cast<std::size_t>(t)].reserve(kPerThread);
            for (int i = 0; i < kPerThread; ++i) {
                std::array<std::uint8_t, kMinCodexPipeRandomBytes> rnd{};
                CHECK(fillOsSecureRandom(rnd));
                auto nameOpt = makeCodexPipeName(4242, rnd);
                CHECK(nameOpt.has_value());
                CHECK(nameOpt->starts_with(L"\\\\.\\pipe\\DotIsle.CodexStdout.4242."));
                CHECK(isValidCodexPipeName(*nameOpt));
                const std::wstring_view suffix = std::wstring_view(*nameOpt).substr(kCodexPipePrefix.size());
                CHECK(!containsIllegalPipeSuffixChar(suffix));
                const std::size_t dot = suffix.find(L'.');
                CHECK(dot != std::wstring_view::npos);
                CHECK(suffix.substr(dot + 1u).size() >= kMinCodexPipeHexChars);
                perThreadNames[static_cast<std::size_t>(t)].push_back(std::move(*nameOpt));
            }
        });
    }
    for (auto& th : threads) th.join();

    std::unordered_set<std::wstring> uniqueNames;
    uniqueNames.reserve(kThreads * kPerThread);
    for (const auto& vec : perThreadNames) {
        for (const auto& name : vec) {
            CHECK(uniqueNames.insert(name).second);
        }
    }
    CHECK(uniqueNames.size() == kThreads * kPerThread);
}

#ifdef _WIN32
void testWindowsCodexPipeAclAndClientPidVerification() {
    std::array<std::uint8_t, kMinCodexPipeRandomBytes> rnd{};
    CHECK(fillOsSecureRandom(rnd));
    const std::uint32_t selfPid = static_cast<std::uint32_t>(GetCurrentProcessId());
    const auto pipeNameOpt = makeCodexPipeName(selfPid, rnd);
    CHECK(pipeNameOpt.has_value());
    CHECK(isValidCodexPipeName(*pipeNameOpt));

    std::wstring sdErr;
    auto pipeSd = island::pipe_security::PipeSecurityDescriptor::createForCurrentUser(&sdErr);
    CHECK(pipeSd.has_value() && pipeSd->attributes() != nullptr);
    CHECK(island::pipe_security::verifyPipeSddlPolicy(pipeSd->sddl(), pipeSd->userSid()));

    HANDLE serverPipe = CreateNamedPipeW(
        pipeNameOpt->c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 65536, 0, pipeSd->attributes());
    CHECK(serverPipe != INVALID_HANDLE_VALUE);

    // 验证 FILE_FLAG_FIRST_PIPE_INSTANCE 阻断二次抢注
    HANDLE hijackPipe = CreateNamedPipeW(
        pipeNameOpt->c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 65536, 0, pipeSd->attributes());
    CHECK(hijackPipe == INVALID_HANDLE_VALUE);

    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(ev != nullptr);
    OVERLAPPED connectOv{};
    connectOv.hEvent = ev;
    bool connectPending = false;
    if (!ConnectNamedPipe(serverPipe, &connectOv)) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            connectPending = true;
        } else {
            CHECK(err == ERROR_PIPE_CONNECTED);
        }
    }

    HANDLE clientPipe = CreateFileW(
        pipeNameOpt->c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    CHECK(clientPipe != INVALID_HANDLE_VALUE);
    if (connectPending) {
        DWORD dummy = 0;
        CHECK(GetOverlappedResult(serverPipe, &connectOv, &dummy, TRUE) != FALSE);
    }

    ULONG clientPid = 0;
    CHECK(GetNamedPipeClientProcessId(serverPipe, &clientPid) != FALSE);
    CHECK(static_cast<std::uint32_t>(clientPid) == selfPid);

    std::wstring verifyReason;
    const bool identityOk = island::pipe_security::verifyConnectedPipeClient(serverPipe, &verifyReason);
    CHECK(identityOk);
    CHECK(isAuthorizedCodexPipePeer(static_cast<std::uint32_t>(clientPid), selfPid, 0, identityOk));
    CHECK(!isAuthorizedCodexPipePeer(static_cast<std::uint32_t>(clientPid), selfPid + 1u, selfPid + 2u, identityOk));

    // 验证受保护重叠管道可正常收发 JSON-RPC 帧
    const std::string payload = "{\"id\":2,\"result\":{\"rateLimits\":{}}}\n";
    DWORD written = 0;
    CHECK(WriteFile(clientPipe, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) != FALSE);
    CHECK(written == payload.size());
    CloseHandle(clientPipe);

    ResetEvent(ev);
    OVERLAPPED readOv{};
    readOv.hEvent = ev;
    char buf[256]{};
    DWORD got = 0;
    if (!ReadFile(serverPipe, buf, sizeof(buf), &got, &readOv)) {
        CHECK(GetLastError() == ERROR_IO_PENDING);
        CHECK(GetOverlappedResult(serverPipe, &readOv, &got, TRUE) != FALSE);
    }
    CHECK(std::string(buf, got) == payload);

    DisconnectNamedPipe(serverPipe);
    CloseHandle(serverPipe);
    CloseHandle(ev);
}
#endif

} // namespace

int main() {
    testPerMonitorIndependentFullscreenAndCrossMonitorFocus();
    testHotplugUnplugAndInvalidMonitorHandles();
    testInvalidatedOrReusedWindowHandleNeverReturnsFakeState();
    testConcurrentReadWriteAndHotplugStress();
    testCodexOverlappedReadFlowAndLineFraming();
    testCodexCancelSignalImmediateWakeAndPendingDrain();
    testCodexPipeHalfCloseDrainsCompleteLinesAndRejectsTruncatedTail();
    testCodexProcessExitAndTimeoutAndOverflow();
    testCodexPipeNameEntropyAndFormatValidation();
    testCodexPipePeerAuthorizationPolicy();
    testCodexConcurrentUniquePipeNames();
#ifdef _WIN32
    testWindowsCodexPipeAclAndClientPidVerification();
#endif
    std::printf("perf_async_fullscreen_guard_codex_pipe_test: ALL PASSED\n");
    return 0;
}
