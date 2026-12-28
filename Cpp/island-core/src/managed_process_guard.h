#pragma once

// DotIsle 托管子进程与退出看门狗紧急回收核心（纯 C++23 跨平台头文件）
// 职责：
// 1. 维护线程安全的托管子进程/Job 清理回调注册表（ManagedCleanupRegistry），支持 RAII ScopedCleanup 自动注销；
// 2. 当主进程退出看门狗超时即将触发 ::_exit(0) 前，确保优先执行一次全部仍活跃的托管子进程回收/终止回调，
//    杜绝跳过子进程回收导致 LyricIsland.Center.exe / agy / codex 等孤儿进程残留；
// 3. 提供可即时唤醒取消的 ExitWatchdogCoordinator，替代 Sleep(100) 忙等并在超时时先回收子进程再退出。

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::managed_process {

class ManagedCleanupRegistry {
public:
    uint64_t registerCleanup(std::function<void()> fn) {
        if (!fn) return 0;
        std::lock_guard<std::mutex> lock(mu_);
        const uint64_t id = ++nextId_;
        entries_.emplace_back(id, std::move(fn));
        return id;
    }

    void unregisterCleanup(uint64_t id) noexcept {
        if (id == 0) return;
        std::lock_guard<std::mutex> lock(mu_);
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->first == id) {
                entries_.erase(it);
                return;
            }
        }
    }

    /// 原子摘取并执行全部已注册的紧急清理回调（每个注册项最多执行一次，锁外执行防止与析构线程互锁）。
    size_t runAllOnce() noexcept {
        std::vector<std::pair<uint64_t, std::function<void()>>> snapshot;
        {
            std::lock_guard<std::mutex> lock(mu_);
            snapshot.swap(entries_);
        }
        size_t executed = 0;
        for (auto& [_, fn] : snapshot) {
            if (fn) {
                try {
                    fn();
                } catch (...) {
                }
                ++executed;
            }
        }
        return executed;
    }

    size_t activeCount() const noexcept {
        std::lock_guard<std::mutex> lock(mu_);
        return entries_.size();
    }

private:
    mutable std::mutex mu_;
    uint64_t nextId_ = 0;
    std::vector<std::pair<uint64_t, std::function<void()>>> entries_;
};

inline ManagedCleanupRegistry& globalRegistry() noexcept {
    static ManagedCleanupRegistry instance;
    return instance;
}

class ScopedCleanup {
public:
    ScopedCleanup() = default;
    ScopedCleanup(ManagedCleanupRegistry& registry, std::function<void()> fn)
        : registry_(&registry), id_(registry.registerCleanup(std::move(fn))) {}

    explicit ScopedCleanup(std::function<void()> fn)
        : ScopedCleanup(globalRegistry(), std::move(fn)) {}

    ~ScopedCleanup() {
        reset();
    }

    ScopedCleanup(const ScopedCleanup&) = delete;
    ScopedCleanup& operator=(const ScopedCleanup&) = delete;

    ScopedCleanup(ScopedCleanup&& other) noexcept
        : registry_(other.registry_), id_(other.id_) {
        other.registry_ = nullptr;
        other.id_ = 0;
    }

    ScopedCleanup& operator=(ScopedCleanup&& other) noexcept {
        if (this != &other) {
            reset();
            registry_ = other.registry_;
            id_ = other.id_;
            other.registry_ = nullptr;
            other.id_ = 0;
        }
        return *this;
    }

    void reset() noexcept {
        if (registry_ && id_ != 0) {
            registry_->unregisterCleanup(id_);
        }
        registry_ = nullptr;
        id_ = 0;
    }

    bool active() const noexcept { return registry_ != nullptr && id_ != 0; }

private:
    ManagedCleanupRegistry* registry_ = nullptr;
    uint64_t id_ = 0;
};

inline size_t runEmergencyCleanup() noexcept {
    return globalRegistry().runAllOnce();
}

#ifdef _WIN32
/// 将单个 Win32 子进程句柄以独立复制句柄注册到全局紧急清理表，
/// 正常退出析构时自动注销并关闭复制句柄；若看门狗先触发则自动 TerminateProcess 并关闭句柄。
class ScopedManagedWin32Process {
public:
    ScopedManagedWin32Process() = default;
    explicit ScopedManagedWin32Process(HANDLE processHandle) {
        if (!processHandle || processHandle == INVALID_HANDLE_VALUE) return;
        HANDLE dup = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), processHandle, GetCurrentProcess(), &dup,
                             PROCESS_TERMINATE | SYNCHRONIZE, FALSE, 0) || !dup) {
            return;
        }
        auto state = std::make_shared<std::atomic<HANDLE>>(dup);
        state_ = state;
        cleanup_ = ScopedCleanup([state]() noexcept {
            HANDLE h = state->exchange(nullptr, std::memory_order_acq_rel);
            if (h) {
                TerminateProcess(h, 0);
                WaitForSingleObject(h, 150);
                CloseHandle(h);
            }
        });
    }

    ~ScopedManagedWin32Process() {
        reset();
    }

    ScopedManagedWin32Process(const ScopedManagedWin32Process&) = delete;
    ScopedManagedWin32Process& operator=(const ScopedManagedWin32Process&) = delete;

    void reset() noexcept {
        cleanup_.reset();
        if (state_) {
            HANDLE h = state_->exchange(nullptr, std::memory_order_acq_rel);
            if (h) {
                CloseHandle(h);
            }
            state_.reset();
        }
    }

private:
    std::shared_ptr<std::atomic<HANDLE>> state_;
    ScopedCleanup cleanup_;
};
#endif

/// 可测试的退出看门狗协调器：
/// - 正常析构完成调用 signalDone() 时立即唤醒看门狗线程安全退出，不触发紧急清理与强制退出；
/// - 若超时未完成，则先执行 registry.runAllOnce() 回收/终止全部托管子进程，再执行 onForceExit()（生产环境为 ::_exit(0)）。
class ExitWatchdogCoordinator {
public:
    ExitWatchdogCoordinator() = default;

    void signalDone() noexcept {
        {
            std::lock_guard<std::mutex> lock(mu_);
            done_ = true;
        }
        cv_.notify_all();
    }

    bool isDone() const noexcept {
        std::lock_guard<std::mutex> lock(mu_);
        return done_;
    }

    bool waitAndHandleTimeout(std::chrono::milliseconds timeout,
                              ManagedCleanupRegistry& registry,
                              const std::function<void()>& onForceExit) noexcept {
        std::unique_lock<std::mutex> lock(mu_);
        const bool completed = cv_.wait_for(lock, timeout, [this] { return done_; });
        if (completed) {
            return false;
        }
        lock.unlock();

        registry.runAllOnce();
        if (onForceExit) {
            try {
                onForceExit();
            } catch (...) {
            }
        }
        return true;
    }

private:
    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool done_ = false;
};

} // namespace island::managed_process
