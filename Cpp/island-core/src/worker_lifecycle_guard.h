#pragma once

// 纯 C++23 跨平台单线程异步工作器生命周期停机屏障（零 Win32 依赖）。
// 职责：
// 1. 统一管理单后台线程工作器的 Idle / Running / Stopping 状态转换；
// 2. 首个停机调用将工作线程移出至栈局部对象并在锁外 join()，其余并发停机或析构调用
//    通过条件变量严格阻塞等待直至 join() 彻底完成，根除并发停机/析构引发的 UAF；
// 3. 防止工作线程内部误调停机引发自线程 join() 死锁；
// 4. 同时支持一次性永久停机（如 NeteaseCoverAsyncLoader）与停机后可重启（如 UiaWorker）。

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>

namespace island::worker_lifecycle {

enum class State : std::uint8_t {
    Idle = 0,
    Running = 1,
    Stopping = 2,
};

class SingleWorkerGuard {
public:
    SingleWorkerGuard() = default;
    SingleWorkerGuard(const SingleWorkerGuard&) = delete;
    SingleWorkerGuard& operator=(const SingleWorkerGuard&) = delete;

    /// 调用方必须持有与 lock 关联的互斥锁。
    /// 当状态为 Idle 且未永久停机时，执行 onBeforeStartLocked 并拉起后台线程进入 Running。
    template <typename StartFn, typename OnBeforeStartLocked>
    bool startLocked(std::unique_lock<std::mutex>& lock,
                     StartFn&& startWorker,
                     OnBeforeStartLocked&& onBeforeStartLocked,
                     bool waitWhileStopping = false) {
        if (waitWhileStopping) {
            lifecycleCv_.wait(lock, [this]() { return state_ != State::Stopping; });
        }
        if (permanentlyStopped_ || state_ != State::Idle) {
            return false;
        }
        onBeforeStartLocked();
        worker_ = std::thread(std::forward<StartFn>(startWorker));
        state_ = State::Running;
        return true;
    }

    template <typename StartFn>
    bool startLocked(std::unique_lock<std::mutex>& lock,
                     StartFn&& startWorker,
                     bool waitWhileStopping = false) {
        return startLocked(lock, std::forward<StartFn>(startWorker), []() {}, waitWhileStopping);
    }

    /// 并发安全的同步停机屏障。调用方不得持有 mu。
    /// - permanent=true 时禁止后续再次拉起后台线程；
    /// - 首个进入停机的线程置入 Stopping、在锁内调用 onBeginStopLocked()、移出 std::thread，
    ///   随后解锁并调用 onWakeWorker() 唤醒工作线程，再在锁外执行 toJoin.join()；
    /// - 其余并发停机调用或析构调用在 Stopping 期间阻塞等待直至 join() 彻底完成。
    template <typename OnBeginStopLocked, typename OnWakeWorker>
    void stop(std::mutex& mu,
              bool permanent,
              OnBeginStopLocked&& onBeginStopLocked,
              OnWakeWorker&& onWakeWorker) noexcept {
        std::thread toJoin;
        bool shouldJoin = false;
        {
            std::unique_lock<std::mutex> lock(mu);
            if (permanent) {
                permanentlyStopped_ = true;
            }
            if (state_ == State::Stopping) {
                if (joiningWorkerId_ == std::this_thread::get_id()) {
                    return;
                }
                lifecycleCv_.wait(lock, [this]() { return state_ != State::Stopping; });
                return;
            }
            if (state_ != State::Running) {
                onBeginStopLocked();
                return;
            }
            if (worker_.get_id() == std::this_thread::get_id()) {
                onBeginStopLocked();
                return;
            }
            state_ = State::Stopping;
            joiningWorkerId_ = worker_.get_id();
            onBeginStopLocked();
            toJoin = std::move(worker_);
            shouldJoin = true;
        }

        onWakeWorker();
        if (shouldJoin && toJoin.joinable()) {
            try {
                toJoin.join();
            } catch (...) {}
        }

        {
            std::lock_guard<std::mutex> lock(mu);
            joiningWorkerId_ = std::thread::id{};
            state_ = State::Idle;
        }
        lifecycleCv_.notify_all();
    }

    State stateLocked() const noexcept { return state_; }
    bool isRunningLocked() const noexcept { return state_ == State::Running; }
    bool isStoppingLocked() const noexcept { return state_ == State::Stopping; }
    bool isPermanentlyStoppedLocked() const noexcept { return permanentlyStopped_; }
    bool canAcceptWorkLocked() const noexcept { return !permanentlyStopped_ && state_ != State::Stopping; }

private:
    State state_ = State::Idle;
    bool permanentlyStopped_ = false;
    std::thread::id joiningWorkerId_{};
    std::thread worker_;
    std::condition_variable lifecycleCv_;
};

} // namespace island::worker_lifecycle
