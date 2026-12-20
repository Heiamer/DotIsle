#include "renderer.h"
#include <objbase.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

using namespace island;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        throw std::runtime_error(message);
    }
}

struct ComApartmentGuard {
    bool initialized = false;

    ComApartmentGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(hr)) {
            initialized = true;
        } else if (hr != RPC_E_CHANGED_MODE) {
            expect(false, "CoInitializeEx(COINIT_APARTMENTTHREADED) failed");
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
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            expect(false, "RegisterClassW failed for handle leak test");
        }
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

struct ScopedDc {
    HDC hdc = nullptr;

    explicit ScopedDc(HDC dc) : hdc(dc) {}
    ScopedDc(const ScopedDc&) = delete;
    ScopedDc& operator=(const ScopedDc&) = delete;

    ~ScopedDc() {
        if (hdc) DeleteDC(hdc);
    }
};

struct ScopedGdiObject {
    HGDIOBJ obj = nullptr;

    explicit ScopedGdiObject(HGDIOBJ o) : obj(o) {}
    ScopedGdiObject(const ScopedGdiObject&) = delete;
    ScopedGdiObject& operator=(const ScopedGdiObject&) = delete;

    ~ScopedGdiObject() {
        if (obj) DeleteObject(obj);
    }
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

Frame makeProbeFrame(int roundIndex) {
    auto activity = std::make_shared<Activity>();
    if ((roundIndex % 2) == 0) {
        activity->card = Card::notice;
        activity->title = L"DotIsle Handle Gate";
        activity->detail = L"Round " + std::to_wstring(roundIndex);
        activity->value = L"1024";
    } else {
        activity->card = Card::timer;
        activity->title = L"Focus";
        activity->value = L"12:34";
        activity->running = true;
        activity->progress = 0.5f;
    }
    activity->animation = false;
    activity->musicGlow = false;
    activity->timerGlow = false;
    activity->opacity = 1.f;

    Frame frame;
    frame.activity = activity;
    frame.layoutPreview = true;
    frame.width = (roundIndex % 2) == 0 ? 400.f : 260.f;
    frame.height = (roundIndex % 2) == 0 ? 92.f : 42.f;
    frame.radius = (roundIndex % 2) == 0 ? 28.f : 21.f;
    frame.posY = top;
    frame.age = 0.f;
    frame.rippleAge = 2.f;
    return frame;
}

void runSingleCycle(Renderer& renderer, const WindowClassGuard& wc, int roundIndex, DWORD& gdiPeak, DWORD& userPeak) {
    constexpr std::array<UINT, 3> kDpis{96u, 144u, 192u};
    const UINT dpi = kDpis[static_cast<size_t>(roundIndex % 3)];
    const Frame frame = makeProbeFrame(roundIndex);

    ScopedHwnd window(CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                      wc.className.c_str(), L"DotIsle Handle Leak Probe", WS_POPUP, 0, 0,
                                      static_cast<int>(canvasWidth), static_cast<int>(canvasHeight), nullptr, nullptr,
                                      wc.instance, nullptr));
    expect(window.hwnd != nullptr, "CreateWindowExW failed in handle leak cycle " + std::to_string(roundIndex));

    // Exercise D2D/WARP DPI initialization, offscreen preview readback, and swap-chain paint.
    renderer.ResumeRenderer(window.hwnd, dpi);
    expect(renderer.active(), "ResumeRenderer failed in handle leak cycle " + std::to_string(roundIndex));

    const std::wstring previewPng = renderer.preview(frame, std::nullopt);
    expect(!previewPng.empty(), "Renderer::preview returned empty output in cycle " + std::to_string(roundIndex));
    (void)renderer.draw(frame);

    // Exercise GDI DC / Font / Bitmap creation and RAII cleanup scaled to current DPI.
    {
        ScopedDc memDc(CreateCompatibleDC(nullptr));
        expect(memDc.hdc != nullptr, "CreateCompatibleDC failed");

        const int fontHeight = -MulDiv(12, static_cast<int>(dpi), 72);
        ScopedGdiObject font(CreateFontW(fontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                         DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI"));
        expect(font.obj != nullptr, "CreateFontW failed");

        ScopedGdiObject bmp(CreateCompatibleBitmap(memDc.hdc, 64, 32));
        expect(bmp.obj != nullptr, "CreateCompatibleBitmap failed");

        HGDIOBJ oldFont = SelectObject(memDc.hdc, font.obj);
        HGDIOBJ oldBmp = SelectObject(memDc.hdc, bmp.obj);
        TEXTMETRICW tm{};
        expect(GetTextMetricsW(memDc.hdc, &tm) != FALSE, "GetTextMetricsW failed");

        // Sample live peak handle counts while window + GDI objects are active.
        gdiPeak = std::max(gdiPeak, queryGdiHandles());
        userPeak = std::max(userPeak, queryUserHandles());

        SelectObject(memDc.hdc, oldBmp);
        SelectObject(memDc.hdc, oldFont);
    }

    // Release per-surface D2D/DirectComposition resources before destroying HWND.
    renderer.PauseRenderer();
    renderer.SuspendRenderer();
    window.reset();
    drainThreadMessages();

    gdiPeak = std::max(gdiPeak, queryGdiHandles());
    userPeak = std::max(userPeak, queryUserHandles());
}

void runHandleLeakGate() {
    constexpr int kWarmupRounds = 5;
    constexpr int kMeasureRounds = 50;
    constexpr int64_t kMaxAllowedDelta = 2;

    WindowClassGuard wc(L"DotIsle.Test.Win32HandleLeak");
    Renderer renderer;

    // Warmup rounds settle one-time DWrite / D2D / WIC / User32 caches.
    DWORD warmupGdiPeak = 0;
    DWORD warmupUserPeak = 0;
    for (int i = 0; i < kWarmupRounds; ++i) {
        runSingleCycle(renderer, wc, i, warmupGdiPeak, warmupUserPeak);
    }
    drainThreadMessages();

    const DWORD gdiBaseline = queryGdiHandles();
    const DWORD userBaseline = queryUserHandles();
    DWORD gdiPeak = gdiBaseline;
    DWORD userPeak = userBaseline;

    for (int i = 0; i < kMeasureRounds; ++i) {
        runSingleCycle(renderer, wc, kWarmupRounds + i, gdiPeak, userPeak);
    }

    renderer.SuspendRenderer();
    drainThreadMessages();

    const DWORD gdiFinal = queryGdiHandles();
    const DWORD userFinal = queryUserHandles();
    const int64_t gdiDelta = static_cast<int64_t>(gdiFinal) - static_cast<int64_t>(gdiBaseline);
    const int64_t userDelta = static_cast<int64_t>(userFinal) - static_cast<int64_t>(userBaseline);

    std::cout << "[METRIC] win32_handle_leak warmup=" << kWarmupRounds << " rounds=" << kMeasureRounds << "\n";
    std::cout << "[METRIC] GDI  baseline=" << gdiBaseline << " peak=" << gdiPeak << " final=" << gdiFinal
              << " delta=" << gdiDelta << " (limit<=" << kMaxAllowedDelta << ")\n";
    std::cout << "[METRIC] USER baseline=" << userBaseline << " peak=" << userPeak << " final=" << userFinal
              << " delta=" << userDelta << " (limit<=" << kMaxAllowedDelta << ")\n";

    expect(gdiPeak > gdiBaseline, "GDI peak must exceed baseline during active resource creation");
    expect(userPeak > userBaseline, "USER peak must exceed baseline during active HWND creation");
    expect(gdiDelta <= kMaxAllowedDelta,
           "GDI handle leak detected: delta=" + std::to_string(gdiDelta) + " > " + std::to_string(kMaxAllowedDelta));
    expect(userDelta <= kMaxAllowedDelta, "User32 handle leak detected: delta=" + std::to_string(userDelta) + " > " +
                                              std::to_string(kMaxAllowedDelta));
}

} // namespace

int main() {
    try {
        ComApartmentGuard com;
        runHandleLeakGate();
        std::cout << "[PASS] win32_handle_leak_test\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FAIL] win32_handle_leak_test exception: " << ex.what() << "\n";
        return 1;
    } catch (HRESULT hr) {
        std::cerr << "[FAIL] win32_handle_leak_test HRESULT: 0x" << std::hex << static_cast<unsigned long>(hr)
                  << std::dec << "\n";
        return 1;
    } catch (...) {
        std::cerr << "[FAIL] win32_handle_leak_test unknown exception\n";
        return 1;
    }
}
