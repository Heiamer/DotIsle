#pragma once

// DotIsle BLE 电池轮询预算控制、超时取消与 RAII 句柄关闭守卫（纯 C++23 跨平台头文件）
// 职责：
// 1. 将单设备 4 步串行 BLE GATT 同步等待总预算由 3700ms 压降至 <= 1000ms（单步 <= 350ms），整轮 BLE 补盲总预算 <= 1500ms；
// 2. 支持分片等待 + 外部 std::atomic<bool> 取消信号检查；任意步骤超时或被取消时强制调用 op.Cancel()；
// 3. 提供 ClosableGuard<T> RAII 守卫，确保 BluetoothLEDevice / GattDeviceService 在正常返回、早退、超时与异常路径下均严格调用 Close()，杜绝句柄泄漏。

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

namespace island::battery_poll {

inline constexpr int64_t kBleAepEnumBudgetMs = 800;
inline constexpr int64_t kBleGattTotalBudgetMs = 1000;
inline constexpr int64_t kBleGattStepMaxMs = 350;
inline constexpr int64_t kBlePollTotalBudgetMs = 1500;
inline constexpr int64_t kBleWaitSliceMs = 50;

class PollBudget {
public:
    using Clock = std::chrono::steady_clock;

    explicit PollBudget(std::chrono::milliseconds totalBudget,
                        Clock::time_point now = Clock::now()) noexcept
        : deadline_(now + std::max<std::chrono::milliseconds>(totalBudget, std::chrono::milliseconds(0))) {}

    std::chrono::milliseconds remaining(Clock::time_point now = Clock::now()) const noexcept {
        if (now >= deadline_) return std::chrono::milliseconds(0);
        return std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - now);
    }

    bool expired(Clock::time_point now = Clock::now()) const noexcept {
        return now >= deadline_;
    }

    std::chrono::milliseconds nextStepBudget(std::chrono::milliseconds stepCap,
                                             Clock::time_point now = Clock::now()) const noexcept {
        const auto rem = remaining(now);
        if (rem <= std::chrono::milliseconds(0)) return std::chrono::milliseconds(0);
        return std::min(rem, std::max<std::chrono::milliseconds>(stepCap, std::chrono::milliseconds(0)));
    }

private:
    Clock::time_point deadline_;
};

inline bool isCancelled(const std::atomic<bool>* cancelled) noexcept {
    return cancelled != nullptr && cancelled->load(std::memory_order_acquire);
}

/// 通用 RAII Close 守卫：无论早退、超时还是抛出异常，析构时均保证调用一次 close()（且不向外抛异常）。
template <typename CloseFn>
class ScopeCloseGuard {
public:
    explicit ScopeCloseGuard(CloseFn fn) noexcept : fn_(std::move(fn)), active_(true) {}
    ~ScopeCloseGuard() noexcept {
        closeNow();
    }

    ScopeCloseGuard(const ScopeCloseGuard&) = delete;
    ScopeCloseGuard& operator=(const ScopeCloseGuard&) = delete;

    void closeNow() noexcept {
        if (!active_) return;
        active_ = false;
        try {
            fn_();
        } catch (...) {
        }
    }

private:
    CloseFn fn_;
    bool active_ = false;
};

template <typename CloseFn>
ScopeCloseGuard<CloseFn> makeScopeCloseGuard(CloseFn fn) noexcept {
    return ScopeCloseGuard<CloseFn>(std::move(fn));
}

enum class WaitStepStatus {
    Completed,
    Pending,
    Failed,
};

/// 可取消的分片等待：
/// - 在 stepBudget 内以 sliceMs 分片调用 waitSliceFn(slice)；
/// - 一旦返回 Completed 立即成功；若返回 Failed 立即返回 false；
/// - 若收到外部取消信号或超出预算仍未完成，立即调用 cancelFn() 并返回 false。
template <typename WaitSliceFn, typename CancelFn>
bool waitOperationCancellable(std::chrono::milliseconds stepBudget,
                              const std::atomic<bool>* cancelled,
                              WaitSliceFn&& waitSliceFn,
                              CancelFn&& cancelFn,
                              std::chrono::milliseconds sliceMs = std::chrono::milliseconds(kBleWaitSliceMs)) {
    if (isCancelled(cancelled) || stepBudget <= std::chrono::milliseconds(0)) {
        try {
            cancelFn();
        } catch (...) {
        }
        return false;
    }

    const auto stepDeadline = std::chrono::steady_clock::now() + stepBudget;
    const auto safeSlice = std::max<std::chrono::milliseconds>(sliceMs, std::chrono::milliseconds(1));
    for (;;) {
        if (isCancelled(cancelled)) {
            try {
                cancelFn();
            } catch (...) {
            }
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= stepDeadline) {
            try {
                cancelFn();
            } catch (...) {
            }
            return false;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(stepDeadline - now);
        const auto curSlice = std::min(rem, safeSlice);
        const WaitStepStatus st = waitSliceFn(curSlice);
        if (st == WaitStepStatus::Completed) {
            return true;
        }
        if (st == WaitStepStatus::Failed) {
            return false;
        }
    }
}

} // namespace island::battery_poll
