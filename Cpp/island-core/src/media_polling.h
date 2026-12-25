#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace island::media_polling {

/// 饱和指数退避辅助计算：baseMs * 2^step，上界封顶于 maxMs（避免位移溢出）。
constexpr uint64_t computeExponentialBackoffMs(uint64_t baseMs, uint64_t maxMs, uint32_t step) noexcept {
    if (baseMs == 0 || maxMs == 0) return 0;
    if (baseMs >= maxMs) return maxMs;
    uint64_t delay = baseMs;
    const uint32_t boundedStep = step < 30 ? step : 30;
    for (uint32_t i = 0; i < boundedStep; ++i) {
        if (delay >= maxMs / 2) return maxMs;
        delay *= 2;
    }
    return delay < maxMs ? delay : maxMs;
}

/// 媒体主轮询线程的自适应退避状态机（纯 C++23，零 Win32 依赖）。
/// - 播放中保持 90ms 实时采样，确保歌词与进度条丝滑；
/// - 暂停 / 无活跃播放器时按指数退避降低唤醒频率，显著压降待机 CPU 与功耗；
/// - 一旦检测到播放恢复、切歌、Seek 成功或外部事件唤醒，立即重置退避步阶，杜绝“卡死在长退避周期”。
enum class PollMode : uint8_t {
    ActivePlaying = 0,
    Paused,
    IdleNoPlayer,
};

struct MediaPollConfig {
    uint64_t playingIntervalMs = 90;
    uint64_t gsmtcPausedBaseMs = 600;
    uint64_t gsmtcPausedMaxMs = 4000;
    uint64_t gsmtcIdleBaseMs = 600;
    uint64_t gsmtcIdleMaxMs = 5000;
    uint64_t fallbackPausedBaseMs = 500;
    uint64_t fallbackPausedMaxMs = 3000;
    uint64_t fallbackIdleBaseMs = 500;
    uint64_t fallbackIdleMaxMs = 4000;
};

struct MediaPollObservation {
    bool playing = false;
    bool hasActiveTrack = false;
    bool trackChanged = false;
    bool seekSucceeded = false;
    bool eventWoken = false;
    bool fallbackMode = false;
};

class MediaPollScheduler {
public:
    explicit MediaPollScheduler(MediaPollConfig config = {}) noexcept : config_(config) {}

    uint64_t nextDelayMs(const MediaPollObservation& obs) noexcept {
        if (obs.seekSucceeded) {
            mode_ = PollMode::ActivePlaying;
            backoffStep_ = 0;
            currentDelayMs_ = 0;
            return 0;
        }
        if (obs.playing) {
            mode_ = PollMode::ActivePlaying;
            backoffStep_ = 0;
            currentDelayMs_ = config_.playingIntervalMs;
            return currentDelayMs_;
        }

        const PollMode targetMode = obs.hasActiveTrack ? PollMode::Paused : PollMode::IdleNoPlayer;
        const uint64_t baseMs = (targetMode == PollMode::Paused)
            ? (obs.fallbackMode ? config_.fallbackPausedBaseMs : config_.gsmtcPausedBaseMs)
            : (obs.fallbackMode ? config_.fallbackIdleBaseMs : config_.gsmtcIdleBaseMs);
        const uint64_t maxMs = (targetMode == PollMode::Paused)
            ? (obs.fallbackMode ? config_.fallbackPausedMaxMs : config_.gsmtcPausedMaxMs)
            : (obs.fallbackMode ? config_.fallbackIdleMaxMs : config_.gsmtcIdleMaxMs);

        if (obs.trackChanged || obs.eventWoken || mode_ != targetMode || lastFallbackMode_ != obs.fallbackMode) {
            mode_ = targetMode;
            lastFallbackMode_ = obs.fallbackMode;
            backoffStep_ = 0;
            currentDelayMs_ = baseMs;
            return currentDelayMs_;
        }

        backoffStep_ = backoffStep_ < 16 ? (backoffStep_ + 1) : 16;
        currentDelayMs_ = computeExponentialBackoffMs(baseMs, maxMs, backoffStep_);
        return currentDelayMs_;
    }

    void reset() noexcept {
        mode_ = PollMode::ActivePlaying;
        lastFallbackMode_ = false;
        backoffStep_ = 0;
        currentDelayMs_ = 0;
    }

    PollMode mode() const noexcept { return mode_; }
    uint32_t backoffStep() const noexcept { return backoffStep_; }
    uint64_t currentDelayMs() const noexcept { return currentDelayMs_; }

private:
    MediaPollConfig config_{};
    PollMode mode_ = PollMode::ActivePlaying;
    bool lastFallbackMode_ = false;
    uint32_t backoffStep_ = 0;
    uint64_t currentDelayMs_ = 0;
};

/// 网易云原生内存扫描 / CDP TCP 表探测通用指数退避与进程存在性门控（纯 C++23）。
struct ProbeBackoffConfig {
    uint64_t activeIntervalMs = 120;
    uint64_t pausedIntervalMs = 600;
    uint64_t failBaseMs = 500;
    uint64_t failMaxMs = 5000;
    uint64_t absentBaseMs = 1000;
    uint64_t absentMaxMs = 10000;
};

enum class ProbeOutcome : uint8_t {
    SuccessPlaying = 0,
    SuccessPaused,
    Settling,
    FailedProcessPresent,
    ProcessAbsent,
};

class ProbeBackoff {
public:
    explicit ProbeBackoff(ProbeBackoffConfig config = {}) noexcept : config_(config) {}

    bool shouldProbe(uint64_t nowMs, bool force = false) const noexcept {
        if (force || !hasScheduled_) return true;
        return nowMs >= nextProbeAtMs_;
    }

    uint64_t record(ProbeOutcome outcome, uint64_t nowMs) noexcept {
        hasScheduled_ = true;
        switch (outcome) {
        case ProbeOutcome::SuccessPlaying:
            processPresent_ = true;
            consecutiveFailures_ = 0;
            nextProbeAtMs_ = nowMs + config_.activeIntervalMs;
            return config_.activeIntervalMs;
        case ProbeOutcome::SuccessPaused:
            processPresent_ = true;
            consecutiveFailures_ = 0;
            nextProbeAtMs_ = nowMs + config_.pausedIntervalMs;
            return config_.pausedIntervalMs;
        case ProbeOutcome::Settling:
            processPresent_ = true;
            consecutiveFailures_ = 0;
            nextProbeAtMs_ = nowMs + config_.activeIntervalMs;
            return config_.activeIntervalMs;
        case ProbeOutcome::FailedProcessPresent: {
            if (!processPresent_) {
                consecutiveFailures_ = 0;
            }
            processPresent_ = true;
            const uint64_t delay = computeExponentialBackoffMs(config_.failBaseMs, config_.failMaxMs, consecutiveFailures_);
            if (consecutiveFailures_ < 16) ++consecutiveFailures_;
            nextProbeAtMs_ = nowMs + delay;
            return delay;
        }
        case ProbeOutcome::ProcessAbsent: {
            if (processPresent_) {
                consecutiveFailures_ = 0;
            }
            processPresent_ = false;
            const uint64_t delay = computeExponentialBackoffMs(config_.absentBaseMs, config_.absentMaxMs, consecutiveFailures_);
            if (consecutiveFailures_ < 16) ++consecutiveFailures_;
            nextProbeAtMs_ = nowMs + delay;
            return delay;
        }
        }
        return config_.failBaseMs;
    }

    /// 切歌、Seek、配置端口变更或会话切换时立即清除退避，下一拍立刻探测。
    void reset() noexcept {
        hasScheduled_ = false;
        nextProbeAtMs_ = 0;
        consecutiveFailures_ = 0;
    }

    /// 当外部检测到目标进程（如 cloudmusic.exe）新出现时立即解除 absent 退避。
    void onProcessAppeared() noexcept {
        if (!processPresent_) {
            processPresent_ = true;
            reset();
        }
    }

    bool processPresent() const noexcept { return processPresent_; }
    uint32_t consecutiveFailures() const noexcept { return consecutiveFailures_; }
    uint64_t nextProbeAtMs() const noexcept { return nextProbeAtMs_; }
    bool hasScheduled() const noexcept { return hasScheduled_; }

private:
    ProbeBackoffConfig config_{};
    bool hasScheduled_ = false;
    bool processPresent_ = false;
    uint32_t consecutiveFailures_ = 0;
    uint64_t nextProbeAtMs_ = 0;
};

/// 有界 TTL 活跃进程/窗口映射表：防止长期运行期间已退出 PID 或已销毁窗口条目无限累积。
class ExpiringPidMap {
public:
    explicit ExpiringPidMap(size_t maxEntries = 128, uint64_t expireMs = 5000) noexcept
        : maxEntries_(maxEntries > 0 ? maxEntries : 1), expireMs_(expireMs) {}

    void recordActive(uint32_t key, uint64_t nowMs) {
        entries_[key] = nowMs;
        while (entries_.size() > maxEntries_) {
            auto oldest = entries_.begin();
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->second < oldest->second) oldest = it;
            }
            entries_.erase(oldest);
        }
    }

    bool isWithinHold(uint32_t key, uint64_t nowMs, uint64_t holdMs) const noexcept {
        auto it = entries_.find(key);
        if (it == entries_.end()) return false;
        return nowMs >= it->second && (nowMs - it->second) < holdMs;
    }

    template<class IsAliveFn>
    size_t prune(uint64_t nowMs, IsAliveFn&& isAlive) {
        size_t removed = 0;
        for (auto it = entries_.begin(); it != entries_.end();) {
            const bool clockSkew = it->second > nowMs;
            const bool expired = !clockSkew && (nowMs - it->second) >= expireMs_;
            if (clockSkew || expired || !isAlive(it->first)) {
                it = entries_.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        return removed;
    }

    size_t pruneExpired(uint64_t nowMs) {
        return prune(nowMs, [](uint32_t) noexcept { return true; });
    }

    bool erase(uint32_t key) { return entries_.erase(key) > 0; }
    void clear() noexcept { entries_.clear(); }
    size_t size() const noexcept { return entries_.size(); }
    bool empty() const noexcept { return entries_.empty(); }
    size_t maxEntries() const noexcept { return maxEntries_; }

private:
    size_t maxEntries_ = 128;
    uint64_t expireMs_ = 5000;
    std::unordered_map<uint32_t, uint64_t> entries_;
};

/// 窗口闪烁抑制钩子线程的受控生命周期管理器（纯 C++23，绝不 detach 活跃线程）。
/// - 支持按需启动、幂等 arm、原子目标更新与过期判定；
/// - shutdown() 与析构函数均主动发送停止信号并同步 join 工作线程，退出时无悬空线程或钩子泄漏。
class AttentionGuardController {
public:
    using LoopFn = std::function<void(const std::atomic<bool>& stopFlag)>;
    using StopFn = std::function<void()>;

    AttentionGuardController() = default;
    AttentionGuardController(const AttentionGuardController&) = delete;
    AttentionGuardController& operator=(const AttentionGuardController&) = delete;

    ~AttentionGuardController() {
        shutdown();
    }

    void arm(uint64_t rootHandle, uint32_t pid, uint64_t untilMs, LoopFn loopFn, StopFn stopFn) {
        untilMs_.store(0, std::memory_order_release);
        root_.store(rootHandle, std::memory_order_release);
        pid_.store(pid, std::memory_order_release);
        untilMs_.store(untilMs, std::memory_order_release);

        std::thread finishedThread;
        {
            std::lock_guard lock(mutex_);
            if (running_ && exited_.load(std::memory_order_acquire)) {
                finishedThread = std::move(worker_);
                running_ = false;
                stopFn_ = {};
            }
        }
        if (finishedThread.joinable()) {
            finishedThread.join();
        }

        std::lock_guard lock(mutex_);
        if (running_) return;

        stopFlag_.store(false, std::memory_order_release);
        exited_.store(false, std::memory_order_release);
        stopFn_ = std::move(stopFn);
        running_ = true;
        ++startCount_;
        try {
            worker_ = std::thread([this, fn = std::move(loopFn)]() mutable noexcept {
                try {
                    if (fn) fn(stopFlag_);
                } catch (...) {
                }
                exited_.store(true, std::memory_order_release);
            });
        } catch (...) {
            running_ = false;
            stopFn_ = {};
            exited_.store(true, std::memory_order_release);
            throw;
        }
    }

    bool shouldSuppressFlash(uint64_t targetHandle, uint32_t ownerPid, uint64_t nowMs) const noexcept {
        const uint64_t expRoot = root_.load(std::memory_order_acquire);
        const uint32_t expPid = pid_.load(std::memory_order_acquire);
        const uint64_t until = untilMs_.load(std::memory_order_acquire);
        return expRoot != 0 && targetHandle == expRoot &&
               expPid != 0 && ownerPid == expPid &&
               nowMs <= until;
    }

    void shutdown() noexcept {
        untilMs_.store(0, std::memory_order_release);
        root_.store(0, std::memory_order_release);
        pid_.store(0, std::memory_order_release);

        std::thread toJoin;
        StopFn stopFn;
        {
            std::lock_guard lock(mutex_);
            if (!running_ && !worker_.joinable()) return;
            stopFlag_.store(true, std::memory_order_release);
            stopFn = std::move(stopFn_);
            toJoin = std::move(worker_);
            running_ = false;
            ++stopCount_;
        }

        if (stopFn) {
            try {
                stopFn();
            } catch (...) {
            }
        }
        if (toJoin.joinable()) {
            toJoin.join();
        }
    }

    bool isRunning() const noexcept {
        std::lock_guard lock(mutex_);
        return running_ && !exited_.load(std::memory_order_acquire);
    }

    uint64_t startCount() const noexcept {
        std::lock_guard lock(mutex_);
        return startCount_;
    }

    uint64_t stopCount() const noexcept {
        std::lock_guard lock(mutex_);
        return stopCount_;
    }

private:
    mutable std::mutex mutex_;
    std::thread worker_;
    StopFn stopFn_;
    std::atomic<bool> stopFlag_{false};
    std::atomic<bool> exited_{true};
    bool running_ = false;
    uint64_t startCount_ = 0;
    uint64_t stopCount_ = 0;
    std::atomic<uint64_t> root_{0};
    std::atomic<uint32_t> pid_{0};
    std::atomic<uint64_t> untilMs_{0};
};

} // namespace island::media_polling
