#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace island::calendar {

/// 从 WinHTTP WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER 回调参数中提取对端 IP 宽字符串。
/// 按 Microsoft Learn 规范，该回调的 dwStatusInformationLength 单位为宽字符数（WCHAR，含结尾 NUL），
/// 而非字节数；此处按字符数做有界 NUL 扫描（等价于 wcsnlen），防止截断公网/私网 IP 或越界读取。
inline std::wstring_view extractConnectedServerIpWide(const wchar_t* buf, size_t wcharCount) noexcept {
    if (buf == nullptr || wcharCount == 0) {
        return {};
    }
    size_t len = 0;
    while (len < wcharCount && buf[len] != L'\0') {
        ++len;
    }
    return std::wstring_view(buf, len);
}

enum class AsyncWinHttpStage : uint8_t {
    None = 0,
    SendComplete = 1,
    HeadersAvailable = 2,
    DataAvailable = 3,
    ReadComplete = 4,
};

struct AsyncWinHttpWaitResult {
    bool completed = false;
    bool ssrfBlocked = false;
    bool hasError = false;
    bool handleClosing = false;
    uint32_t value = 0;
    uint32_t errorCode = 0;
};

/// 异步 WinHTTP 请求句柄与回调生命周期协调器（应始终通过 std::shared_ptr 分配在堆上）：
/// 1. 句柄操作与关闭由 handleMutex_ 保护 activeApiCalls_ / closeRequested_ 状态机串行化，
///    绝不在持有锁期间调用外部 API 或关闭回调，避免重入死锁与 TOCTOU；
/// 2. 保证整个生命周期内 closeFn_ 最多调用一次（单所有权关闭）；
/// 3. 结合 WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING 回调排空，确保堆上上下文在最后一个回调完成后才释放。
template <typename HandleT, typename CloseFn>
class AsyncRequestCoordinator {
public:
    AsyncRequestCoordinator(HandleT handle, CloseFn closeFn) noexcept
        : handle_(handle), closeFn_(std::move(closeFn)) {}

    AsyncRequestCoordinator(const AsyncRequestCoordinator&) = delete;
    AsyncRequestCoordinator& operator=(const AsyncRequestCoordinator&) = delete;

    void prepareStage(AsyncWinHttpStage stage) noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        expectedStage_ = stage;
        stageCompleted_ = false;
        stageValue_ = 0;
    }

    /// 在确认句柄尚未关闭且未请求关闭的前提下执行 WinHTTP API 调用；
    /// 若调用期间另一线程请求关闭，将在当前 API 返回且 activeApiCalls_ 归零时立即关闭句柄。
    template <typename Fn>
    bool withHandle(Fn&& fn) {
        HandleT h{};
        {
            std::lock_guard<std::mutex> lock(handleMutex_);
            if (!handle_ || closeRequested_) {
                return false;
            }
            ++activeApiCalls_;
            h = handle_;
        }

        const bool ok = fn(h);

        HandleT toClose{};
        {
            std::lock_guard<std::mutex> lock(handleMutex_);
            --activeApiCalls_;
            if (activeApiCalls_ == 0 && closeRequested_ && handle_) {
                toClose = handle_;
                handle_ = HandleT{};
            }
        }
        if (toClose) {
            closeHandleInternal(toClose);
        }
        return ok;
    }

    /// 请求关闭句柄；若当前无进行中的 API 调用则立即唯一关闭，否则推迟至最后一次 API 调用退出时关闭。
    void requestClose() noexcept {
        HandleT toClose{};
        {
            std::lock_guard<std::mutex> lock(handleMutex_);
            closeRequested_ = true;
            if (activeApiCalls_ == 0 && handle_) {
                toClose = handle_;
                handle_ = HandleT{};
            }
        }
        if (toClose) {
            closeHandleInternal(toClose);
        }
    }

    void recordConnectedIp(std::string ip) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastConnectedIp_ = std::move(ip);
    }

    void onSsrfBlocked() noexcept {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            ssrfBlocked_ = true;
        }
        cv_.notify_all();
        requestClose();
    }

    void onStageComplete(AsyncWinHttpStage stage, uint32_t value = 0) noexcept {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (expectedStage_ == stage) {
                stageCompleted_ = true;
                stageValue_ = value;
            }
        }
        cv_.notify_all();
    }

    void onRequestError(uint32_t errCode) noexcept {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            hasError_ = true;
            errorCode_ = errCode;
        }
        cv_.notify_all();
    }

    void onHandleClosing() noexcept {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            handleClosing_ = true;
        }
        cv_.notify_all();
    }

    AsyncWinHttpWaitResult waitForStage() noexcept {
        std::unique_lock<std::mutex> lock(stateMutex_);
        cv_.wait(lock, [&]() {
            return ssrfBlocked_ || hasError_ || handleClosing_ || stageCompleted_;
        });
        AsyncWinHttpWaitResult res{};
        res.ssrfBlocked = ssrfBlocked_;
        res.hasError = hasError_;
        res.handleClosing = handleClosing_;
        res.errorCode = errorCode_;
        if (stageCompleted_ && !ssrfBlocked_ && !hasError_ && !handleClosing_) {
            res.completed = true;
            res.value = stageValue_;
        }
        expectedStage_ = AsyncWinHttpStage::None;
        stageCompleted_ = false;
        stageValue_ = 0;
        return res;
    }

    void waitForHandleClosing() noexcept {
        std::unique_lock<std::mutex> lock(stateMutex_);
        cv_.wait(lock, [&]() { return handleClosing_; });
    }

    bool isSsrfBlocked() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return ssrfBlocked_;
    }

    bool isHandleClosing() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return handleClosing_;
    }

    std::string lastConnectedIp() const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return lastConnectedIp_;
    }

private:
    void closeHandleInternal(HandleT h) noexcept {
        const bool closed = closeFn_(h);
        if (!closed) {
            // 若底层关闭失败，避免 waitForHandleClosing 永久阻塞
            onHandleClosing();
        }
    }

    mutable std::mutex handleMutex_;
    HandleT handle_{};
    size_t activeApiCalls_ = 0;
    bool closeRequested_ = false;
    CloseFn closeFn_;

    mutable std::mutex stateMutex_;
    std::condition_variable cv_;
    bool ssrfBlocked_ = false;
    bool handleClosing_ = false;
    bool hasError_ = false;
    uint32_t errorCode_ = 0;
    AsyncWinHttpStage expectedStage_ = AsyncWinHttpStage::None;
    bool stageCompleted_ = false;
    uint32_t stageValue_ = 0;
    std::string lastConnectedIp_;
};

} // namespace island::calendar
