#pragma once

#include "calendar_sync.h"

namespace island::calendar_sync {

/// Win32 WinHTTP-based calendar fetch adapter (supports IcsUrl, CalDav, and LocalIcsFile).
/// Enforces connect/receive timeouts, 4 MiB response body cap, HTTP/HTTPS-only validation,
/// and credential redaction on errors. Must only be invoked on a background worker thread.
class WinHttpCalendarFetchAdapter final : public ICalendarFetchAdapter {
public:
    [[nodiscard]] FetchResult fetch(const CalendarSource& source, size_t maxBytes) override;
};

} // namespace island::calendar_sync
