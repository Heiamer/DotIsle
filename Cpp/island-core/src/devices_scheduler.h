#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace island::device_hotplug {

inline constexpr uint64_t debounceMs = 600;
inline constexpr uint64_t maxDebounceMs = 2400;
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
// - 负责设备到达/移除事件防抖（600ms，连续事件流上界 2400ms）与任务合并（coalescing）；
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
        hotplugBurstStartMs_ = 0;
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
        hotplugBurstStartMs_ = 0;
        recheckDueMs_ = 0;
        nextScanDueMs_ = 0;
    }

    void onDeviceChange(uint64_t nowMs) {
        if (!active_) return;
        ++dirtyEventCount_;
        if (!pendingHotplug_) {
            pendingHotplug_ = true;
            hotplugBurstStartMs_ = nowMs;
        }
        // 新热插拔事件覆盖旧的 1600ms 复检等待，新一轮防抖完成后会重新安排 1600ms 复检；
        // 同时受 maxDebounceMs 上界约束，防止多来源持续通知无限延后首次扫描。
        pendingRecheck_ = false;
        recheckDueMs_ = 0;
        const uint64_t desiredDue = nowMs + debounceMs;
        const uint64_t maxDue = hotplugBurstStartMs_ + maxDebounceMs;
        nextScanDueMs_ = (desiredDue < maxDue) ? desiredDue : maxDue;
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
            hotplugBurstStartMs_ = 0;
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
            hotplugBurstStartMs_ = 0;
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
    uint64_t hotplugBurstStartMs_ = 0;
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
// - 生命周期严格串行化（Idle / Running / Stopping），每次 start() 分配独立世代的
//   shared_ptr<Session>，从结构上杜绝旧世代 worker 污染新世代 completed_ 或覆盖 joinable 线程；
// - 工作线程入口、任务与 startHook/exitHook 均有异常边界保护，任务异常转为 ok=false 走退避，
//   不会触发 std::terminate；
// - stop() 同步等待当前线程以及所有尚未退出的被停止/已 detach 会话彻底退出后再返回；
// - stopWithTimeout(maxWaitMs) 仅在目标工作线程及所有未退出的已 detach 会话均在窗口内真实退出时返回 true；
//   若超时则安全 detach 自持 shared_ptr<Session> 的旧工作线程并返回 false，并发等待者与后续调用者
//   均不会将“已 detach 置 Idle”误判为“worker 已退出”。
template<class Snapshot>
class AsyncScanRunner {
public:
    struct CompletedScan {
        ScanRequest request;
        bool ok = false;
        Snapshot snapshot{};
        uint64_t runnerGeneration = 0;
    };

    using TaskFn = std::function<bool(const std::atomic<bool>& cancelled, Snapshot& out)>;
    using HookFn = std::function<void()>;

    AsyncScanRunner() = default;
    AsyncScanRunner(const AsyncScanRunner&) = delete;
    AsyncScanRunner& operator=(const AsyncScanRunner&) = delete;

    ~AsyncScanRunner() {
        std::thread toJoin;
        std::shared_ptr<Session> oldSession;
        {
            std::unique_lock lock(lifecycleMutex_);
            if (state_ == State::Stopping) {
                lifecycleCv_.wait(lock, [this] { return state_ != State::Stopping; });
            }
            if (state_ != State::Running) return;
            state_ = State::Stopping;
            oldSession = std::move(session_);
            stoppingSession_ = oldSession;
            toJoin = std::move(worker_);
        }

        cancelSession(oldSession);
        if (toJoin.joinable()) {
            toJoin.join();
        }

        {
            std::lock_guard lock(lifecycleMutex_);
            stoppingSession_.reset();
            state_ = State::Idle;
        }
        lifecycleCv_.notify_all();
    }

    void start(HookFn onThreadStart = {}, HookFn onThreadExit = {}) {
        std::unique_lock lock(lifecycleMutex_);
        lifecycleCv_.wait(lock, [this] { return state_ != State::Stopping; });
        pruneExitedDetachedLocked();
        if (state_ == State::Running) return;

        auto session = std::make_shared<Session>();
        session->generation = ++generation_;
        session->onThreadStart = std::move(onThreadStart);
        session->onThreadExit = std::move(onThreadExit);
        session_ = session;
        state_ = State::Running;
        try {
            worker_ = std::thread([session] { runSession(session); });
        } catch (...) {
            session_.reset();
            state_ = State::Idle;
            lifecycleCv_.notify_all();
            throw;
        }
    }

    bool submit(ScanRequest request, TaskFn task) {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            if (state_ != State::Running || !session_) return false;
            session = session_;
        }
        {
            std::lock_guard slock(session->mutex);
            if (session->stopping) return false;
            session->pending = PendingTask{request, std::move(task)};
        }
        session->cv.notify_one();
        return true;
    }

    std::optional<CompletedScan> takeCompleted() {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            if (state_ != State::Running || !session_) return std::nullopt;
            session = session_;
        }
        std::lock_guard slock(session->mutex);
        if (!session->completed) return std::nullopt;
        auto out = std::move(*session->completed);
        session->completed.reset();
        return out;
    }

    void stop() {
        std::thread toJoin;
        std::shared_ptr<Session> oldSession;
        std::vector<std::shared_ptr<Session>> sessionsToWait;
        {
            std::unique_lock lock(lifecycleMutex_);
            pruneExitedDetachedLocked();
            if (state_ == State::Idle) {
                if (detachedSessions_.empty()) return;
                sessionsToWait = detachedSessions_;
            } else if (state_ == State::Stopping) {
                sessionsToWait = detachedSessions_;
                if (stoppingSession_) {
                    sessionsToWait.push_back(stoppingSession_);
                }
                lifecycleCv_.wait(lock, [this] { return state_ != State::Stopping; });
                pruneExitedDetachedLocked();
                for (const auto& s : detachedSessions_) {
                    sessionsToWait.push_back(s);
                }
            } else {
                state_ = State::Stopping;
                oldSession = std::move(session_);
                stoppingSession_ = oldSession;
                toJoin = std::move(worker_);
                sessionsToWait = detachedSessions_;
            }
        }

        if (oldSession || toJoin.joinable()) {
            cancelSession(oldSession);
            if (toJoin.joinable()) {
                toJoin.join();
            }
            {
                std::lock_guard lock(lifecycleMutex_);
                stoppingSession_.reset();
                state_ = State::Idle;
                pruneExitedDetachedLocked();
            }
            lifecycleCv_.notify_all();
        }

        for (const auto& s : sessionsToWait) {
            waitSessionExited(s);
        }

        {
            std::lock_guard lock(lifecycleMutex_);
            pruneExitedDetachedLocked();
        }
    }

    // 带超时窗口的停机（供 UI 线程在可能遭遇阻塞系统调用时使用）：
    // 返回 true 仅表示目标工作线程与所有先前已 detach 的会话均已在窗口内真实退出并回收；
    // 返回 false 表示超时后仍有旧会话未退出（如超时后已 detach 自持 Session 的旧线程）。
    // 调用方需确保提交给 runner 的任务与钩子不持有会在停机后失效的外部引用。
    bool stopWithTimeout(uint64_t maxWaitMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxWaitMs);
        std::thread toJoin;
        std::shared_ptr<Session> oldSession;
        std::vector<std::shared_ptr<Session>> sessionsToWait;
        {
            std::unique_lock lock(lifecycleMutex_);
            pruneExitedDetachedLocked();
            if (state_ == State::Idle) {
                if (detachedSessions_.empty()) return true;
                sessionsToWait = detachedSessions_;
                lock.unlock();
                if (!waitAllSessionsExitedUntil(sessionsToWait, maxWaitMs, deadline)) {
                    return false;
                }
                std::lock_guard postLock(lifecycleMutex_);
                pruneExitedDetachedLocked();
                return state_ == State::Idle && detachedSessions_.empty();
            }
            if (state_ == State::Stopping) {
                sessionsToWait = detachedSessions_;
                if (stoppingSession_) {
                    sessionsToWait.push_back(stoppingSession_);
                }
                if (maxWaitMs > 0) {
                    lifecycleCv_.wait_until(lock, deadline, [this] { return state_ != State::Stopping; });
                }
                if (state_ != State::Idle) {
                    return false;
                }
                pruneExitedDetachedLocked();
                for (const auto& s : detachedSessions_) {
                    sessionsToWait.push_back(s);
                }
                lock.unlock();
                if (!waitAllSessionsExitedUntil(sessionsToWait, maxWaitMs, deadline)) {
                    return false;
                }
                std::lock_guard postLock(lifecycleMutex_);
                pruneExitedDetachedLocked();
                return state_ == State::Idle && detachedSessions_.empty();
            }
            state_ = State::Stopping;
            oldSession = std::move(session_);
            stoppingSession_ = oldSession;
            toJoin = std::move(worker_);
            sessionsToWait = detachedSessions_;
        }

        cancelSession(oldSession);

        bool oldExited = true;
        if (oldSession) {
            if (maxWaitMs > 0) {
                oldExited = waitSessionExitedUntil(oldSession, deadline);
            } else {
                oldExited = oldSession->exited.load(std::memory_order_acquire);
            }
        }

        bool joined = true;
        if (toJoin.joinable()) {
            if (oldExited) {
                toJoin.join();
            } else {
                toJoin.detach();
                joined = false;
            }
        }

        {
            std::lock_guard lock(lifecycleMutex_);
            stoppingSession_.reset();
            if (!joined && oldSession) {
                detachedSessions_.push_back(oldSession);
            }
            pruneExitedDetachedLocked();
            state_ = State::Idle;
        }
        lifecycleCv_.notify_all();

        if (!joined) {
            return false;
        }
        if (!waitAllSessionsExitedUntil(sessionsToWait, maxWaitMs, deadline)) {
            return false;
        }
        std::lock_guard postLock(lifecycleMutex_);
        pruneExitedDetachedLocked();
        return state_ == State::Idle && detachedSessions_.empty();
    }

    bool isRunning() const {
        std::lock_guard lock(lifecycleMutex_);
        return state_ == State::Running;
    }

    uint64_t generation() const {
        std::lock_guard lock(lifecycleMutex_);
        return generation_;
    }

private:
    enum class State : uint8_t { Idle, Running, Stopping };

    struct PendingTask {
        ScanRequest request;
        TaskFn task;
    };

    struct Session {
        uint64_t generation = 0;
        std::mutex mutex;
        std::condition_variable cv;
        std::atomic<bool> cancelled{false};
        bool stopping = false;
        std::atomic<bool> exited{false};
        std::optional<PendingTask> pending;
        std::optional<CompletedScan> completed;
        HookFn onThreadStart;
        HookFn onThreadExit;
    };

    void pruneExitedDetachedLocked() {
        std::erase_if(detachedSessions_, [](const std::shared_ptr<Session>& s) {
            return !s || s->exited.load(std::memory_order_acquire);
        });
    }

    static void waitSessionExited(const std::shared_ptr<Session>& session) {
        if (!session) return;
        if (session->exited.load(std::memory_order_acquire)) return;
        std::unique_lock slock(session->mutex);
        session->cv.wait(slock, [&] {
            return session->exited.load(std::memory_order_acquire);
        });
    }

    static bool waitSessionExitedUntil(const std::shared_ptr<Session>& session,
                                       std::chrono::steady_clock::time_point deadline) {
        if (!session) return true;
        if (session->exited.load(std::memory_order_acquire)) return true;
        std::unique_lock slock(session->mutex);
        return session->cv.wait_until(slock, deadline, [&] {
            return session->exited.load(std::memory_order_acquire);
        });
    }

    static bool waitAllSessionsExitedUntil(
        const std::vector<std::shared_ptr<Session>>& sessions,
        uint64_t maxWaitMs,
        std::chrono::steady_clock::time_point deadline) {
        for (const auto& s : sessions) {
            if (!s) continue;
            if (s->exited.load(std::memory_order_acquire)) continue;
            if (maxWaitMs == 0) return false;
            if (!waitSessionExitedUntil(s, deadline)) return false;
        }
        return true;
    }

    static void cancelSession(const std::shared_ptr<Session>& session) noexcept {
        if (!session) return;
        {
            std::lock_guard slock(session->mutex);
            session->stopping = true;
            session->cancelled.store(true, std::memory_order_release);
            session->pending.reset();
            session->completed.reset();
        }
        session->cv.notify_all();
    }

    static void runSession(std::shared_ptr<Session> session) noexcept {
        struct ExitGuard {
            std::shared_ptr<Session>& s;
            ~ExitGuard() noexcept {
                if (s->onThreadExit) {
                    try {
                        s->onThreadExit();
                    } catch (...) {
                    }
                }
                {
                    std::lock_guard lock(s->mutex);
                    s->exited.store(true, std::memory_order_release);
                }
                s->cv.notify_all();
            }
        } guard{session};

        try {
            if (session->onThreadStart) {
                try {
                    session->onThreadStart();
                } catch (...) {
                }
            }

            for (;;) {
                PendingTask job;
                {
                    std::unique_lock lock(session->mutex);
                    session->cv.wait(lock, [&] { return session->stopping || session->pending.has_value(); });
                    if (session->stopping) break;
                    job = std::move(*session->pending);
                    session->pending.reset();
                }

                Snapshot snapshot{};
                bool ok = false;
                if (!session->cancelled.load(std::memory_order_acquire) && job.task) {
                    try {
                        ok = job.task(session->cancelled, snapshot);
                    } catch (...) {
                        ok = false;
                    }
                }

                {
                    std::lock_guard lock(session->mutex);
                    if (!session->stopping && !session->cancelled.load(std::memory_order_acquire)) {
                        if (ok) {
                            session->completed = CompletedScan{job.request, true, std::move(snapshot), session->generation};
                        } else {
                            session->completed = CompletedScan{job.request, false, Snapshot{}, session->generation};
                        }
                    }
                }
            }
        } catch (...) {
        }
    }

    mutable std::mutex lifecycleMutex_;
    std::condition_variable lifecycleCv_;
    State state_ = State::Idle;
    uint64_t generation_ = 0;
    std::shared_ptr<Session> session_;
    std::shared_ptr<Session> stoppingSession_;
    std::vector<std::shared_ptr<Session>> detachedSessions_;
    std::thread worker_;
};

} // namespace island::device_hotplug
