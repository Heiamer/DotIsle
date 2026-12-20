#pragma once

#include "calendar_sync.h"

#include <mutex>

namespace island::calendar_sync {

/// Win32 WinHTTP-based calendar fetch adapter (supports IcsUrl, CalDav, and LocalIcsFile).
/// Reuses a single long-lived WinHTTP session across concurrent and repeated requests,
/// enforces connect/receive timeouts, 4 MiB response body cap, HTTP/HTTPS-only validation,
/// strict manual redirect validation, conditional HTTP 304 caching, and credential redaction.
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

private:
    void* ensureSession();

    std::mutex sessionMutex_;
    void* session_ = nullptr; // HINTERNET on Windows
};

} // namespace island::calendar_sync
