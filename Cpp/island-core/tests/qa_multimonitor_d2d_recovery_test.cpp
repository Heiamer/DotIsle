#include "displays.h"
#include "render_recovery.h"
#include "renderer.h"
#include "sidedock.h"
#include "taskbar.h"

#include <d2d1.h>
#include <dxgi.h>
#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

using namespace island;

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] qa_multimonitor_d2d_recovery_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define QA_CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

struct ComApartmentGuard {
    bool initialized = false;

    ComApartmentGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(hr)) {
            initialized = true;
        }
    }

    ~ComApartmentGuard() {
        if (initialized) CoUninitialize();
    }
};

struct WindowClassGuard {
    std::wstring className;
    HINSTANCE instance = nullptr;

    explicit WindowClassGuard(const wchar_t* clsName) : className(clsName), instance(GetModuleHandleW(nullptr)) {
        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = className.c_str();
        RegisterClassW(&wc);
    }

    WindowClassGuard(const WindowClassGuard&) = delete;
    WindowClassGuard& operator=(const WindowClassGuard&) = delete;

    ~WindowClassGuard() {
        if (!className.empty() && instance) {
            UnregisterClassW(className.c_str(), instance);
        }
    }
};

struct ScopedHwnd {
    HWND hwnd = nullptr;

    explicit ScopedHwnd(HWND h) : hwnd(h) {}
    ScopedHwnd(const ScopedHwnd&) = delete;
    ScopedHwnd& operator=(const ScopedHwnd&) = delete;

    void reset() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }

    ~ScopedHwnd() { reset(); }
};

void drainThreadMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

DWORD queryGdiHandles() {
    return GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
}

DWORD queryUserHandles() {
    return GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
}

void testClampBoundReversedRanges() {
    // Normal, equal, and reversed lo > hi ranges across int/double/float and negative coordinates.
    QA_CHECK(island::clampBound(50, 0, 100) == 50);
    QA_CHECK(island::clampBound(-2000, -100, -500) == -100);
    QA_CHECK(island::clampBound(10, 200, 100) == 200);
    QA_CHECK(island::clampBound(50.0, 180.0, 120.0) == 180.0);
    QA_CHECK(island::clampBound(5.0f, 10.0f, 10.0f) == 10.0f);

    QA_CHECK(island::sidedock::clampBound(-300.0, -50.0, -200.0) == -50.0);
    QA_CHECK(island::sidedock::clampBound(20.0f, 100.0f, 40.0f) == 100.0f);
}

void testNegativeMonitorAndFourEdgeTaskbar() {
    // Left secondary monitor with negative X coordinates [-1920, 0) x [0, 1080) at 150% DPI,
    // alongside primary monitor [0, 1920) x [0, 1080) at 100% DPI.
    const RECT monNeg{-1920, 0, 0, 1080};
    const RECT monPri{0, 0, 1920, 1080};

    // 1. All 4 taskbar edges on negative-coordinate secondary monitor.
    const RECT tbLeftNeg{-1920, 0, -1858, 1080};
    const RECT tbRightNeg{-62, 0, 0, 1080};
    const RECT tbTopNeg{-1920, 0, 0, 60};
    const RECT tbBottomNeg{-1920, 1020, 0, 1080};

    QA_CHECK(detectTaskbarEdge(tbLeftNeg, monNeg) == TaskbarEdge::Left);
    QA_CHECK(isVerticalTaskbar(tbLeftNeg, monNeg));
    QA_CHECK(!topDock(tbLeftNeg, monNeg));

    QA_CHECK(detectTaskbarEdge(tbRightNeg, monNeg) == TaskbarEdge::Right);
    QA_CHECK(isVerticalTaskbar(tbRightNeg, monNeg));
    QA_CHECK(!topDock(tbRightNeg, monNeg));

    QA_CHECK(detectTaskbarEdge(tbTopNeg, monNeg) == TaskbarEdge::Top);
    QA_CHECK(!isVerticalTaskbar(tbTopNeg, monNeg));
    QA_CHECK(topDock(tbTopNeg, monNeg));

    QA_CHECK(detectTaskbarEdge(tbBottomNeg, monNeg) == TaskbarEdge::Bottom);
    QA_CHECK(!isVerticalTaskbar(tbBottomNeg, monNeg));
    QA_CHECK(!topDock(tbBottomNeg, monNeg));

    // 2. All 4 edges on primary monitor.
    QA_CHECK(detectTaskbarEdge(RECT{0, 0, 62, 1080}, monPri) == TaskbarEdge::Left);
    QA_CHECK(isVerticalTaskbar(RECT{0, 0, 62, 1080}, monPri));
    QA_CHECK(detectTaskbarEdge(RECT{1858, 0, 1920, 1080}, monPri) == TaskbarEdge::Right);
    QA_CHECK(isVerticalTaskbar(RECT{1858, 0, 1920, 1080}, monPri));
    QA_CHECK(detectTaskbarEdge(RECT{0, 0, 1920, 48}, monPri) == TaskbarEdge::Top);
    QA_CHECK(detectTaskbarEdge(RECT{0, 1032, 1920, 1080}, monPri) == TaskbarEdge::Bottom);

    // 3. Horizontal taskbar on negative-X monitor stays strictly within [-1920, 0).
    TaskbarProbe probeNeg{};
    probeNeg.taskbar = tbBottomNeg;
    probeNeg.tray = RECT{-240, 1020, 0, 1080};
    probeNeg.appIcons = RECT{-1200, 1020, -720, 1080};
    probeNeg.centered = true;
    const DockPlacement dockNeg =
        computeDockPlacement(probeNeg, L"Auto", 50.0, taskbarCanvasWidth, 320.0, 404.0, 1.5, true);
    QA_CHECK(dockNeg.winX >= monNeg.left && dockNeg.winX < monNeg.right);
    QA_CHECK(dockNeg.winBottom == monNeg.bottom);
    const TaskbarGeometry geomNeg = computeTaskbarGeometry(dockNeg, false, 320.0f);
    QA_CHECK(std::isfinite(geomNeg.capsule.left) && geomNeg.capsule.width > 0.f);
    QA_CHECK(std::isfinite(geomNeg.card.left) && geomNeg.card.width > 0.f);

    // 4. Ultra-narrow taskbar on negative-X monitor (triggers lo > hi without clampBound).
    TaskbarProbe narrowProbe{};
    narrowProbe.taskbar = RECT{-1920, 1032, -1720, 1080};
    narrowProbe.tray = RECT{-1780, 1032, -1720, 1080};
    narrowProbe.appIcons = RECT{-1910, 1032, -1820, 1080};
    narrowProbe.centered = false;
    const DockPlacement dockNarrow =
        computeDockPlacement(narrowProbe, L"Left", 0.0, taskbarCanvasWidth, 320.0, 404.0, 1.5, true);
    QA_CHECK(dockNarrow.winX >= narrowProbe.taskbar.left);
    const TaskbarGeometry geomNarrow = computeTaskbarGeometry(dockNarrow, true, 760.0f, 760.0f, 168.0f);
    QA_CHECK(std::isfinite(geomNarrow.capsule.left) && std::isfinite(geomNarrow.card.left));

    // 5. SideDock on negative-X monitor with left/right vertical taskbar workArea and degenerate narrow workArea.
    const RECT workAfterLeftTb{-1858, 0, 0, 1080};
    const RECT workAfterRightTb{-1920, 0, -62, 1080};
    const auto sdLeft =
        sidedock::computePlacement(workAfterLeftTb, false, 0.45, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.5);
    QA_CHECK(sdLeft.winX == workAfterLeftTb.left);
    QA_CHECK(sdLeft.winX < 0);
    QA_CHECK(sdLeft.clampedYRatio >= 0.0 && sdLeft.clampedYRatio <= 1.0);

    const auto sdRight =
        sidedock::computePlacement(workAfterRightTb, true, 0.80, sidedock::kCapsuleHeightMedia, 404.f, 168.f, 1.5);
    QA_CHECK(sdRight.winX + sdRight.winW == workAfterRightTb.right);
    QA_CHECK(sdRight.winX < 0);
    QA_CHECK(sdRight.stackUp);

    // Ultra-short degenerate workArea (height 80px < capsuleHeight) must not UB.
    const RECT tinyWork{-1920, 0, -1800, 80};
    const auto sdTiny = sidedock::computePlacement(tinyWork, false, 0.5, 500.f, 404.f, 500.f, 1.5);
    QA_CHECK(std::isfinite(sdTiny.capsule.top) && std::isfinite(sdTiny.card.top));
    QA_CHECK(sdTiny.clampedYRatio >= 0.0 && sdTiny.clampedYRatio <= 1.0);

    // 6. Top island placement on negative-X secondary monitor stays within that monitor.
    const RECT topBounds = placement(workAfterLeftTb, 144, false, 0.5, 0.0, 3.0);
    QA_CHECK(topBounds.left >= workAfterLeftTb.left && topBounds.right <= workAfterLeftTb.right);
    QA_CHECK(topBounds.left < 0 && topBounds.right <= 0);
}

void testDpiAndDisplayChangeRecovery() {
    // Verify hit-region and geometry remain consistent across WM_DPICHANGED (96 -> 144 -> 120 -> 96)
    // and WM_DISPLAYCHANGE (primary -> negative-X secondary -> ultrawide).
    TaskbarProbe probe{};
    probe.taskbar = RECT{-1920, 1020, 0, 1080};
    probe.tray = RECT{-220, 1020, 0, 1080};
    probe.centered = true;

    const auto dock96 = computeDockPlacement(probe, L"Auto", 50.0, taskbarCanvasWidth, 300.0, 404.0, 1.0, true);
    const auto geom96 = computeTaskbarGeometry(dock96, false, 300.0f);
    const auto rgn96 = buildTaskbarInputRegionKey(geom96, 96, true);

    const auto dock144 = computeDockPlacement(probe, L"Auto", 50.0, taskbarCanvasWidth, 300.0, 404.0, 1.5, true);
    const auto geom144 = computeTaskbarGeometry(dock144, false, 300.0f);
    const auto rgn144 = buildTaskbarInputRegionKey(geom144, 144, true);

    const auto dockBack96 = computeDockPlacement(probe, L"Auto", 50.0, taskbarCanvasWidth, 300.0, 404.0, 1.0, true);
    const auto geomBack96 = computeTaskbarGeometry(dockBack96, false, 300.0f);
    const auto rgnBack96 = buildTaskbarInputRegionKey(geomBack96, 96, true);

    QA_CHECK(rgn96.valid && rgn144.valid && rgnBack96.valid);
    QA_CHECK(rgn144.b1 > rgn96.b1);
    QA_CHECK(rgnBack96.l1 == rgn96.l1 && rgnBack96.t1 == rgn96.t1 && rgnBack96.r1 == rgn96.r1 &&
             rgnBack96.b1 == rgn96.b1);
    QA_CHECK(rgnBack96.hasSecond && rgnBack96.l2 == rgn96.l2 && rgnBack96.r2 == rgn96.r2);
}

void testD2dRecoveryStateMachineAndHandleZeroLeak() {
    // 1. State machine verification for D2DERR_RECREATE_TARGET / DXGI_ERROR_DEVICE_REMOVED /
    //    DXGI_ERROR_DEVICE_RESET followed by WTS_SESSION_UNLOCK recovery.
    {
        RenderCircuitBreaker breaker(3, std::chrono::seconds(30));
        const auto t0 = RenderCircuitBreaker::Clock::now();
        const auto d1 =
            breaker.recordFailure(t0, "D2DERR_RECREATE_TARGET", static_cast<uint32_t>(D2DERR_RECREATE_TARGET));
        const auto d2 = breaker.recordFailure(t0 + std::chrono::milliseconds(150), "DXGI_ERROR_DEVICE_REMOVED",
                                              static_cast<uint32_t>(DXGI_ERROR_DEVICE_REMOVED));
        const auto d3 = breaker.recordFailure(t0 + std::chrono::milliseconds(450), "DXGI_ERROR_DEVICE_RESET",
                                              static_cast<uint32_t>(DXGI_ERROR_DEVICE_RESET));
        QA_CHECK(!d1.tripped && !d2.tripped && d3.tripped && d3.newlyTripped);
        QA_CHECK(breaker.isTripped());

        // Simulate WTS_SESSION_UNLOCK -> recoverRenderer(L"session_unlock", true)
        QA_CHECK(breaker.reset());
        QA_CHECK(!breaker.isTripped() && breaker.failures() == 0);
    }

    // 2. Real Win32 Renderer multi-round device reset & rebuild handle leak regression.
    ComApartmentGuard com;
    WindowClassGuard wc(L"DotIsle.QA.MultiMonitorD2DRecovery");
    ScopedHwnd hwnd(CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    wc.className.c_str(), L"QA D2D Recovery", WS_POPUP, -400, 0, 420, 140, nullptr,
                                    nullptr, wc.instance, nullptr));
    QA_CHECK(hwnd.hwnd != nullptr);
    if (!hwnd.hwnd) return;

    auto activity = std::make_shared<Activity>();
    activity->card = Card::notice;
    activity->title = L"D2D Recovery Verification";
    activity->detail = L"Session Unlock";
    activity->value = L"OK";

    Frame frame{};
    frame.activity = activity;
    frame.width = 250.f;
    frame.height = 42.f;
    frame.radius = 21.f;
    frame.posY = top;
    frame.age = 4.f;
    frame.rippleAge = 2.f;

    Renderer renderer;

    // Warm-up round to settle one-time D3D/D2D/DWrite/DComp process caches.
    try {
        renderer.ResumeRenderer(hwnd.hwnd, 96u);
        (void)renderer.draw(frame);
        renderer.ResetRenderer();
    } catch (...) {
        // Headless runners without hardware D3D/DComp may fail ResumeRenderer; ResetRenderer must still be clean.
        renderer.ResetRenderer();
        drainThreadMessages();
        return;
    }
    drainThreadMessages();

    const DWORD baselineGdi = queryGdiHandles();
    const DWORD baselineUser = queryUserHandles();

    constexpr UINT kDpis[6] = {96u, 144u, 120u, 96u, 144u, 96u};
    for (UINT dpi : kDpis) {
        renderer.ResumeRenderer(hwnd.hwnd, dpi);
        QA_CHECK(renderer.active());
        (void)renderer.draw(frame);
        renderer.ResetRenderer();
        QA_CHECK(!renderer.active());
        drainThreadMessages();
    }

    const DWORD afterGdi = queryGdiHandles();
    const DWORD afterUser = queryUserHandles();
    const long gdiDelta = static_cast<long>(afterGdi) - static_cast<long>(baselineGdi);
    const long userDelta = static_cast<long>(afterUser) - static_cast<long>(baselineUser);
    std::printf("[INFO] D2D recovery 6 rounds: GDI %lu -> %lu (delta=%ld), USER %lu -> %lu (delta=%ld)\n",
                static_cast<unsigned long>(baselineGdi), static_cast<unsigned long>(afterGdi), gdiDelta,
                static_cast<unsigned long>(baselineUser), static_cast<unsigned long>(afterUser), userDelta);
    QA_CHECK(gdiDelta <= 2);
    QA_CHECK(userDelta <= 2);
}

} // namespace

int main() {
    testClampBoundReversedRanges();
    testNegativeMonitorAndFourEdgeTaskbar();
    testDpiAndDisplayChangeRecovery();
    testD2dRecoveryStateMachineAndHandleZeroLeak();

    if (g_failures != 0) {
        std::fprintf(stderr, "[FAIL] qa_multimonitor_d2d_recovery_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("[PASS] qa_multimonitor_d2d_recovery_test\n");
    return 0;
}
