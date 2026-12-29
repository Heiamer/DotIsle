#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

namespace island::session_lifecycle {

// Windows 注销/重启会话结束协调器（纯 C++23，无 Win32 依赖）：
// - WM_QUERYENDSESSION 始终返回 true（允许系统注销/重启，不阻塞关机）；
// - WM_ENDSESSION 仅在 ending == true（wParam != 0）时幂等执行一次同步刷盘与清理，
//   若会话结束被其他应用取消（ending == false），保持运行不做任何销毁。
class SessionEndCoordinator {
public:
    bool onQueryEndSession() const noexcept {
        return true;
    }

    template <class CleanupFn>
    bool onEndSession(bool ending, CleanupFn&& cleanup) {
        if (!ending) return false;
        if (ended_.exchange(true, std::memory_order_acq_rel)) {
            return false;
        }
        cleanup();
        return true;
    }

    bool hasEnded() const noexcept {
        return ended_.load(std::memory_order_acquire);
    }

    void reset() noexcept {
        ended_.store(false, std::memory_order_release);
    }

private:
    std::atomic<bool> ended_{false};
};

// 清理数据目录下的过期 localapi 端点文件（api-endpoint.json）。
// 仅删除常规文件/符号链接，不抛异常；返回 true 表示文件已删除或本就不存在。
inline bool cleanupLocalApiEndpoint(const std::filesystem::path& dataDir) noexcept {
    if (dataDir.empty()) return false;
    std::error_code ec;
    const auto endpoint = dataDir / "api-endpoint.json";
    const auto status = std::filesystem::symlink_status(endpoint, ec);
    if (ec) {
        return ec == std::errc::no_such_file_or_directory;
    }
    if (!std::filesystem::exists(status)) {
        return true;
    }
    if (std::filesystem::is_directory(status)) {
        return false;
    }
    std::filesystem::remove(endpoint, ec);
    return !ec || ec == std::errc::no_such_file_or_directory;
}

// Explorer 重启（TaskbarCreated）托盘图标有界重试状态机（纯 C++23）：
// - 首次注册失败不静默放弃，按指数退避节拍有界重试（最多 5 次后续重试，共 6 次尝试）；
// - 任一次注册成功即清除待重试状态；
// - 达到最大重试上限后停止重试并标记 exhausted，避免无限自旋。
class TrayRecoveryState {
public:
    static constexpr uint32_t kMaxRetryAttempts = 5;
    static constexpr std::array<uint64_t, kMaxRetryAttempts> kRetryBackoffMs{
        250, 500, 1000, 2000, 4000
    };

    void onTaskbarCreated(uint64_t nowMs, bool immediateSuccess) noexcept {
        if (immediateSuccess) {
            reset();
            return;
        }
        pending_ = true;
        exhausted_ = false;
        retryCount_ = 0;
        nextRetryMs_ = nowMs + kRetryBackoffMs[0];
    }

    bool shouldRetry(uint64_t nowMs) const noexcept {
        return pending_ && retryCount_ < kMaxRetryAttempts && nowMs >= nextRetryMs_;
    }

    bool recordRetryResult(uint64_t nowMs, bool success) noexcept {
        if (!pending_) return success;
        if (success) {
            reset();
            return true;
        }
        ++retryCount_;
        if (retryCount_ >= kMaxRetryAttempts) {
            pending_ = false;
            exhausted_ = true;
            nextRetryMs_ = 0;
            return false;
        }
        nextRetryMs_ = nowMs + kRetryBackoffMs[retryCount_];
        return false;
    }

    void reset() noexcept {
        pending_ = false;
        exhausted_ = false;
        retryCount_ = 0;
        nextRetryMs_ = 0;
    }

    bool isPending() const noexcept { return pending_; }
    bool isExhausted() const noexcept { return exhausted_; }
    uint32_t retryCount() const noexcept { return retryCount_; }
    uint64_t nextRetryMs() const noexcept { return nextRetryMs_; }

private:
    bool pending_ = false;
    bool exhausted_ = false;
    uint32_t retryCount_ = 0;
    uint64_t nextRetryMs_ = 0;
};

// Explorer 重启恢复编排器：
// 收到 TaskbarCreated 时尝试重新注册托盘（失败进入有界重试），
// 并强制重同步任务栏宿主、侧边停靠栏（side dock）与副屏灵动岛宿主（secondary island hosts）。
template <class RegisterTrayFn, class ResyncTaskbarFn, class ResyncSideDockFn, class ResyncSecondaryFn, class MarkDirtyFn>
bool handleExplorerRestart(
    TrayRecoveryState& trayRecovery,
    uint64_t nowMs,
    bool hasTrayIcon,
    RegisterTrayFn&& registerTray,
    ResyncTaskbarFn&& resyncTaskbar,
    ResyncSideDockFn&& resyncSideDock,
    ResyncSecondaryFn&& resyncSecondary,
    MarkDirtyFn&& markDirty) {
    bool trayOk = true;
    if (hasTrayIcon) {
        trayOk = static_cast<bool>(registerTray());
        trayRecovery.onTaskbarCreated(nowMs, trayOk);
    } else {
        trayRecovery.reset();
    }
    resyncTaskbar();
    resyncSideDock();
    resyncSecondary();
    markDirty();
    return trayOk;
}

// 原生右键菜单（TrackPopupMenu / TrackPopupMenuEx）模态循环退出协调器（纯 C++23）：
// - 打开菜单前调用 beginMenu()；若已进入退出流程则直接拒绝打开，防止阻塞关机/重启；
// - 收到 WM_CLOSE / WM_ENDSESSION / 退出快捷键 / stop() 时调用 requestShutdown(cancelMenuFn)，
//   若当前存在活跃模态菜单则立即触发 EndMenu() / WM_CANCELMODE 解除阻塞；
// - 菜单退出后调用 endMenu() 归零深度，并通过 isShutdownRequested() 跳过任何迟到命令。
class ModalMenuLifecycle {
public:
    bool beginMenu() noexcept {
        if (shutdownRequested_.load(std::memory_order_acquire)) {
            return false;
        }
        activeDepth_.fetch_add(1, std::memory_order_acq_rel);
        if (shutdownRequested_.load(std::memory_order_acquire)) {
            activeDepth_.fetch_sub(1, std::memory_order_acq_rel);
            return false;
        }
        return true;
    }

    void endMenu() noexcept {
        int cur = activeDepth_.load(std::memory_order_acquire);
        while (cur > 0 && !activeDepth_.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel)) {
        }
    }

    template <class CancelMenuFn>
    bool requestShutdown(CancelMenuFn&& cancelMenu) {
        shutdownRequested_.store(true, std::memory_order_release);
        if (activeDepth_.load(std::memory_order_acquire) > 0) {
            cancelMenu();
            return true;
        }
        return false;
    }

    bool isMenuActive() const noexcept {
        return activeDepth_.load(std::memory_order_acquire) > 0;
    }

    bool isShutdownRequested() const noexcept {
        return shutdownRequested_.load(std::memory_order_acquire);
    }

    void reset() noexcept {
        shutdownRequested_.store(false, std::memory_order_release);
        activeDepth_.store(0, std::memory_order_release);
    }

private:
    std::atomic<bool> shutdownRequested_{false};
    std::atomic<int> activeDepth_{0};
};

// 后台工作线程 COM 配对初始化判定：仅当 CoInitializeEx 返回 SUCCEEDED(hr)（S_OK / S_FALSE）时才允许调用 CoUninitialize()。
// 当返回 RPC_E_CHANGED_MODE（0x80010106）等失败码时绝不误释外层套间引用计数。
[[nodiscard]] constexpr bool shouldCallCoUninitialize(std::int32_t hresult) noexcept {
    return hresult >= 0;
}

// 可立即唤醒并 join 的退出看门狗（零 detach）：
// - 正常退出完成时调用 cancelAndJoin()，通过条件变量立即唤醒并回收线程，避免滞留于 DLL 中；
// - 仅当析构/刷盘超过 timeoutMs 仍挂死时，才执行 onTimeout 兜底回调。
class ShutdownWatchdog {
public:
    ShutdownWatchdog(uint32_t timeoutMs, std::function<void()> onTimeout)
        : onTimeout_(std::move(onTimeout)) {
        worker_ = std::thread([this, timeoutMs]() {
            std::unique_lock lock(mutex_);
            const bool cancelled = cv_.wait_for(
                lock,
                std::chrono::milliseconds(timeoutMs),
                [this]() { return cancelled_; });
            if (cancelled) return;
            timedOut_.store(true, std::memory_order_release);
            lock.unlock();
            if (onTimeout_) {
                onTimeout_();
            }
        });
    }

    ~ShutdownWatchdog() {
        cancelAndJoin();
    }

    ShutdownWatchdog(const ShutdownWatchdog&) = delete;
    ShutdownWatchdog& operator=(const ShutdownWatchdog&) = delete;

    void cancelAndJoin() noexcept {
        {
            std::lock_guard lock(mutex_);
            cancelled_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) {
            try {
                worker_.join();
            } catch (...) {
            }
        }
    }

    [[nodiscard]] bool timedOut() const noexcept {
        return timedOut_.load(std::memory_order_acquire);
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool cancelled_ = false;
    std::atomic<bool> timedOut_{false};
    std::function<void()> onTimeout_;
    std::thread worker_;
};

} // namespace island::session_lifecycle
