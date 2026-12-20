#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>

namespace island {

/// Media idle polling and fallback probe policy constants.
inline constexpr uint64_t kMediaPlayingPollMs = 90;
inline constexpr uint64_t kMediaPausedSessionPollMs = 600;
inline constexpr uint64_t kMediaFailedPollMs = 2000;
inline constexpr std::array<uint64_t, 4> kMediaIdleBackoffStepsMs = {600, 1500, 3000, 5000};

inline constexpr uint64_t kNeteaseCdpActiveProbeMs = 350;
inline constexpr uint64_t kNeteaseCdpDetectedProbeMs = 1000;
inline constexpr uint64_t kNeteaseCdpIdleBackoffProbeMs = 5000;

inline constexpr uint64_t kNeteaseNativeIdleProbeMs = 150;
inline constexpr uint64_t kNeteaseNativeActiveProbeMs = 120;
inline constexpr uint64_t kNeteaseNativeCooldownMaxPollMs = 5000;
inline constexpr std::array<uint64_t, 4> kNeteaseNativeTransientBackoffMs = {2000, 4000, 8000, 30000};

/// Adaptive idle poll delay tracker for Media::poll.
/// Backs off 600ms -> 1500ms -> 3000ms -> 5000ms when no media session is active,
/// and resets immediately on active playback or queued commands.
class MediaIdleBackoff {
public:
    void reset() noexcept { idleStep_ = 0; }

    [[nodiscard]] size_t currentStep() const noexcept { return idleStep_; }

    [[nodiscard]] std::chrono::milliseconds computeDelay(bool failed, bool seekSent, bool playing,
                                                         bool hasActiveSession, bool hasQueuedCommand) noexcept {
        if (failed) {
            idleStep_ = 0;
            return std::chrono::milliseconds(kMediaFailedPollMs);
        }
        if (seekSent) {
            idleStep_ = 0;
            return std::chrono::milliseconds(0);
        }
        if (playing || hasQueuedCommand) {
            idleStep_ = 0;
            return std::chrono::milliseconds(kMediaPlayingPollMs);
        }
        if (hasActiveSession) {
            idleStep_ = 0;
            return std::chrono::milliseconds(kMediaPausedSessionPollMs);
        }
        const size_t idx = std::min(idleStep_, kMediaIdleBackoffStepsMs.size() - 1);
        const uint64_t delayMs = kMediaIdleBackoffStepsMs[idx];
        if (idleStep_ + 1 < kMediaIdleBackoffStepsMs.size()) {
            ++idleStep_;
        }
        return std::chrono::milliseconds(delayMs);
    }

private:
    size_t idleStep_ = 0;
};

/// Returns the CDP probe interval in milliseconds based on active CDP state and NetEase window presence.
[[nodiscard]] constexpr uint64_t nextNeteaseCdpProbeIntervalMs(bool hasActiveCdpPid,
                                                               bool neteaseWindowDetected) noexcept {
    if (hasActiveCdpPid) return kNeteaseCdpActiveProbeMs;
    return neteaseWindowDetected ? kNeteaseCdpDetectedProbeMs : kNeteaseCdpIdleBackoffProbeMs;
}

/// Classification for NetEase native attach failures.
enum class NeteaseNativeFailureKind : uint8_t {
    Transient = 0, // Temporary process/module/file read failure -> exponential backoff 2s->4s->8s->30s
    Permanent = 1, // OpenProcess denied, PE parse mismatch, RTTI discovery failure -> suppress until PID/DLL changes
};

/// Signature uniquely identifying a NetEase process + cloudmusic.dll revision.
struct NeteaseDllSignature {
    uint32_t pid = 0;
    std::wstring dllPath;
    uint64_t fileSize = 0;
    int64_t lastWriteTimeTicks = 0;

    bool operator==(const NeteaseDllSignature&) const = default;
};

/// Per-PID negative cache and transient exponential backoff for NetEase native PE/RTTI attach.
class NeteaseNativeNegativeCache {
public:
    static constexpr size_t kMaxEntries = 32;

    [[nodiscard]] bool shouldSuppress(const NeteaseDllSignature& sig, uint64_t nowMs,
                                      std::string* cachedError = nullptr) const {
        const auto it = entries_.find(sig.pid);
        if (it == entries_.end()) return false;
        const Entry& e = it->second;
        if (e.signature != sig) return false;
        if (e.kind == NeteaseNativeFailureKind::Permanent) {
            if (cachedError) *cachedError = e.lastError;
            return true;
        }
        if (nowMs < e.retryAfterMs) {
            if (cachedError) *cachedError = e.lastError;
            return true;
        }
        return false;
    }

    void recordFailure(const NeteaseDllSignature& sig, NeteaseNativeFailureKind kind, uint64_t nowMs,
                       std::string error = {}) {
        if (entries_.size() >= kMaxEntries && !entries_.contains(sig.pid)) {
            evictOldest();
        }
        auto& e = entries_[sig.pid];
        if (kind == NeteaseNativeFailureKind::Permanent) {
            e.signature = sig;
            e.kind = NeteaseNativeFailureKind::Permanent;
            e.transientAttempts = 0;
            e.retryAfterMs = (std::numeric_limits<uint64_t>::max)();
            e.updatedMs = nowMs;
            e.lastError = std::move(error);
            return;
        }

        uint32_t attempts = 1;
        if (e.signature == sig && e.kind == NeteaseNativeFailureKind::Transient) {
            attempts = e.transientAttempts + 1;
        }
        const size_t stepIdx = std::min<size_t>(attempts > 0 ? static_cast<size_t>(attempts - 1) : 0,
                                                kNeteaseNativeTransientBackoffMs.size() - 1);
        const uint64_t backoffMs = kNeteaseNativeTransientBackoffMs[stepIdx];
        e.signature = sig;
        e.kind = NeteaseNativeFailureKind::Transient;
        e.transientAttempts = attempts;
        e.retryAfterMs = (nowMs <= (std::numeric_limits<uint64_t>::max)() - backoffMs)
                             ? (nowMs + backoffMs)
                             : (std::numeric_limits<uint64_t>::max)();
        e.updatedMs = nowMs;
        e.lastError = std::move(error);
    }

    void recordSuccess(uint32_t pid) { entries_.erase(pid); }

    void invalidatePid(uint32_t pid) { entries_.erase(pid); }

    void clear() { entries_.clear(); }

    [[nodiscard]] size_t size() const noexcept { return entries_.size(); }

    [[nodiscard]] uint64_t cooldownUntilMs(uint32_t pid, uint64_t nowMs) const noexcept {
        const auto it = entries_.find(pid);
        if (it == entries_.end()) return 0;
        const Entry& e = it->second;
        if (e.kind == NeteaseNativeFailureKind::Permanent) {
            return (std::numeric_limits<uint64_t>::max)();
        }
        return (nowMs < e.retryAfterMs) ? e.retryAfterMs : 0;
    }

private:
    struct Entry {
        NeteaseDllSignature signature;
        NeteaseNativeFailureKind kind = NeteaseNativeFailureKind::Transient;
        uint32_t transientAttempts = 0;
        uint64_t retryAfterMs = 0;
        uint64_t updatedMs = 0;
        std::string lastError;
    };

    void evictOldest() {
        if (entries_.empty()) return;
        auto oldest = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.updatedMs < oldest->second.updatedMs) {
                oldest = it;
            }
        }
        entries_.erase(oldest);
    }

    std::unordered_map<uint32_t, Entry> entries_;
};

} // namespace island
