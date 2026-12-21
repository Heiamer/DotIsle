#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace island {

struct RenderFailureDecision {
    bool tripped = false;
    bool newlyTripped = false;
    std::chrono::milliseconds retryDelay{0};
    unsigned failures = 0;
};

// Bounded exponential backoff and circuit breaker for the island render loop.
// Transient single-frame D3D/DXGI resets recover automatically; sustained
// consecutive failures without reaching the stability window trip the breaker
// and pause rendering until a system recovery event or manual retry resets it.
class RenderCircuitBreaker {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr unsigned kDefaultThreshold = 6;
    static constexpr std::chrono::seconds kDefaultStabilityWindow{30};
    static constexpr std::array<std::chrono::milliseconds, 6> kBackoffSchedule{
        std::chrono::milliseconds(100),  std::chrono::milliseconds(250),  std::chrono::milliseconds(500),
        std::chrono::milliseconds(1000), std::chrono::milliseconds(2000), std::chrono::milliseconds(4000),
    };

    explicit RenderCircuitBreaker(unsigned threshold = kDefaultThreshold,
                                  std::chrono::milliseconds stabilityWindow = kDefaultStabilityWindow) noexcept
        : threshold_(std::max(1u, threshold)), stabilityWindow_(stabilityWindow) {}

    RenderFailureDecision recordFailure(Clock::time_point now, std::string_view detail, std::uint32_t hresult = 0) {
        healthySince_.reset();
        const bool wasTripped = tripped_;
        ++failures_;
        lastError_.assign(detail);
        lastHResult_ = hresult;

        RenderFailureDecision decision{};
        decision.failures = failures_;
        if (failures_ >= threshold_) {
            tripped_ = true;
            nextRetryAt_ = Clock::time_point{};
            decision.tripped = true;
            decision.newlyTripped = !wasTripped;
            decision.retryDelay = std::chrono::milliseconds(0);
            return decision;
        }

        const std::size_t idx = std::min<std::size_t>(failures_ - 1, kBackoffSchedule.size() - 1);
        decision.retryDelay = kBackoffSchedule[idx];
        nextRetryAt_ = now + decision.retryDelay;
        return decision;
    }

    // Returns true if the failure counter was reset after remaining healthy
    // across the full stability window.
    bool recordSuccess(Clock::time_point now) noexcept {
        if (tripped_ || failures_ == 0) {
            return false;
        }
        if (!healthySince_.has_value()) {
            healthySince_ = now;
            return false;
        }
        if (now - *healthySince_ >= stabilityWindow_) {
            failures_ = 0;
            healthySince_.reset();
            nextRetryAt_ = Clock::time_point{};
            lastError_.clear();
            lastHResult_ = 0;
            return true;
        }
        return false;
    }

    // Resets the circuit breaker (manual retry, tray retry, or display/power recovery).
    // Returns true if the breaker was previously tripped or had recorded failures.
    bool reset() noexcept {
        const bool hadFault = tripped_ || failures_ > 0;
        failures_ = 0;
        tripped_ = false;
        healthySince_.reset();
        nextRetryAt_ = Clock::time_point{};
        lastError_.clear();
        lastHResult_ = 0;
        return hadFault;
    }

    bool isTripped() const noexcept { return tripped_; }
    unsigned failures() const noexcept { return failures_; }
    Clock::time_point nextRetryAt() const noexcept { return nextRetryAt_; }
    const std::string& lastError() const noexcept { return lastError_; }
    std::uint32_t lastHResult() const noexcept { return lastHResult_; }

private:
    unsigned threshold_;
    std::chrono::milliseconds stabilityWindow_;
    unsigned failures_ = 0;
    bool tripped_ = false;
    std::optional<Clock::time_point> healthySince_;
    Clock::time_point nextRetryAt_{};
    std::string lastError_;
    std::uint32_t lastHResult_ = 0;
};

// Best-effort, size-bounded rotating file logger for native render diagnostics.
// All filesystem errors are swallowed so disk-full or locked-file conditions
// never throw or block the render loop.
class RotatingRenderLog {
public:
    static constexpr std::uintmax_t kDefaultMaxBytes = 1024u * 1024u; // 1 MiB
    static constexpr unsigned kDefaultMaxBackups = 3;

    explicit RotatingRenderLog(std::filesystem::path filePath = {}, std::uintmax_t maxBytes = kDefaultMaxBytes,
                               unsigned maxBackups = kDefaultMaxBackups) noexcept
        : path_(std::move(filePath)), maxBytes_(maxBytes > 0 ? maxBytes : kDefaultMaxBytes), maxBackups_(maxBackups) {}

    void setPath(std::filesystem::path filePath) noexcept { path_ = std::move(filePath); }

    const std::filesystem::path& path() const noexcept { return path_; }

    bool append(std::string_view message) const noexcept {
        if (path_.empty() || message.empty()) {
            return false;
        }
        try {
            std::error_code ec;
            const auto parent = path_.parent_path();
            if (!parent.empty()) {
                std::filesystem::create_directories(parent, ec);
                if (ec) return false;
            }

            const std::string line = formatTimestamp() + " " + std::string(message) + "\n";

            std::error_code sizeEc;
            const auto existingSize =
                std::filesystem::exists(path_, sizeEc) && !sizeEc ? std::filesystem::file_size(path_, sizeEc) : 0;
            if (!sizeEc && existingSize > 0 && existingSize + line.size() > maxBytes_) {
                rotateLocked();
            }

            std::ofstream out(path_, std::ios::out | std::ios::app | std::ios::binary);
            if (!out.is_open()) {
                return false;
            }
            out.write(line.data(), static_cast<std::streamsize>(line.size()));
            out.flush();
            return static_cast<bool>(out);
        } catch (...) {
            return false;
        }
    }

private:
    static std::string formatTimestamp() {
        const auto now = std::chrono::system_clock::now();
        const std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tmBuf{};
#ifdef _WIN32
        localtime_s(&tmBuf, &tt);
#else
        localtime_r(&tt, &tmBuf);
#endif
        char buf[32]{};
        if (std::strftime(buf, sizeof(buf), "[%Y-%m-%d %H:%M:%S]", &tmBuf) == 0) {
            return "[0000-00-00 00:00:00]";
        }
        return std::string(buf);
    }

    void rotateLocked() const noexcept {
        std::error_code ec;
        if (maxBackups_ == 0) {
            std::filesystem::remove(path_, ec);
            return;
        }
        auto backupPath = [&](unsigned index) {
            auto p = path_;
            p += "." + std::to_string(index);
            return p;
        };
        std::filesystem::remove(backupPath(maxBackups_), ec);
        for (unsigned i = maxBackups_; i > 1; --i) {
            const auto src = backupPath(i - 1);
            const auto dst = backupPath(i);
            ec.clear();
            if (std::filesystem::exists(src, ec) && !ec) {
                std::filesystem::remove(dst, ec);
                ec.clear();
                std::filesystem::rename(src, dst, ec);
            }
        }
        ec.clear();
        if (std::filesystem::exists(path_, ec) && !ec) {
            const auto dst = backupPath(1);
            std::filesystem::remove(dst, ec);
            ec.clear();
            std::filesystem::rename(path_, dst, ec);
        }
    }

    std::filesystem::path path_;
    std::uintmax_t maxBytes_;
    unsigned maxBackups_;
};

// Pure-C++ policy helpers for end-to-end WARP retry, power/session recovery,
// secondary monitor backoff gating, and docked surface circuit-breaker recovery.

inline constexpr std::uint32_t kPbtApmSuspend = 0x0004u;
inline constexpr std::uint32_t kPbtApmResumeSuspend = 0x0007u;
inline constexpr std::uint32_t kPbtApmResumeAutomatic = 0x0012u;

inline constexpr std::uint32_t kWtsConsoleConnect = 0x1u;
inline constexpr std::uint32_t kWtsConsoleDisconnect = 0x2u;
inline constexpr std::uint32_t kWtsRemoteConnect = 0x3u;
inline constexpr std::uint32_t kWtsRemoteDisconnect = 0x4u;
inline constexpr std::uint32_t kWtsSessionLock = 0x7u;
inline constexpr std::uint32_t kWtsSessionUnlock = 0x8u;

enum class PowerBroadcastAction {
    Ignore,
    Suspend,
    Resume,
};

enum class WtsSessionAction {
    Ignore,
    Lock,
    Unlock,
    Disconnect,
    Connect,
};

[[nodiscard]] constexpr bool shouldRetryWarpFallback(bool ownsDevice, bool alreadyWarp) noexcept {
    return ownsDevice && !alreadyWarp;
}

[[nodiscard]] constexpr bool shouldTriggerForcedRecovery(bool forceReset, bool hadFault, bool wasTripped) noexcept {
    return forceReset || hadFault || wasTripped;
}

[[nodiscard]] constexpr PowerBroadcastAction classifyPowerBroadcast(std::uint32_t wparam) noexcept {
    if (wparam == kPbtApmSuspend) return PowerBroadcastAction::Suspend;
    if (wparam == kPbtApmResumeAutomatic || wparam == kPbtApmResumeSuspend) return PowerBroadcastAction::Resume;
    return PowerBroadcastAction::Ignore;
}

[[nodiscard]] constexpr WtsSessionAction classifyWtsSessionChange(std::uint32_t wparam) noexcept {
    switch (wparam) {
    case kWtsSessionLock:
        return WtsSessionAction::Lock;
    case kWtsSessionUnlock:
        return WtsSessionAction::Unlock;
    case kWtsConsoleDisconnect:
    case kWtsRemoteDisconnect:
        return WtsSessionAction::Disconnect;
    case kWtsConsoleConnect:
    case kWtsRemoteConnect:
        return WtsSessionAction::Connect;
    default:
        return WtsSessionAction::Ignore;
    }
}

[[nodiscard]] constexpr bool shouldSuspendSecondaryIslands(bool secondarySuspended, bool mainRetryBackoffActive,
                                                           bool mainRendererActive,
                                                           bool primaryFullscreenSuspended = false) noexcept {
    if (secondarySuspended || mainRetryBackoffActive) return true;
    if (!mainRendererActive && !primaryFullscreenSuspended) return true;
    return false;
}

[[nodiscard]] inline bool canAttemptDockedRender(const RenderCircuitBreaker& breaker,
                                                 RenderCircuitBreaker::Clock::time_point renderRetry,
                                                 RenderCircuitBreaker::Clock::time_point now) noexcept {
    return !breaker.isTripped() && now >= renderRetry;
}

[[nodiscard]] inline bool hasPendingDockedRetry(const RenderCircuitBreaker& breaker,
                                                RenderCircuitBreaker::Clock::time_point renderRetry,
                                                RenderCircuitBreaker::Clock::time_point now) noexcept {
    return !breaker.isTripped() && renderRetry > now;
}

[[nodiscard]] constexpr bool needsDockedSwapchainRebuild(std::uint32_t currentDpi, std::uint32_t targetDpi,
                                                         bool dpiRebuildPending, bool rendererActive) noexcept {
    return currentDpi != targetDpi || dpiRebuildPending || !rendererActive;
}

[[nodiscard]] inline RenderFailureDecision
recordDockedRenderFailure(RenderCircuitBreaker& breaker, RenderCircuitBreaker::Clock::time_point& renderRetry,
                          RenderCircuitBreaker::Clock::time_point failNow, std::string_view detail,
                          std::uint32_t hresult = 0) {
    const auto decision = breaker.recordFailure(failNow, detail, hresult);
    renderRetry = decision.tripped ? RenderCircuitBreaker::Clock::time_point{} : (failNow + decision.retryDelay);
    return decision;
}

} // namespace island
