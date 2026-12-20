#include "calendar_sync.h"
#include "fuzz_harness.h"

#include <string>

int main() {
    using namespace island::calendar_sync;
    return island::fuzz::runFuzzSuite(
        "calendar", 0xCA1E0DA200000001ULL, 256u,
        [](const std::string& payload) {
            IcsParseOptions opts{};
            opts.windowStartUtcSec = 1700000000;
            opts.windowEndUtcSec = 1700604800;
            opts.maxOccurrencesPerEvent = 32;
            const auto parsed = parseIcsContent(payload, opts);
            (void)parsed;

            const auto link = extractMeetingLink(payload);
            (void)link;
            const auto redacted = redactSensitiveText(payload);
            (void)redacted;
            const auto color = normalizeHexColor(payload);
            (void)color;

            (void)isValidSourceUrl(SourceType::IcsUrl, payload);
            (void)isValidSourceUrl(SourceType::LocalIcsFile, payload);
            (void)isValidSourceUrl(SourceType::CalDav, payload);
            (void)isSafeMeetingUrl(payload);
            (void)resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://calendar.example.com/feed.ics", payload);
        },
        32768u);
}
