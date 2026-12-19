#include "render_recovery.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

using Clock = island::RenderCircuitBreaker::Clock;
namespace fs = std::filesystem;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void testExponentialBackoffAndCircuitBreakerTrip() {
    island::RenderCircuitBreaker breaker;
    const auto t0 = Clock::now();

    const std::array<long long, 5> expectedMs{100, 250, 500, 1000, 2000};
    for (std::size_t i = 0; i < expectedMs.size(); ++i) {
        const auto d = breaker.recordFailure(t0 + std::chrono::seconds(static_cast<long long>(i)),
                                             "HRESULT 0x887A0005", 0x887A0005u);
        expect(!d.tripped, "breaker should not trip before threshold");
        expect(!d.newlyTripped, "newlyTripped should be false before threshold");
        expect(d.failures == static_cast<unsigned>(i + 1), "failure count mismatch");
        expect(d.retryDelay.count() == expectedMs[i], "backoff delay mismatch");
        expect(!breaker.isTripped(), "breaker isTripped should be false");
    }

    // 6th consecutive failure trips the breaker and disarms retries.
    const auto tripped = breaker.recordFailure(t0 + std::chrono::seconds(6),
                                               "HRESULT 0x887A0005", 0x887A0005u);
    expect(tripped.tripped, "6th failure must trip breaker");
    expect(tripped.newlyTripped, "6th failure must mark newlyTripped");
    expect(tripped.retryDelay.count() == 0, "tripped breaker must disarm retry delay");
    expect(breaker.isTripped(), "breaker must report tripped");
    expect(breaker.nextRetryAt() == Clock::time_point{}, "tripped breaker must clear nextRetryAt");

    // Subsequent failure while tripped should not re-emit newlyTripped.
    const auto again = breaker.recordFailure(t0 + std::chrono::seconds(7), "HRESULT 0x887A0005", 0x887A0005u);
    expect(again.tripped, "breaker must remain tripped");
    expect(!again.newlyTripped, "already tripped breaker must not mark newlyTripped again");
}

void testStabilityWindowAndTransientRecovery() {
    island::RenderCircuitBreaker breaker(6, std::chrono::seconds(30));
    const auto t0 = Clock::now();

    // Transient D3D device reset: 1 failure then healthy rendering.
    const auto d1 = breaker.recordFailure(t0, "HRESULT 0x887A0005", 0x887A0005u);
    expect(!d1.tripped && d1.retryDelay.count() == 100, "first failure should retry in 100ms");

    // Brief 0.3s healthy period does NOT reset the failure counter.
    expect(!breaker.recordSuccess(t0 + std::chrono::milliseconds(150)), "first success starts stability window");
    expect(!breaker.recordSuccess(t0 + std::chrono::milliseconds(450)), "300ms uptime must not reset failures");
    expect(breaker.failures() == 1, "failures should stay at 1 before stability window");

    // Crash again after 0.3s -> failure count increments to 2.
    const auto d2 = breaker.recordFailure(t0 + std::chrono::milliseconds(500), "HRESULT 0x887A0005", 0x887A0005u);
    expect(d2.failures == 2 && d2.retryDelay.count() == 250, "second rapid failure should advance backoff to 250ms");

    // Now stay healthy for >= 30s -> resets failure counter to 0.
    expect(!breaker.recordSuccess(t0 + std::chrono::seconds(1)), "stability window begins at 1s");
    expect(!breaker.recordSuccess(t0 + std::chrono::seconds(30)), "29s elapsed is below 30s stability window");
    expect(breaker.recordSuccess(t0 + std::chrono::seconds(31)), "30s healthy uptime must reset failure counter");
    expect(breaker.failures() == 0, "failures should be 0 after stability reset");
    expect(breaker.lastError().empty(), "lastError should clear after stability reset");
}

void testManualAndSystemReset() {
    island::RenderCircuitBreaker breaker(3, std::chrono::seconds(30));
    const auto t0 = Clock::now();

    breaker.recordFailure(t0, "err1");
    breaker.recordFailure(t0, "err2");
    breaker.recordFailure(t0, "err3");
    expect(breaker.isTripped(), "breaker should be tripped at 3 failures");

    // Resetting (WM_DISPLAYCHANGE / WM_DPICHANGED / PBT_APMRESUMEAUTOMATIC / manual retry) restores healthy state.
    expect(breaker.reset(), "reset should return true when previously tripped");
    expect(!breaker.isTripped(), "breaker should no longer be tripped after reset");
    expect(breaker.failures() == 0, "failures should be 0 after reset");
    expect(!breaker.reset(), "second reset on clean breaker should return false");
}

void testRotatingRenderLogPreservesAndCapsSize() {
    const fs::path tempDir = fs::temp_directory_path() / "dotisle_render_recovery_test";
    std::error_code ec;
    fs::remove_all(tempDir, ec);

    const fs::path logPath = tempDir / "logs" / "island-render.log";
    // Small 128-byte cap with 2 backups to exercise rotation deterministically.
    island::RotatingRenderLog logger(logPath, 128, 2);

    expect(logger.append("first crash HRESULT 0x887A0005"), "first append should succeed");
    expect(logger.append("second crash HRESULT 0x887A0006"), "second append should succeed");
    expect(logger.append("third crash HRESULT 0x887A0007 payload padding 1234567890"), "third append should succeed");
    expect(logger.append("fourth crash HRESULT 0x887A0008 payload padding 1234567890"), "fourth append should trigger rotation");

    expect(fs::exists(logPath), "active render log should exist");
    fs::path backup1 = logPath;
    backup1 += ".1";
    expect(fs::exists(backup1), "rotated .1 backup should preserve prior crash trace");

    const std::string combined = readFile(backup1) + readFile(logPath);
    expect(combined.find("HRESULT 0x887A0008") != std::string::npos, "latest error should be persisted");
    expect(fs::file_size(logPath) <= 128, "active log should stay within configured byte cap");

    // Empty path must fail gracefully without throwing.
    island::RotatingRenderLog emptyLogger;
    expect(!emptyLogger.append("ignored"), "empty path should return false without throwing");

    fs::remove_all(tempDir, ec);
}

} // namespace

int main() {
    testExponentialBackoffAndCircuitBreakerTrip();
    testStabilityWindowAndTransientRecovery();
    testManualAndSystemReset();
    testRotatingRenderLogPreservesAndCapsSize();
    std::cout << "[PASS] render_recovery_test\n";
    return 0;
}
