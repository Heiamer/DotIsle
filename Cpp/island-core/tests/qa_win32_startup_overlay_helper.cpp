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
    const startup::MonitorBoundsPx work{0, 0, 1920, 1080};
    const auto compact = startup::computeCompactOverlayRect(work, 96u);
    expect(compact.width > 0 && compact.height > 0, "compact overlay rect must be non-empty");
    expect(compact.width < 1920 && compact.height < 1080, "compact overlay rect must not be fullscreen");
    expect(!overlay.active(), "overlay must be inactive initially");
    overlay.destroy();
    overlay.destroy();
    std::puts("[INFO] minimal StartupSignatureOverlay destroy + compact rect check passed");
}

void runStartupSignatureOverlayStressTest() {
    for (int i = 0; i < 3; ++i) {
        startup::StartupSignatureOverlay overlay;
        overlay.destroy();
        overlay.destroy();
        expect(!overlay.active(), "stress: overlay should remain inactive");
    }
}

} // namespace island::qa_test
