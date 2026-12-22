#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace island::device_hotplug {

inline constexpr uint64_t debounceMs = 600;
inline constexpr uint64_t recheckDelayMs = 1600;
inline constexpr uint64_t steadyPollMs = 3000;
inline constexpr uint64_t errorBackoffMs = 30000;

enum class ScanReason : uint8_t {
    initial,
    hotplugDebounce,
    hotplugRecheck,
    steadyPoll
};

enum class ScanOutcome : uint8_t {
    applyBaseline,
    reconcile,
    discardStale,
    failed
};

struct ScanRequest {
    uint64_t generation = 0;
    uint64_t seq = 0;
    ScanReason reason = ScanReason::initial;
};

template<class Map, class OnChange>
void reconcileSnapshots(Map& baseline, Map current, bool emitDisconnect, OnChange&& onChange) {
    auto emitDiff = [&](const Map& from, const Map& to, bool connected) {
        for (const auto& [id, item] : from) {
            if (to.contains(id)) continue;
            onChange(id, item, connected);
        }
    };
    if (emitDisconnect) emitDiff(baseline, current, false);
    emitDiff(current, baseline, true);
    baseline = std::move(current);
}

// 纯 C++23 确定性热插拔调度状态机：
// - 负责设备到达/移除事件防抖（600ms）与任务合并（coalescing）；
// - 在热插拔首次防抖扫描完成后，自动安排 1600ms 二次延迟复检；
// - 在复检等待或后台扫描进行中收到新事件时，重置/合并调度并丢弃过期结果。
class HotplugScheduler {
public:
    void start(uint64_t nowMs) {
        ++generation_;
        active_ = true;
        baselineReady_ = false;
        inFlight_ = false;
        inFlightSeq_ = 0;
        inFlightDirtyMark_ = 0;
        inFlightFromHotplug_ = false;
        inFlightIsRecheck_ = false;
        pendingHotplug_ = false;
        pendingRecheck_ = false;
        recheckDueMs_ = 0;
        nextScanDueMs_ = nowMs;
    }

    void stop() {
        ++generation_;
        active_ = false;
        baselineReady_ = false;
        inFlight_ = false;
        inFlightSeq_ = 0;
        inFlightDirtyMark_ = 0;
        inFlightFromHotplug_ = false;
        inFlightIsRecheck_ = false;
        pendingHotplug_ = false;
        pendingRecheck_ = false;
        recheckDueMs_ = 0;
        nextScanDueMs_ = 0;
    }

    void onDeviceChange(uint64_t nowMs) {
        if (!active_) return;
        ++dirtyEventCount_;
        pendingHotplug_ = true;
        // 新热插拔事件覆盖旧的 1600ms 复检等待，新一轮防抖完成后会重新安排 1600ms 复检
        pendingRecheck_ = false;
        recheckDueMs_ = 0;
        nextScanDueMs_ = nowMs + debounceMs;
    }

    std::optional<ScanRequest> takeDueScan(uint64_t nowMs) {
        if (!active_ || inFlight_) return std::nullopt;
        if (nowMs < nextScanDueMs_) return std::nullopt;

        ScanReason reason = ScanReason::steadyPoll;
        if (!baselineReady_) {
            reason = ScanReason::initial;
        } else if (pendingHotplug_) {
            reason = ScanReason::hotplugDebounce;
            pendingHotplug_ = false;
        } else if (pendingRecheck_) {
            reason = ScanReason::hotplugRecheck;
            pendingRecheck_ = false;
            recheckDueMs_ = 0;
        }

        inFlight_ = true;
        inFlightSeq_ = nextSeq_++;
        inFlightDirtyMark_ = dirtyEventCount_;
        inFlightFromHotplug_ = (reason == ScanReason::hotplugDebounce);
        inFlightIsRecheck_ = (reason == ScanReason::hotplugRecheck);
        return ScanRequest{generation_, inFlightSeq_, reason};
    }

    ScanOutcome onScanCompleted(const ScanRequest& req, bool ok, uint64_t completedAtMs) {
        if (!active_ || req.generation != generation_ || !inFlight_ || req.seq != inFlightSeq_) {
            return ScanOutcome::discardStale;
        }

        const bool wasFromHotplug = inFlightFromHotplug_;
        const uint64_t mark = inFlightDirtyMark_;
        inFlight_ = false;
        inFlightSeq_ = 0;
        inFlightFromHotplug_ = false;
        inFlightIsRecheck_ = false;

        if (!ok) {
            pendingHotplug_ = false;
            pendingRecheck_ = false;
            recheckDueMs_ = 0;
            nextScanDueMs_ = completedAtMs + errorBackoffMs;
            return ScanOutcome::failed;
        }

        const bool supersededByNewEvent = (dirtyEventCount_ > mark);

        if (!baselineReady_) {
            baselineReady_ = true;
            if (!supersededByNewEvent && !pendingHotplug_) {
                nextScanDueMs_ = completedAtMs + steadyPollMs;
            }
            return ScanOutcome::applyBaseline;
        }

        if (supersededByNewEvent) {
            // 扫描耗时期间有新的热插拔事件到达：丢弃过期快照，立即允许合并后的后续防抖扫描执行
            return ScanOutcome::discardStale;
        }

        if (wasFromHotplug) {
            pendingRecheck_ = true;
            recheckDueMs_ = completedAtMs + recheckDelayMs;
            nextScanDueMs_ = recheckDueMs_;
        } else {
            nextScanDueMs_ = completedAtMs + steadyPollMs;
        }
        return ScanOutcome::reconcile;
    }

    bool isActive() const noexcept { return active_; }
    bool isBaselineReady() const noexcept { return baselineReady_; }
    bool isInFlight() const noexcept { return inFlight_; }
    bool hasPendingRecheck() const noexcept { return pendingRecheck_; }
    uint64_t generation() const noexcept { return generation_; }
    uint64_t nextScanDueMs() const noexcept { return nextScanDueMs_; }
    uint64_t recheckDueMs() const noexcept { return recheckDueMs_; }

private:
    uint64_t generation_ = 0;
    uint64_t nextSeq_ = 1;
    uint64_t dirtyEventCount_ = 0;
    uint64_t inFlightSeq_ = 0;
    uint64_t inFlightDirtyMark_ = 0;
    uint64_t nextScanDueMs_ = 0;
    uint64_t recheckDueMs_ = 0;
    bool active_ = false;
    bool baselineReady_ = false;
    bool inFlight_ = false;
    bool inFlightFromHotplug_ = false;
    bool inFlightIsRecheck_ = false;
    bool pendingHotplug_ = false;
    bool pendingRecheck_ = false;
};

// 专用后台异步扫描执行器（无 Win32 依赖）：
// - UI 线程仅通过 submit / takeCompleted 进行轻量非阻塞交互；
// - 阻塞性设备枚举与卷标/IO 探测全部在独立工作线程锁外执行；
// - stop() 与析构函数安全唤醒并 join 工作线程，防止悬空指针、死锁与数据竞争。
template<class Snapshot>
class AsyncScanRunner {
public:
    struct CompletedScan {
        ScanRequest request;
        bool ok = false;
        Snapshot snapshot{};
    };

    using TaskFn = std::function<bool(const std::atomic<bool>& cancelled, Snapshot& out)>;
    using HookFn = std::function<void()>;

    AsyncScanRunner() = default;
    AsyncScanRunner(const AsyncScanRunner&) = delete;
    AsyncScanRunner& operator=(const AsyncScanRunner&) = delete;

    ~AsyncScanRunner() {
        stop();
    }

    void start(HookFn onThreadStart = {}, HookFn onThreadExit = {}) {
        std::lock_guard lock(mutex_);
        if (running_) return;
        stopping_ = false;
        cancelled_.store(false, std::memory_order_release);
        pending_.reset();
        completed_.reset();
        onThreadStart_ = std::move(onThreadStart);
        onThreadExit_ = std::move(onThreadExit);
        running_ = true;
        worker_ = std::thread([this] { runLoop(); });
    }

    bool submit(ScanRequest request, TaskFn task) {
        {
            std::lock_guard lock(mutex_);
            if (!running_ || stopping_) return false;
            pending_ = PendingTask{request, std::move(task)};
        }
        cv_.notify_one();
        return true;
    }

    std::optional<CompletedScan> takeCompleted() {
        std::lock_guard lock(mutex_);
        if (!completed_) return std::nullopt;
        auto out = std::move(*completed_);
        completed_.reset();
        return out;
    }

    void stop() {
        std::thread toJoin;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            cancelled_.store(true, std::memory_order_release);
            pending_.reset();
            completed_.reset();
            if (worker_.joinable()) {
                toJoin = std::move(worker_);
            }
            running_ = false;
        }
        cv_.notify_all();
        if (toJoin.joinable()) {
            toJoin.join();
        }
    }

    bool isRunning() const {
        std::lock_guard lock(mutex_);
        return running_;
    }

private:
    struct PendingTask {
        ScanRequest request;
        TaskFn task;
    };

    void runLoop() {
        HookFn startHook;
        HookFn exitHook;
        {
            std::lock_guard lock(mutex_);
            startHook = onThreadStart_;
            exitHook = onThreadExit_;
        }
        if (startHook) startHook();

        for (;;) {
            PendingTask job;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || pending_.has_value(); });
                if (stopping_) break;
                job = std::move(*pending_);
                pending_.reset();
            }

            Snapshot snapshot{};
            bool ok = false;
            if (!cancelled_.load(std::memory_order_acquire) && job.task) {
                ok = job.task(cancelled_, snapshot);
            }

            {
                std::lock_guard lock(mutex_);
                if (!stopping_ && !cancelled_.load(std::memory_order_acquire)) {
                    completed_ = CompletedScan{job.request, ok, std::move(snapshot)};
                }
            }
        }

        if (exitHook) exitHook();
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<bool> cancelled_{false};
    std::thread worker_;
    bool running_ = false;
    bool stopping_ = false;
    std::optional<PendingTask> pending_;
    std::optional<CompletedScan> completed_;
    HookFn onThreadStart_;
    HookFn onThreadExit_;
};

} // namespace island::device_hotplug
