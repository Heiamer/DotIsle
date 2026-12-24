#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <system_error>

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

} // namespace island::session_lifecycle
