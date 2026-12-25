#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace island::async_telemetry {

// 纯值类型系统硬件遥测快照（零 Win32 依赖、零假数据默认值）：
// 未采集或不可用字段统一保持 -1 / false，严格杜绝伪造数值。
struct SystemMetricsSnapshot {
    int cpuPercent = -1;
    double cpuFreqGhz = -1.0;
    int memPercent = -1;
    double memUsedGib = -1.0;
    double memTotalGib = -1.0;
    int diskPercent = -1;
    int gpuPercent = -1;
    double gpuVramUsedGib = -1.0;
    double netRxKbps = -1.0;
    double netTxKbps = -1.0;
    double diskReadKbps = -1.0;
    double diskWriteKbps = -1.0;
    int hostBatteryPercent = -1;
    bool hostBatteryCharging = false;
    bool micMuted = false;
    bool micInUse = false;
    // 桌面音量（可选与遥测同线程异步轮询；未采样时 volumeLevel == -1）
    bool volumeSampled = false;
    int volumeLevel = -1;
    bool volumeMuted = false;
    uint64_t sampledAtMs = 0;
};

struct MetricsSampleRequest {
    uint64_t nowMs = 0;
    bool collectGpu = false;
    bool collectNet = false;
    bool collectDisk = false;
    bool collectMic = false;
    bool collectVolume = false;
};

struct BatterySampleRequest {
    uint64_t nowMs = 0;
};

// 纯 C++23 后台异步单工作者引擎（最新请求合并 + 线程安全最新结果发布）：
// - 适用于慢蓝牙电量采集、PDH GPU/磁盘计数器查询、PNG 封面编码落盘等阻塞型操作；
// - 调用线程（IPC Server 线程）仅执行 O(1) 非阻塞 request() / takeLatest()；
// - 若工作线程正忙期间到达多次 request()，自动合并（coalesce）为最新请求，避免队列无限积压；
// - 严格 Idle / Running / Stopping 生命周期状态机 + 世代号隔离，杜绝旧线程结果污染新会话；
// - stop() 与析构函数同步 join() 工作线程，绝不 detach，保证退出时无悬空线程、无数据竞争、无死锁；
// - 支持 onThreadStart / onThreadExit 钩子，供 Win32 壳层管理工作线程 COM 生命周期与 PDH 句柄清理。
template<class Request, class Result>
class AsyncLatestWorker {
public:
    using WorkerFn = std::function<bool(const Request& req, const std::atomic<bool>& cancelled, Result& out)>;
    using CoalesceFn = std::function<Request(const Request& existing, const Request& incoming)>;
    using HookFn = std::function<void()>;

    struct CompletedResult {
        uint64_t seq = 0;
        uint64_t generation = 0;
        Result value{};
    };

    AsyncLatestWorker() = default;
    AsyncLatestWorker(const AsyncLatestWorker&) = delete;
    AsyncLatestWorker& operator=(const AsyncLatestWorker&) = delete;

    ~AsyncLatestWorker() {
        stop();
    }

    void start(WorkerFn workerFn,
               CoalesceFn coalesceFn = {},
               HookFn onThreadStart = {},
               HookFn onThreadExit = {}) {
        std::unique_lock lock(lifecycleMutex_);
        lifecycleCv_.wait(lock, [this] { return state_ != State::Stopping; });
        if (state_ == State::Running) return;

        auto session = std::make_shared<Session>();
        session->generation = ++generation_;
        session->workerFn = std::move(workerFn);
        session->coalesceFn = std::move(coalesceFn);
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

    // 非阻塞提交最新任务；若已有待执行任务则合并覆盖。
    bool request(Request req) {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            if (state_ != State::Running || !session_) return false;
            session = session_;
        }
        {
            std::lock_guard slock(session->mutex);
            if (session->stopping) return false;
            if (session->pending.has_value()) {
                if (session->coalesceFn) {
                    session->pending = session->coalesceFn(*session->pending, req);
                } else {
                    session->pending = std::move(req);
                }
                ++session->coalescedCount;
            } else {
                session->pending = std::move(req);
            }
            ++session->submittedCount;
            session->pendingSeq = ++session->nextSeq;
        }
        session->cv.notify_one();
        return true;
    }

    // 非阻塞拉取最新已完成结果（无新结果时返回 std::nullopt，绝不阻塞、绝不伪造）。
    std::optional<CompletedResult> takeLatest() {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            if (state_ != State::Running || !session_) return std::nullopt;
            session = session_;
        }
        std::lock_guard slock(session->mutex);
        if (!session->latest.has_value()) return std::nullopt;
        auto out = std::move(*session->latest);
        session->latest.reset();
        return out;
    }

    void stop() {
        std::thread toJoin;
        std::shared_ptr<Session> oldSession;
        {
            std::unique_lock lock(lifecycleMutex_);
            if (state_ == State::Stopping) {
                lifecycleCv_.wait(lock, [this] { return state_ != State::Stopping; });
                return;
            }
            if (state_ != State::Running) return;
            state_ = State::Stopping;
            oldSession = std::move(session_);
            toJoin = std::move(worker_);
        }

        if (oldSession) {
            {
                std::lock_guard slock(oldSession->mutex);
                oldSession->stopping = true;
                oldSession->cancelled.store(true, std::memory_order_release);
                oldSession->pending.reset();
                oldSession->latest.reset();
            }
            oldSession->cv.notify_all();
        }

        if (toJoin.joinable()) {
            toJoin.join();
        }

        {
            std::lock_guard lock(lifecycleMutex_);
            state_ = State::Idle;
        }
        lifecycleCv_.notify_all();
    }

    bool isRunning() const {
        std::lock_guard lock(lifecycleMutex_);
        return state_ == State::Running;
    }

    uint64_t generation() const {
        std::lock_guard lock(lifecycleMutex_);
        return generation_;
    }

    uint64_t submittedCount() const {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            session = session_;
        }
        if (!session) return 0;
        std::lock_guard slock(session->mutex);
        return session->submittedCount;
    }

    uint64_t completedCount() const {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            session = session_;
        }
        if (!session) return 0;
        std::lock_guard slock(session->mutex);
        return session->completedCount;
    }

    uint64_t coalescedCount() const {
        std::shared_ptr<Session> session;
        {
            std::lock_guard lock(lifecycleMutex_);
            session = session_;
        }
        if (!session) return 0;
        std::lock_guard slock(session->mutex);
        return session->coalescedCount;
    }

private:
    enum class State : uint8_t { Idle, Running, Stopping };

    struct Session {
        uint64_t generation = 0;
        std::mutex mutex;
        std::condition_variable cv;
        std::atomic<bool> cancelled{false};
        bool stopping = false;
        std::optional<Request> pending;
        uint64_t nextSeq = 0;
        uint64_t pendingSeq = 0;
        uint64_t submittedCount = 0;
        uint64_t completedCount = 0;
        uint64_t coalescedCount = 0;
        std::optional<CompletedResult> latest;
        WorkerFn workerFn;
        CoalesceFn coalesceFn;
        HookFn onThreadStart;
        HookFn onThreadExit;
    };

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
                Request req{};
                uint64_t seq = 0;
                {
                    std::unique_lock lock(session->mutex);
                    session->cv.wait(lock, [&] { return session->stopping || session->pending.has_value(); });
                    if (session->stopping) break;
                    req = std::move(*session->pending);
                    seq = session->pendingSeq;
                    session->pending.reset();
                }

                Result out{};
                bool ok = false;
                if (!session->cancelled.load(std::memory_order_acquire) && session->workerFn) {
                    try {
                        ok = session->workerFn(req, session->cancelled, out);
                    } catch (...) {
                        ok = false;
                    }
                }

                if (ok) {
                    std::lock_guard lock(session->mutex);
                    if (!session->stopping && !session->cancelled.load(std::memory_order_acquire)) {
                        session->latest = CompletedResult{seq, session->generation, std::move(out)};
                        ++session->completedCount;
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
    std::thread worker_;
};

// 合并连续的 MetricsSampleRequest：保留最新时间戳并按位或保留所有采集标志，
// 防止后到的轻量请求冲掉先到的 GPU/Disk/Mic/Volume 采集需求。
inline MetricsSampleRequest coalesceMetricsRequest(const MetricsSampleRequest& existing,
                                                   const MetricsSampleRequest& incoming) noexcept {
    MetricsSampleRequest merged = incoming;
    merged.nowMs = incoming.nowMs >= existing.nowMs ? incoming.nowMs : existing.nowMs;
    merged.collectGpu = existing.collectGpu || incoming.collectGpu;
    merged.collectNet = existing.collectNet || incoming.collectNet;
    merged.collectDisk = existing.collectDisk || incoming.collectDisk;
    merged.collectMic = existing.collectMic || incoming.collectMic;
    merged.collectVolume = existing.collectVolume || incoming.collectVolume;
    return merged;
}

} // namespace island::async_telemetry
