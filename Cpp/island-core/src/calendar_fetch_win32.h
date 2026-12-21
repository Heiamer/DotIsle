#pragma once

#include "calendar_sync.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <stop_token>
#include <string_view>
#include <vector>

namespace island::calendar_sync {

namespace detail {

/// 线程安全的原子句柄槽位注册表：通过 std::atomic<void*> 与 acq_rel exchange 确保
/// 工作线程读取与取消线程关停零数据竞争，且每个句柄至多关闭一次。
class AtomicHandleSlotRegistry {
public:
    void registerSlot(std::atomic<void*>* slot) {
        if (!slot) return;
        std::lock_guard<std::mutex> lock(mutex_);
        slots_.push_back(slot);
    }

    [[nodiscard]] void* takeSlot(std::atomic<void*>* slot) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!slot) return nullptr;
        return slot->exchange(nullptr, std::memory_order_acq_rel);
    }

    [[nodiscard]] void* unregisterAndTakeSlot(std::atomic<void*>* slot) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = std::find(slots_.begin(), slots_.end(), slot);
        if (it != slots_.end()) {
            slots_.erase(it);
        }
        if (!slot) return nullptr;
        return slot->exchange(nullptr, std::memory_order_acq_rel);
    }

    [[nodiscard]] std::vector<void*> takeAllSlots() {
        std::vector<void*> toClose;
        std::lock_guard<std::mutex> lock(mutex_);
        toClose.reserve(slots_.size());
        for (std::atomic<void*>* slot : slots_) {
            if (!slot) continue;
            if (void* h = slot->exchange(nullptr, std::memory_order_acq_rel)) {
                toClose.push_back(h);
            }
        }
        return toClose;
    }

private:
    std::mutex mutex_;
    std::vector<std::atomic<void*>*> slots_;
};

} // namespace detail

/// Win32 WinHTTP-based calendar fetch adapter (supports IcsUrl, CalDav, and LocalIcsFile).
/// Reuses a single long-lived WinHTTP session across concurrent and repeated requests,
/// enforces connect/receive timeouts, 4 MiB response body cap, HTTP/HTTPS-only validation,
/// strict manual redirect validation, conditional HTTP 304 caching, cooperative stop_token
/// cancellation, and credential redaction.
/// Must only be invoked on background worker threads; destroy only after all workers exit.
class WinHttpCalendarFetchAdapter final : public ICalendarFetchAdapter {
public:
    WinHttpCalendarFetchAdapter() = default;
    ~WinHttpCalendarFetchAdapter() override;

    WinHttpCalendarFetchAdapter(const WinHttpCalendarFetchAdapter&) = delete;
    WinHttpCalendarFetchAdapter& operator=(const WinHttpCalendarFetchAdapter&) = delete;

    [[nodiscard]] FetchResult fetch(const CalendarSource& source, size_t maxBytes) override;
    [[nodiscard]] FetchResult fetch(const CalendarSource& source, size_t maxBytes,
                                    const FetchCacheValidators& validators) override;
    [[nodiscard]] FetchResult fetch(const CalendarSource& source, size_t maxBytes,
                                    const FetchCacheValidators& validators, std::stop_token stopToken) override;

    /// Immediately closes all in-flight WinHTTP request/connection handles to unblock shutdown.
    void cancelActiveRequests();

    /// Test-only helper restricted to `http://127.0.0.1:` URLs to verify WinHTTP cancellation on a stalled socket.
    [[nodiscard]] FetchResult fetchLoopbackForCancelTest(std::string_view url, std::stop_token stopToken);

private:
    void* ensureSession();
    void registerHandleSlot(std::atomic<void*>* slot);
    void closeHandleSlot(std::atomic<void*>* slot);
    void unregisterAndCloseHandleSlot(std::atomic<void*>* slot);

    friend class ScopedActiveWinHttpHandle;

    std::mutex sessionMutex_;
    void* session_ = nullptr; // opaque handle on Windows

    detail::AtomicHandleSlotRegistry activeHandles_;
};

} // namespace island::calendar_sync
