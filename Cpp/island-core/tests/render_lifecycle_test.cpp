#include "render_lifecycle.h"
#include "session_lifecycle.h"
#include "online_lyrics_pipe.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace rl = island::render_lifecycle;

namespace {

int g_passed = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL at line %d: %s\n", line, expr);
        std::fflush(stderr);
        std::abort();
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testHresultClassificationAndDeviceRemovedReason() {
    CHECK(rl::classifyRenderHresult(rl::kHrOk) == rl::RenderErrorKind::None);
    CHECK(rl::classifyRenderHresult(rl::kHrDxgiWasStillDrawing) == rl::RenderErrorKind::TransientBusy);
    CHECK(!rl::shouldDropRetainedDevice(rl::kHrDxgiWasStillDrawing));

    // Real device-lost HRESULTs
    const int32_t lostCodes[] = {
        rl::kHrDxgiDeviceRemoved,
        rl::kHrDxgiDeviceReset,
        rl::kHrDxgiDeviceHung,
        rl::kHrDxgiDriverInternalError,
        rl::kHrDxgiSessionDisconnected,
        rl::kHrD2dRecreateTarget,
    };
    for (int32_t code : lostCodes) {
        CHECK(rl::isDeviceLostHresult(code));
        CHECK(rl::classifyRenderHresult(code) == rl::RenderErrorKind::DeviceLost);
        CHECK(rl::shouldDropRetainedDevice(code));
    }

    // S_OK or WAS_STILL_DRAWING paired with a real GetDeviceRemovedReason() failure must be treated as DeviceLost
    CHECK(rl::classifyRenderHresult(rl::kHrOk, rl::kHrDxgiDeviceRemoved) == rl::RenderErrorKind::DeviceLost);
    CHECK(rl::classifyRenderHresult(rl::kHrDxgiWasStillDrawing, rl::kHrDxgiDeviceHung) == rl::RenderErrorKind::DeviceLost);
    CHECK(rl::shouldDropRetainedDevice(rl::kHrOk, rl::kHrDxgiDeviceReset));

    // Duplicate target errors
    CHECK(rl::classifyRenderHresult(rl::kHrDcompWindowAlreadyComposed) == rl::RenderErrorKind::DuplicateTarget);
    CHECK(rl::classifyRenderHresult(rl::kHrAccessDenied) == rl::RenderErrorKind::DuplicateTarget);
    CHECK(!rl::shouldDropRetainedDevice(rl::kHrDcompWindowAlreadyComposed));

    // Fatal / unknown
    CHECK(rl::classifyRenderHresult(rl::kHrFail) == rl::RenderErrorKind::FatalOrUnknown);
    CHECK(rl::shouldDropRetainedDevice(rl::kHrFail));
    ++g_passed;
}

void testWarpFallbackFullChain() {
    // 1. Hardware succeeds -> WARP and cleanup never invoked
    {
        int hwCalls = 0, cleanupCalls = 0, warpCalls = 0;
        const auto res = rl::initDeviceWithWarpFallback(
            false,
            [&]() { ++hwCalls; return rl::kHrOk; },
            [&]() { ++cleanupCalls; },
            [&]() { ++warpCalls; return rl::kHrOk; });
        CHECK(res.succeeded);
        CHECK(!res.usingWarp);
        CHECK(res.finalHr() == rl::kHrOk);
        CHECK(hwCalls == 1 && cleanupCalls == 0 && warpCalls == 0);
    }

    // 2. Hardware D3D11CreateDevice succeeds, DCompositionCreateDevice fails -> cleanup + WARP succeeds
    {
        int cleanupCalls = 0, warpCalls = 0;
        const auto res = rl::initDeviceWithWarpFallback(
            false,
            [&]() { return rl::kHrDxgiUnsupported; },
            [&]() { ++cleanupCalls; },
            [&]() { ++warpCalls; return rl::kHrOk; });
        CHECK(res.succeeded);
        CHECK(res.usingWarp);
        CHECK(res.hardwareHr == rl::kHrDxgiUnsupported);
        CHECK(res.warpHr == rl::kHrOk);
        CHECK(cleanupCalls == 1 && warpCalls == 1);
    }

    // 3. forceWarp skips hardware entirely
    {
        int hwCalls = 0, cleanupCalls = 0, warpCalls = 0;
        const auto res = rl::initDeviceWithWarpFallback(
            true,
            [&]() { ++hwCalls; return rl::kHrOk; },
            [&]() { ++cleanupCalls; },
            [&]() { ++warpCalls; return rl::kHrOk; });
        CHECK(res.succeeded);
        CHECK(res.usingWarp);
        CHECK(hwCalls == 0 && cleanupCalls == 0 && warpCalls == 1);
    }

    // 4. Both hardware and WARP fail -> must report failure, no fake success
    {
        int cleanupCalls = 0;
        const auto res = rl::initDeviceWithWarpFallback(
            false,
            [&]() { return rl::kHrDxgiDeviceRemoved; },
            [&]() { ++cleanupCalls; },
            [&]() { return rl::kHrFail; });
        CHECK(!res.succeeded);
        CHECK(res.usingWarp);
        CHECK(res.hardwareHr == rl::kHrDxgiDeviceRemoved);
        CHECK(res.warpHr == rl::kHrFail);
        CHECK(res.finalHr() == rl::kHrFail);
        CHECK(cleanupCalls == 1);
    }
    ++g_passed;
}

void testCompositionTeardownOrderAndPartialInitRollback() {
    // 1. Exact teardown order: Root(nullptr) -> Target.Close() -> release visuals -> Compositor.Close() -> Classic DComp
    {
        std::vector<std::string> steps;
        rl::runCompositionTeardown(
            [&]() { steps.push_back("detach_root"); },
            [&]() { steps.push_back("close_target"); },
            [&]() { steps.push_back("release_visuals"); },
            [&]() { steps.push_back("close_compositor"); },
            [&]() { steps.push_back("teardown_classic"); });
        CHECK(steps.size() == 5);
        CHECK(steps[0] == "detach_root");
        CHECK(steps[1] == "close_target");
        CHECK(steps[2] == "release_visuals");
        CHECK(steps[3] == "close_compositor");
        CHECK(steps[4] == "teardown_classic");
    }

    // 2. Partial WUC init rollback: CreateDesktopWindowTarget succeeded, surface creation failed ->
    //    must Close() target and compositor so classic CreateTargetForHwnd does NOT hit duplicate target.
    {
        bool hwndTargetBound = true;
        bool compositorOpen = true;
        rl::runCompositionTeardown(
            [&]() { /* detach root */ },
            [&]() { hwndTargetBound = false; }, // wucTarget.Close() unbinds HWND
            [&]() {},
            [&]() { compositorOpen = false; },  // wucCompositor.Close()
            [&]() {});
        CHECK(!hwndTargetBound);
        CHECK(!compositorOpen);
    }

    // 3. Exception isolation: throwing in earlier teardown step must NOT skip Close() of remaining objects
    {
        bool targetClosed = false;
        bool visualsReleased = false;
        bool compositorClosed = false;
        bool classicTornDown = false;
        rl::runCompositionTeardown(
            [&]() { throw std::runtime_error("root detach failed"); },
            [&]() { targetClosed = true; throw std::runtime_error("close threw"); },
            [&]() { visualsReleased = true; },
            [&]() { compositorClosed = true; },
            [&]() { classicTornDown = true; });
        CHECK(targetClosed);
        CHECK(visualsReleased);
        CHECK(compositorClosed);
        CHECK(classicTornDown);
    }
    ++g_passed;
}

void testRenderRecoveryBoundedExponentialBackoff() {
    // Main host schedule: 50, 100, 200, 400, 800, 1600, 3000
    rl::RenderRecoveryState mainState;
    CHECK(mainState.canAttempt(1000));
    CHECK(!mainState.inBackoff(1000));

    const uint64_t expectedMain[] = {50, 100, 200, 400, 800, 1600, 3000, 3000, 3000};
    uint64_t now = 10000;
    for (std::size_t i = 0; i < sizeof(expectedMain) / sizeof(expectedMain[0]); ++i) {
        const uint64_t retryAt = mainState.recordFailure(now, rl::kHrDxgiDeviceRemoved, rl::kHrDxgiDeviceHung);
        CHECK(mainState.lastDelayMs() == expectedMain[i]);
        CHECK(retryAt == now + expectedMain[i]);
        CHECK(mainState.consecutiveFailures() == static_cast<uint32_t>(i + 1));
        CHECK(mainState.lastError() == rl::kHrDxgiDeviceRemoved);
        CHECK(mainState.lastRemovedReason() == rl::kHrDxgiDeviceHung);
        CHECK(mainState.lastErrorKind() == rl::RenderErrorKind::DeviceLost);
        // Zero-delay tight spin must be impossible immediately after failure
        CHECK(!mainState.canAttempt(now));
        CHECK(mainState.inBackoff(now));
        CHECK(!mainState.canAttempt(retryAt - 1));
        CHECK(mainState.canAttempt(retryAt));
        CHECK(!mainState.inBackoff(retryAt));
        now = retryAt;
    }

    // Success clears backoff and failure counter completely
    mainState.recordSuccess();
    CHECK(mainState.consecutiveFailures() == 0);
    CHECK(mainState.canAttempt(now));
    CHECK(!mainState.inBackoff(now));
    CHECK(mainState.lastError() == rl::kHrOk);

    // Secondary host schedule: 100, 200, 400, 800, 1600, 3000, 3000
    rl::RenderRecoveryState secState(rl::RenderRecoveryState::kDefaultSecondaryBackoffMs);
    CHECK(secState.recordFailure(500, rl::kHrD2dRecreateTarget) == 600);
    CHECK(secState.lastDelayMs() == 100);
    CHECK(secState.recordFailure(600, rl::kHrD2dRecreateTarget) == 800);
    CHECK(secState.lastDelayMs() == 200);
    secState.reset();
    CHECK(secState.canAttempt(601));
    CHECK(secState.consecutiveFailures() == 0);

    // Overflow safety near UINT64_MAX
    const uint64_t nearMax = UINT64_MAX - 10;
    CHECK(secState.recordFailure(nearMax, rl::kHrFail) == UINT64_MAX);
    ++g_passed;
}

void testSystemLifecycleEventsPowerSessionRdpDrag() {
    // Power suspend / resume
    {
        const auto susp = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::PowerSuspend);
        CHECK(susp.suspendRenderer && !susp.resetRenderer);

        const auto autoRes = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::PowerResumeAutomatic);
        CHECK(autoRes.resetRenderer && autoRes.invalidateTopology && autoRes.forceReposition);
        CHECK(autoRes.markDirty && autoRes.resetBackoff && autoRes.sendDevicesReset && autoRes.sendDisplays);

        const auto userRes = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::PowerResumeSuspend);
        CHECK(userRes.resetRenderer && userRes.invalidateTopology && userRes.resetBackoff && !userRes.sendDevicesReset);
    }

    // Session lock / unlock & RDP connect / disconnect
    {
        const auto lock = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::SessionLock);
        CHECK(lock.setLocked.has_value() && *lock.setLocked);
        CHECK(lock.suspendRenderer && !lock.resetRenderer);

        const auto unlock = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::SessionUnlock);
        CHECK(unlock.setLocked.has_value() && !*unlock.setLocked);
        CHECK(unlock.resetRenderer && unlock.invalidateTopology && unlock.forceReposition && unlock.resetBackoff);

        const auto rdpIn = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::SessionRemoteConnect);
        CHECK(rdpIn.resetRenderer && rdpIn.invalidateTopology && rdpIn.forceReposition && rdpIn.resetBackoff && rdpIn.sendDisplays);

        const auto consoleIn = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::SessionConsoleConnect);
        CHECK(consoleIn.resetRenderer && consoleIn.invalidateTopology && consoleIn.resetBackoff);

        const auto rdpOut = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::SessionRemoteDisconnect);
        CHECK(rdpOut.suspendRenderer && rdpOut.invalidateTopology && !rdpOut.resetRenderer);
    }

    // Display / DPI / Drag end
    {
        const auto disp = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::DisplayChange);
        CHECK(disp.resetRenderer && disp.invalidateTopology && disp.forceReposition && disp.sendDisplays);

        const auto dpiDragging = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::DpiChange, true, true);
        CHECK(dpiDragging.resetRenderer && !dpiDragging.forceReposition && dpiDragging.invalidateTopology);

        const auto dragSameDpi = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::DragEnded, false, false);
        CHECK(!dragSameDpi.resetRenderer && !dragSameDpi.markDirty);

        const auto dragNewDpi = rl::evaluateSystemLifecycleEvent(rl::SystemLifecycleEvent::DragEnded, true, false);
        CHECK(dragNewDpi.resetRenderer && dragNewDpi.markDirty && dragNewDpi.resetBackoff);
    }
    ++g_passed;
}

void testTopologyCacheHotplugImmediateCleanup() {
    rl::TopologyCacheState cache;
    // Initial state must refresh immediately
    CHECK(cache.shouldRefreshMonitors(1000, false, true));
    cache.markMonitorsRefreshed(1000);
    cache.markProbesRefreshed(1000);

    // Within 2500ms steady state: throttled (no per-frame EnumDisplayDevicesW)
    CHECK(!cache.shouldRefreshMonitors(1100, false, false));
    CHECK(!cache.shouldRefreshMonitors(3499, false, false));
    CHECK(cache.shouldRefreshMonitors(3500, false, false));

    // Hot-unplug occurs at t=1120ms -> invalidate() triggers IMMEDIATE refresh (zero 2.5s stale lag)
    cache.invalidate();
    CHECK(cache.shouldRefreshMonitors(1120, false, false));
    cache.markMonitorsRefreshed(1120);
    CHECK(!cache.isDirty());
    // Probes must still refresh immediately after markMonitorsRefreshed()
    CHECK(cache.shouldRefreshProbes(1120, false));
    cache.markProbesRefreshed(1120);
    CHECK(!cache.shouldRefreshProbes(1120, false));

    // Pending force reset is preserved and consumed cleanly
    cache.requestForceReset();
    CHECK(cache.hasPendingForceReset());
    CHECK(cache.consumeForceReset(false));
    CHECK(!cache.hasPendingForceReset());
    CHECK(!cache.consumeForceReset(false));
    CHECK(cache.consumeForceReset(true));

    // Stale monitor ID diff
    const std::set<std::wstring> existing{L"MON-1", L"MON-2", L"MON-3"};
    const std::set<std::wstring> active{L"MON-1"};
    const auto stale = rl::computeStaleMonitorIds(existing, active);
    CHECK(stale.size() == 2);
    CHECK(stale[0] == L"MON-2" && stale[1] == L"MON-3");
    ++g_passed;
}

void testHostPresentationGatePreventsBlankFlash() {
    rl::HostPresentationGate gate;
    gate.onWindowCreated();
    CHECK(!gate.firstFramePresented());
    CHECK(!gate.isVisible());
    CHECK(!gate.shouldShowDuringSync());

    // First frame presented -> must request SW_SHOWNOACTIVATE exactly once
    CHECK(gate.onFramePresented());
    CHECK(gate.firstFramePresented());
    CHECK(gate.isVisible());
    CHECK(gate.shouldShowDuringSync());

    // Subsequent frames do not re-trigger show transition
    CHECK(!gate.onFramePresented());
    CHECK(gate.shouldShowDuringSync());

    // Renderer reset (e.g. DPI change) blocks SWP_SHOWWINDOW during sync until redrawn
    gate.onRendererReset();
    CHECK(!gate.firstFramePresented());
    CHECK(!gate.shouldShowDuringSync());
    CHECK(!gate.onFramePresented()); // window was already visible
    CHECK(gate.shouldShowDuringSync());

    // Full clear (error or pause) hides window; next create/draw must wait for first frame again
    gate.onCleared();
    CHECK(!gate.firstFramePresented());
    CHECK(!gate.isVisible());
    CHECK(!gate.shouldShowDuringSync());
    CHECK(gate.onFramePresented());
    CHECK(gate.isVisible());
    ++g_passed;
}

void testMusicVisibilityTransitions() {
    using namespace std::chrono_literals;
    using Fade = rl::MusicVisibility;
    const Fade::Time start{};
    Fade fade;
    CHECK(!fade.update(start, false, true));
    CHECK(!fade.moving() && !fade.leaving());
    CHECK(fade.opacity() == 0.f);

    fade.update(start, true, true);
    CHECK(fade.moving() && !fade.leaving());
    CHECK(!fade.acceptsInput());
    CHECK(fade.opacity() == 0.f);
    // 冷启动耗时超过动画时长，仍从真正展示的第一帧开始。
    const auto first = start + 320ms;
    fade.onFirstPresent(first);
    CHECK(fade.update(first + 20ms, true, true));
    CHECK(fade.acceptsInput());
    CHECK(fade.opacity() > 0.f && fade.opacity() < 1.f);
    for (int ms = 21; ms <= 180; ++ms) {
        const float previous = fade.opacity();
        fade.update(first + std::chrono::milliseconds(ms), true, true);
        CHECK(fade.opacity() >= previous && fade.opacity() <= 1.f);
    }
    CHECK(!fade.moving() && fade.opacity() == 1.f);
    CHECK(!fade.update(first + 1s, true, true));

    const auto stop = first + 2s;
    fade.update(stop, false, true);
    CHECK(fade.leaving());
    CHECK(!fade.acceptsInput());
    for (int ms = 1; ms <= 75; ++ms) {
        const float previous = fade.opacity();
        CHECK(fade.update(stop + std::chrono::milliseconds(ms), false, true));
        CHECK(fade.opacity() < previous && fade.opacity() > 0.f);
    }
    const float interrupted = fade.opacity();
    fade.update(stop + 75ms, true, true);
    CHECK(!fade.leaving() && fade.opacity() == interrupted);
    CHECK(fade.acceptsInput());
    fade.update(stop + 100ms, true, true);
    CHECK(fade.opacity() > interrupted && fade.opacity() < 1.f);
    const float partial = fade.opacity();
    fade.update(stop + 100ms, false, true);
    CHECK(fade.leaving() && fade.opacity() == partial);
    fade.update(stop + 250ms, false, true);
    CHECK(!fade.leaving() && !fade.moving() && fade.opacity() == 0.f);

    // 其他活动直接接管。强制隐藏和减少动态效果均应立即落稳。
    fade.update(stop + 300ms, true, false);
    CHECK(fade.opacity() == 1.f && !fade.moving());
    fade.update(stop + 310ms, false, true);
    CHECK(!fade.leaving() && fade.opacity() == 0.f);
    fade.update(stop + 400ms, true, true);
    fade.update(stop + 500ms, true, true);
    CHECK(fade.moving());
    fade.update(stop + 510ms, false, false);
    CHECK(!fade.moving() && fade.opacity() == 0.f);
    ++g_passed;
}

void testRuntimeDpiChangeAndInputRegionScaling() {
    // Sanitize boundary DPI values
    CHECK(rl::sanitizeDpi(0) == 96u);
    CHECK(rl::sanitizeDpi(12) == 48u);
    CHECK(rl::sanitizeDpi(96) == 96u);
    CHECK(rl::sanitizeDpi(144) == 144u);
    CHECK(rl::sanitizeDpi(192) == 192u);
    CHECK(rl::sanitizeDpi(960) == 480u);

    // Same DPI -> no rebuild
    const auto same = rl::evaluateRuntimeDpiChange(144, 144);
    CHECK(same.dpi == 144u && !same.changed && !same.rebuildRenderer && !same.invalidateRegionCache);

    // 100% -> 150% -> 200% -> 100% transitions
    const auto to150 = rl::evaluateRuntimeDpiChange(96, 144);
    CHECK(to150.dpi == 144u && to150.changed && to150.rebuildRenderer && to150.invalidateRegionCache);
    const auto to200 = rl::evaluateRuntimeDpiChange(to150.dpi, 192);
    CHECK(to200.dpi == 192u && to200.changed && to200.rebuildRenderer);
    const auto back100 = rl::evaluateRuntimeDpiChange(to200.dpi, 96);
    CHECK(back100.dpi == 96u && back100.changed && back100.rebuildRenderer);

    // Hit-test physical -> DIP round-trip consistency across DPIs
    CHECK(std::abs(rl::physicalToDip(100, 96) - 100.f) < 0.01f);
    CHECK(std::abs(rl::physicalToDip(150, 144) - 100.f) < 0.01f);
    CHECK(std::abs(rl::physicalToDip(200, 192) - 100.f) < 0.01f);

    // Taskbar bottom-dock & top-dock input region scaling
    const rl::DipRect tbCap{200.f, 212.f, 320.f, 40.f};
    const auto tb96 = rl::computeTaskbarCapsuleRegionPx(tbCap, false, 260.f, 96);
    const auto tb144 = rl::computeTaskbarCapsuleRegionPx(tbCap, false, 260.f, 144);
    const auto tb192 = rl::computeTaskbarCapsuleRegionPx(tbCap, false, 260.f, 192);
    CHECK(tb96.left == 198 && tb96.right == 522 && tb96.bottom == 260);
    CHECK(tb144.left == 298 && tb144.right == 782 && tb144.bottom == 390);
    CHECK(tb192.left == 398 && tb192.right == 1042 && tb192.bottom == 520);

    const auto tbTop144 = rl::computeTaskbarCapsuleRegionPx({200.f, 4.f, 320.f, 40.f}, true, 260.f, 144);
    CHECK(tbTop144.top == 0);
    CHECK(tbTop144.bottom == 68); // ceil(44 * 1.5) + 2

    const auto tbCard144 = rl::computeTaskbarCardRegionPx({158.f, 32.f, 404.f, 168.f}, 144);
    CHECK(tbCard144.left == 235 && tbCard144.top == 46 && tbCard144.right == 845 && tbCard144.bottom == 302);

    // SideDock input region scaling & clamping at left=0
    const rl::DipRect sdBox{0.f, 100.f, 36.f, 168.f};
    const auto sd96 = rl::computeSideDockRegionPx(sdBox, 96);
    const auto sd144 = rl::computeSideDockRegionPx(sdBox, 144);
    CHECK(sd96.left == 0 && sd96.top == 86 && sd96.right == 50 && sd96.bottom == 282 && sd96.cornerDiameter == 0);
    CHECK(sd144.left == 0 && sd144.top == 129 && sd144.right == 75 && sd144.bottom == 423 && sd144.cornerDiameter == 0);
    ++g_passed;
}

void testModalMenuLifecycleUnwindOnShutdown() {
    island::session_lifecycle::ModalMenuLifecycle lifecycle;
    CHECK(!lifecycle.isMenuActive());
    CHECK(!lifecycle.isShutdownRequested());

    // Normal open/close cycle
    CHECK(lifecycle.beginMenu());
    CHECK(lifecycle.isMenuActive());
    lifecycle.endMenu();
    CHECK(!lifecycle.isMenuActive());

    // Shutdown while menu is active must invoke cancel callback and return true
    CHECK(lifecycle.beginMenu());
    int cancelCalls = 0;
    CHECK(lifecycle.requestShutdown([&]() { ++cancelCalls; }));
    CHECK(cancelCalls == 1);
    CHECK(lifecycle.isShutdownRequested());
    lifecycle.endMenu();
    CHECK(!lifecycle.isMenuActive());

    // Repeated shutdown after menu ended does not re-trigger unwind
    CHECK(!lifecycle.requestShutdown([&]() { ++cancelCalls; }));
    CHECK(cancelCalls == 1);

    // Opening a new modal menu after shutdown is rejected
    CHECK(!lifecycle.beginMenu());
    CHECK(!lifecycle.isMenuActive());

    // Reset restores clean state
    lifecycle.reset();
    CHECK(!lifecycle.isShutdownRequested());
    CHECK(lifecycle.beginMenu());
    lifecycle.endMenu();
    ++g_passed;
}

void testLyricsPipeLineBufferAndTimeout() {
    namespace lp = island::lyrics_pipe;
    lp::PipeLineBuffer buf(32);

    // Partial chunks + CRLF + multi-line extraction
    CHECK(buf.append("{\"a\":1"));
    CHECK(!buf.takeLine().has_value());
    CHECK(buf.append("}\r\n{\"b\":2}\npart"));
    auto l1 = buf.takeLine();
    CHECK(l1.has_value() && *l1 == "{\"a\":1}");
    auto l2 = buf.takeLine();
    CHECK(l2.has_value() && *l2 == "{\"b\":2}");
    CHECK(!buf.takeLine().has_value());
    CHECK(buf.size() == 4);

    // Overflow protection: exceeding maxBytes marks overflowed and drops buffer; clear() resets
    CHECK(!buf.append(std::string(40, 'x')));
    CHECK(buf.overflowed());
    CHECK(buf.size() == 0);
    buf.clear();
    CHECK(!buf.overflowed());
    CHECK(buf.append("ok\n"));
    auto l3 = buf.takeLine();
    CHECK(l3.has_value() && *l3 == "ok");

    // Deadline remaining milliseconds calculation
    CHECK(lp::remainingTimeoutMs(1000, 1250) == 250u);
    CHECK(lp::remainingTimeoutMs(1000, 1000) == 0u);
    CHECK(lp::remainingTimeoutMs(1010, 1000) == 0u);
    ++g_passed;
}

void testOrchestrateDeviceResumeAndActiveWarpRecovery() {
    auto runScenario = [](bool initialHasRetained,
                          bool initialWarp,
                          int32_t initialRemovedReason,
                          bool createHwSucceeds,
                          bool createWarpSucceeds,
                          std::vector<bool> buildResults,
                          rl::HardwareRecoveryBackoff& backoff,
                          uint64_t nowMs,
                          int& dropCalls,
                          int& createHwCalls,
                          int& createWarpCalls,
                          int& buildCalls) {
        bool hasRetained = initialHasRetained;
        bool isWarp = initialWarp;
        bool stashedWarp = false;
        std::size_t buildIdx = 0;
        return rl::orchestrateDeviceResume(
            true,
            backoff,
            nowMs,
            [&]() { return hasRetained; },
            [&]() { return isWarp; },
            [&]() { return initialRemovedReason; },
            [&]() {
                ++dropCalls;
                hasRetained = false;
                isWarp = false;
            },
            [&]() {
                stashedWarp = hasRetained && isWarp;
                hasRetained = false;
                isWarp = false;
            },
            [&]() {
                if (stashedWarp) {
                    hasRetained = true;
                    isWarp = true;
                    stashedWarp = false;
                }
            },
            [&]() { return stashedWarp; },
            [&]() {
                ++createHwCalls;
                if (!createHwSucceeds) return false;
                hasRetained = true;
                isWarp = false;
                return true;
            },
            [&]() {
                ++createWarpCalls;
                if (!createWarpSucceeds) return false;
                hasRetained = true;
                isWarp = true;
                return true;
            },
            [&]() {
                ++buildCalls;
                const bool ok = (buildIdx < buildResults.size()) ? buildResults[buildIdx] : false;
                ++buildIdx;
                return ok;
            });
    };

    // 1. Retained device already removed/reset -> dropped BEFORE buildResources, builds fresh hardware directly
    {
        rl::HardwareRecoveryBackoff backoff;
        int dropCalls = 0, createHwCalls = 0, createWarpCalls = 0, buildCalls = 0;
        const auto res = runScenario(
            true, false, rl::kHrDxgiDeviceRemoved, true, true, {true},
            backoff, 1000, dropCalls, createHwCalls, createWarpCalls, buildCalls);
        CHECK(res.succeeded);
        CHECK(!res.usingWarp);
        CHECK(res.droppedRemovedRetained);
        CHECK(!res.retriedFreshHardware);
        CHECK(!res.fellBackToWarp);
        CHECK(dropCalls == 1 && createHwCalls == 1 && createWarpCalls == 0 && buildCalls == 1);
    }

    // 2. Retained hardware looks OK but buildResources fails -> retries fresh hardware ONCE and stays hardware (no WARP)
    {
        rl::HardwareRecoveryBackoff backoff;
        int dropCalls = 0, createHwCalls = 0, createWarpCalls = 0, buildCalls = 0;
        const auto res = runScenario(
            true, false, rl::kHrOk, true, true, {false, true},
            backoff, 2000, dropCalls, createHwCalls, createWarpCalls, buildCalls);
        CHECK(res.succeeded);
        CHECK(!res.usingWarp);
        CHECK(!res.droppedRemovedRetained);
        CHECK(res.retriedFreshHardware);
        CHECK(!res.fellBackToWarp);
        CHECK(dropCalls == 1 && createHwCalls == 1 && createWarpCalls == 0 && buildCalls == 2);
        CHECK(backoff.consecutiveFallbacks() == 0);
    }

    // 3. Retained hardware fails AND fresh hardware retry fails -> falls back to WARP and records backoff
    {
        rl::HardwareRecoveryBackoff backoff;
        int dropCalls = 0, createHwCalls = 0, createWarpCalls = 0, buildCalls = 0;
        const auto res = runScenario(
            true, false, rl::kHrOk, true, true, {false, false, true},
            backoff, 3000, dropCalls, createHwCalls, createWarpCalls, buildCalls);
        CHECK(res.succeeded);
        CHECK(res.usingWarp);
        CHECK(res.retriedFreshHardware);
        CHECK(res.fellBackToWarp);
        CHECK(createHwCalls == 1 && createWarpCalls == 1 && buildCalls == 3);
        CHECK(backoff.consecutiveFallbacks() == 1);
        CHECK(backoff.inBackoff(3000));
    }

    // 4. Active WARP hardware recovery backoff: 5s -> 10s -> 20s -> 40s -> 60s
    {
        rl::HardwareRecoveryBackoff backoff;
        uint64_t now = 10000;
        // Not using WARP -> never triggers active WARP recovery
        CHECK(!rl::shouldAttemptActiveWarpHardwareRecovery(true, false, backoff, now));
        CHECK(!rl::nextActiveWarpHardwareRecoveryMs(true, false, backoff, now).has_value());
        // Inactive renderer -> never triggers active WARP recovery
        CHECK(!rl::shouldAttemptActiveWarpHardwareRecovery(false, true, backoff, now));
        CHECK(!rl::nextActiveWarpHardwareRecoveryMs(false, true, backoff, now).has_value());

        const uint64_t expectedDelays[] = {5000, 10000, 20000, 40000, 60000, 60000};
        for (uint64_t expectedDelay : expectedDelays) {
            backoff.recordWarpFallback(now);
            const auto nextMs = rl::nextActiveWarpHardwareRecoveryMs(true, true, backoff, now);
            CHECK(nextMs.has_value() && *nextMs == now + expectedDelay);
            CHECK(!rl::shouldAttemptActiveWarpHardwareRecovery(true, true, backoff, now));
            CHECK(!rl::shouldAttemptActiveWarpHardwareRecovery(true, true, backoff, *nextMs - 1));
            CHECK(rl::shouldAttemptActiveWarpHardwareRecovery(true, true, backoff, *nextMs));
            now = *nextMs;
        }
        backoff.recordHardwareSuccess();
        CHECK(backoff.consecutiveFallbacks() == 0);
        CHECK(!rl::nextActiveWarpHardwareRecoveryMs(true, true, backoff, now).has_value());
    }

    // 5. 缺陷 #12：多副屏最早唤醒时间合并渲染退避与 WARP 硬件恢复重试时间点
    {
        struct FakeSecondary {
            rl::RenderRecoveryState recovery{rl::RenderRecoveryState::kDefaultSecondaryBackoffMs};
            std::optional<uint64_t> warpWakeMs;
        };
        std::vector<FakeSecondary> items(2);
        // 初始均无退避且无 WARP 重试 -> nullopt（保持零唤醒）
        auto eval = [&](uint64_t nowMs) {
            return rl::computeEarliestSecondaryWakeMs(
                items,
                nowMs,
                [](const FakeSecondary& s) -> const rl::RenderRecoveryState* { return &s.recovery; },
                [](const FakeSecondary& s) -> std::optional<uint64_t> { return s.warpWakeMs; });
        };
        CHECK(!eval(1000).has_value());

        // 仅 WARP 重试到期时间存在 -> 返回 WARP 时间点
        items[0].warpWakeMs = 6000;
        auto w1 = eval(1000);
        CHECK(w1.has_value() && *w1 == 6000);

        // 同时存在更早的渲染退避时间点 -> 取二者最小值
        items[1].recovery.recordFailure(1000, static_cast<int32_t>(0x887A0005u));
        const uint64_t expectedBackoffMs = items[1].recovery.nextRetryMs();
        CHECK(expectedBackoffMs > 1000 && expectedBackoffMs < 6000);
        auto w2 = eval(1000);
        CHECK(w2.has_value() && *w2 == expectedBackoffMs);

        // WARP 重试时间已过期（<= nowMs） -> 钳制为 nowMs 立即唤醒重试
        items[1].recovery.reset();
        items[0].warpWakeMs = 5000;
        auto w3 = eval(7000);
        CHECK(w3.has_value() && *w3 == 7000);
    }
    ++g_passed;
}

void testIslandFontFamilyResolutionAndSharedHardwareWarpRecovery() {
    using namespace island::render_lifecycle;
    // 1. Issue #2: IslandFontFamily 解析（默认回退链 vs 自定义系统字体）
    {
        const auto jp = resolveIslandFontFamily(L"", L"夜の向こう");
        CHECK(jp.family == L"Noto Sans JP" && !jp.useSystemCollection);

        const auto zh = resolveIslandFontFamily(L"", L"晚风经过海岸");
        CHECK(zh.family == L"Noto Sans SC" && !zh.useSystemCollection);

        const auto en = resolveIslandFontFamily(L"", L"Afterglow - DotIsle");
        CHECK(en.family == L"Google Sans Flex" && !en.useSystemCollection);

        // 恢复默认（写入 "Noto Sans SC" 或 "默认"）时同样回退到默认链
        const auto resetEn = resolveIslandFontFamily(L"Noto Sans SC", L"Hello World");
        CHECK(resetEn.family == L"Google Sans Flex" && !resetEn.useSystemCollection);
        const auto resetJp = resolveIslandFontFamily(L"  默认字体  ", L"あいう");
        CHECK(resetJp.family == L"Noto Sans JP" && !resetJp.useSystemCollection);

        // 自定义系统字体优先使用且走系统字体集合
        const auto custom = resolveIslandFontFamily(L"  Microsoft YaHei  ", L"Hello 晚风");
        CHECK(custom.family == L"Microsoft YaHei" && custom.useSystemCollection);

        // 指定内置非默认字体（Google Sans Flex / Noto Sans JP）走私有字体集合
        const auto bundled = resolveIslandFontFamily(L"Google Sans Flex", L"晚风经过海岸");
        CHECK(bundled.family == L"Google Sans Flex" && !bundled.useSystemCollection);
        CHECK(!resolveIslandFontFamily(L"Space Mono", L"音乐").useSystemCollection);
        CHECK(!resolveIslandFontFamily(L"Doto", L"音乐").useSystemCollection);
    }

    // 2. Issue #6: 副屏从私有 WARP 切回共享硬件设备后，释放残留 WARP 设备、重置退避，连续 60 帧重建次数为 0
    {
        HardwareRecoveryBackoff backoff;
        backoff.recordWarpFallback(1000);
        bool hasRetained = true;
        bool retainedWarp = true;
        bool droppedRetained = false;

        const auto outcome = orchestrateDeviceResume(
            /*ownsDevice=*/false,
            backoff,
            10000,
            [&]() { return hasRetained; },
            [&]() { return retainedWarp; },
            []() { return kHrOk; },
            [&]() { hasRetained = false; retainedWarp = false; droppedRetained = true; },
            []() {},
            []() {},
            []() { return false; },
            []() { return false; },
            []() { return false; },
            []() { return true; },
            /*sharedDeviceIsWarp=*/false);

        CHECK(outcome.succeeded);
        CHECK(!outcome.usingWarp);
        CHECK(droppedRetained);
        CHECK(!hasRetained);
        CHECK(backoff.consecutiveFallbacks() == 0);

        int rebuildsOver60Frames = 0;
        for (int frame = 0; frame < 60; ++frame) {
            const uint64_t nowMs = 10000 + static_cast<uint64_t>(frame) * 16u;
            if (shouldAttemptActiveWarpHardwareRecovery(/*rendererActive=*/true, outcome.usingWarp, backoff, nowMs)) {
                ++rebuildsOver60Frames;
            }
        }
        CHECK(rebuildsOver60Frames == 0);
    }

    // 3. 若共享设备本身仍是 WARP，仍需释放副屏私有残留设备并如实报告 usingWarp = true
    {
        HardwareRecoveryBackoff backoff;
        backoff.recordWarpFallback(2000);
        bool hasRetained = true;
        bool retainedWarp = true;
        const auto outcome = orchestrateDeviceResume(
            /*ownsDevice=*/false,
            backoff,
            20000,
            [&]() { return hasRetained; },
            [&]() { return retainedWarp; },
            []() { return kHrOk; },
            [&]() { hasRetained = false; retainedWarp = false; },
            []() {},
            []() {},
            []() { return false; },
            []() { return false; },
            []() { return false; },
            []() { return true; },
            /*sharedDeviceIsWarp=*/true);
        CHECK(outcome.succeeded);
        CHECK(outcome.usingWarp);
        CHECK(!hasRetained);
        CHECK(backoff.inBackoff(20000));
        CHECK(!shouldAttemptActiveWarpHardwareRecovery(true, outcome.usingWarp, backoff, 20016));
    }
    ++g_passed;
}

} // namespace

int main() {
    testHresultClassificationAndDeviceRemovedReason();
    testWarpFallbackFullChain();
    testCompositionTeardownOrderAndPartialInitRollback();
    testRenderRecoveryBoundedExponentialBackoff();
    testSystemLifecycleEventsPowerSessionRdpDrag();
    testTopologyCacheHotplugImmediateCleanup();
    testHostPresentationGatePreventsBlankFlash();
    testMusicVisibilityTransitions();
    testRuntimeDpiChangeAndInputRegionScaling();
    testModalMenuLifecycleUnwindOnShutdown();
    testLyricsPipeLineBufferAndTimeout();
    testOrchestrateDeviceResumeAndActiveWarpRecovery();
    testIslandFontFamilyResolutionAndSharedHardwareWarpRecovery();
    std::printf("render_lifecycle_test: %d/%d groups PASSED\n", g_passed, g_passed);
    return 0;
}
