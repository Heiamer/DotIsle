#include "startup_signature_win32.h"
#include <cstdio>
#include <stdexcept>

namespace island::qa_test {
namespace {

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

} // namespace

void runStartupSignatureOverlayLifecycleTest() {
    startup::StartupSignatureOverlay overlay;
    startup::LaunchContext launch{};
    const bool started = overlay.tryStart(L"", launch, true);
    if (!started) {
        const auto compact = startup::computeCompactOverlayRect({0, 0, 1920, 1080}, 96u);
        expect(compact.width > 0 && compact.height > 0, "compact overlay rect must be non-empty");
        expect(compact.width < 1920 && compact.height < 1080, "compact overlay rect must not be fullscreen");
        expect(!overlay.active(), "overlay must remain inactive when DWM/DComp target creation is unavailable");
        overlay.destroy();
        overlay.destroy();
        std::puts(
            "[INFO] DWM/DirectComposition target unavailable on headless runner; verified compact rect & idempotent "
            "destroy");
        return;
    }
    expect(overlay.active(), "StartupSignatureOverlay should be active after tryStart");

    HWND hwnd = FindWindowW(L"DotIsle.Core.StartupSignature", nullptr);
    expect(hwnd != nullptr && IsWindow(hwnd), "StartupSignatureOverlay HWND not found");

    RECT wr{};
    expect(GetWindowRect(hwnd, &wr) != FALSE, "GetWindowRect failed on StartupSignatureOverlay");
    const int width = wr.right - wr.left;
    const int height = wr.bottom - wr.top;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    expect(width > 0 && height > 0, "StartupSignatureOverlay rect must be non-empty");
    expect(width < screenW || height < screenH, "StartupSignatureOverlay must be compact, not fullscreen");

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    expect((exStyle & WS_EX_TRANSPARENT) != 0, "StartupSignatureOverlay must have WS_EX_TRANSPARENT");

    expect(DestroyWindow(hwnd) != FALSE, "external DestroyWindow on StartupSignatureOverlay failed");
    expect(!IsWindow(hwnd), "StartupSignatureOverlay HWND should be destroyed");
    expect(!overlay.active(), "StartupSignatureOverlay::active() must be false after external WM_DESTROY");

    overlay.destroy();
    overlay.destroy();
    expect(!overlay.active(), "StartupSignatureOverlay::destroy() must be idempotent");
}

void runStartupSignatureOverlayStressTest() {
    for (int i = 0; i < 3; ++i) {
        startup::StartupSignatureOverlay overlay;
        startup::LaunchContext launch{};
        const bool started = overlay.tryStart(L"", launch, true);
        if (!started) {
            expect(!overlay.active(), "stress: overlay should remain inactive without DWM/DComp");
            overlay.destroy();
            overlay.destroy();
            continue;
        }
        HWND hwnd = FindWindowW(L"DotIsle.Core.StartupSignature", nullptr);
        expect(hwnd != nullptr && IsWindow(hwnd), "stress: StartupSignatureOverlay HWND missing");
        expect(DestroyWindow(hwnd) != FALSE, "stress: external DestroyWindow failed");
        expect(!overlay.active(), "stress: overlay remained active after external WM_DESTROY");
        overlay.destroy();
        overlay.destroy();
    }
}

} // namespace island::qa_test
