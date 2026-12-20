#pragma once

#include "calendar_sync.h"

#include <mutex>
#include <stop_token>
#include <string_view>
#include <vector>

namespace island::calendar_sync {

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
    void registerHandleSlot(void* slot);
    void closeHandleSlot(void* slot);
    void unregisterAndCloseHandleSlot(void* slot);

    friend class ScopedActiveWinHttpHandle;

    std::mutex sessionMutex_;
    void* session_ = nullptr; // opaque handle on Windows

    std::mutex activeHandlesMutex_;
    std::vector<void*> activeHandleSlots_;
};

} // namespace island::calendar_sync
