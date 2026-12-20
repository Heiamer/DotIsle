#include "ai_quota_parser.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

namespace {

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] ai_quota_parser_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testIpv4AndSsrf() {
    using namespace island::ai_quota_parser;
    std::array<uint8_t, 4> ip{};

    CHECK(parseCanonicalIpv4W(L"8.8.8.8", ip) && !isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"1.1.1.1", ip) && !isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"127.0.0.1", ip) && isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"10.0.0.1", ip) && isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"169.254.169.254", ip) && isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"172.16.0.1", ip) && isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"192.168.1.1", ip) && isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"100.64.0.1", ip) && isBlockedIpv4(ip));
    CHECK(parseCanonicalIpv4W(L"224.0.0.1", ip) && isBlockedIpv4(ip));

    // Leading zeros, out-of-range octets, missing/extra dots must fail.
    CHECK(!parseCanonicalIpv4W(L"01.2.3.4", ip));
    CHECK(!parseCanonicalIpv4W(L"256.0.0.1", ip));
    CHECK(!parseCanonicalIpv4W(L"1.2.3", ip));
    CHECK(!parseCanonicalIpv4W(L"1.2.3.4.5", ip));
    CHECK(!parseCanonicalIpv4W(L"", ip));
}

void testIpv6AndSsrf() {
    using namespace island::ai_quota_parser;
    std::array<uint8_t, 16> ip{};

    CHECK(parseIpv6BytesW(L"2606:4700:4700::1111", ip) && !isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"::1", ip) && isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"::", ip) && isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"fe80::1", ip) && isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"fc00::1", ip) && isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"::ffff:127.0.0.1", ip) && isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"::ffff:8.8.8.8", ip) && !isBlockedIpv6(ip));
    CHECK(parseIpv6BytesW(L"2002:7f00:0001::1", ip) && isBlockedIpv6(ip));

    // Zone IDs, double '::', bad hex, trailing colon must fail.
    CHECK(!parseIpv6BytesW(L"fe80::1%eth0", ip));
    CHECK(!parseIpv6BytesW(L"2001::db8::1", ip));
    CHECK(!parseIpv6BytesW(L"2001:db8:zzzz::1", ip));
    CHECK(!parseIpv6BytesW(L":2001:db8::1", ip));
    CHECK(!parseIpv6BytesW(L"", ip));
}

void testStampSecParsing() {
    using namespace island::ai_quota_parser;
    // Numeric seconds and milliseconds.
    CHECK(parseStampSecFromNumber(1700000000.0) == 1700000000LL);
    CHECK(parseStampSecFromNumber(1700000000000.0) == 1700000000LL);
    CHECK(!parseStampSecFromNumber(0.0).has_value());
    CHECK(!parseStampSecFromNumber(-10.0).has_value());
    CHECK(!parseStampSecFromNumber(std::numeric_limits<double>::quiet_NaN()).has_value());
    CHECK(!parseStampSecFromNumber(std::numeric_limits<double>::infinity()).has_value());

    // ISO-8601 UTC string (2026-06-01T00:00:00Z == 1780272000).
    CHECK(parseStampSecFromWide(L"2026-06-01T00:00:00Z") == 1780272000LL);
    CHECK(parseStampSecFromWide(L"2026-06-01 00:00:00") == 1780272000LL);
    CHECK(parseStampSecFromWide(L"1780272000") == 1780272000LL);
    CHECK(parseStampSecFromWide(L"1780272000000") == 1780272000LL);
    CHECK(!parseStampSecFromWide(L"not-a-timestamp").has_value());
    CHECK(!parseStampSecFromWide(L"").has_value());
}

void testCodexAndAntigravityParsers() {
    using namespace island::ai_quota_parser;

    const int64_t nowSec = 1780272000LL;
    const std::string codexJson = R"({
        "limit_id": "codex",
        "primary": {"used_percent": 25.0, "window_minutes": 300, "resets_at": 1780280000},
        "secondary": {"usedPercent": 40.0, "windowDurationMins": 10080, "reset_after_seconds": 3600}
    })";
    const auto codex = parseCodexLimitsJson(codexJson, nowSec, nowSec);
    CHECK(codex.has_value());
    CHECK(codex->metrics.size() == 2u);
    CHECK(std::abs(codex->fiveHour - 75.0) < 0.01);
    CHECK(std::abs(codex->weekly - 60.0) < 0.01);

    // Non-codex limit_id must be ignored.
    CHECK(!parseCodexLimitsJson(R"({"limit_id":"other","primary":{"used_percent":10,"window_minutes":300}})", nowSec,
                                nowSec)
               .has_value());
    // Expired window (resets_at <= nowSec) must be skipped.
    const auto expired = parseCodexLimitsJson(
        R"({"limit_id":"codex","primary":{"used_percent":10,"window_minutes":300,"resets_at":1780271000}})", nowSec,
        nowSec);
    CHECK(expired.has_value() && expired->metrics.empty());
    // Malformed JSON.
    CHECK(!parseCodexLimitsJson("{broken", nowSec, nowSec).has_value());

    // Antigravity groups/buckets format.
    const std::string agGroups = R"({
        "response": {
            "groups": [{
                "displayName": "Gemini",
                "buckets": [
                    {"bucketId": "g-5h", "window": "5h", "remainingFraction": 0.8, "resetTime": "2026-06-01T05:00:00Z"},
                    {"bucketId": "g-wk", "window": "weekly", "remaining_fraction": 0.5},
                    {"bucketId": "g-dis", "disabled": true, "remainingFraction": 0.1},
                    {"bucketId": "g-oob", "remainingFraction": 1.5}
                ]
            }]
        }
    })";
    QuotaReading ag1;
    CHECK(parseAntigravityJsonText(agGroups, ag1));
    CHECK(ag1.metrics.size() == 2u);
    CHECK(std::abs(ag1.fiveHour - 80.0) < 0.01);
    CHECK(std::abs(ag1.weekly - 50.0) < 0.01);

    // Antigravity legacy userStatus fallback format.
    const std::string agLegacy = R"({
        "userStatus": {
            "cascadeModelConfigData": {
                "clientModelConfigs": [
                    {"label": "Claude 4", "quotaInfo": {"remainingFraction": 0.42, "resetTime": 1780280000}}
                ]
            }
        }
    })";
    QuotaReading ag2;
    CHECK(parseAntigravityJsonText(agLegacy, ag2));
    CHECK(ag2.metrics.size() == 1u);
    CHECK(std::abs(ag2.fiveHour - 42.0) < 0.01);

    QuotaReading agBad;
    CHECK(!parseAntigravityJsonText("not json", agBad));
}

} // namespace

int main() {
    testIpv4AndSsrf();
    testIpv6AndSsrf();
    testStampSecParsing();
    testCodexAndAntigravityParsers();
    if (g_failures != 0) {
        std::fprintf(stderr, "ai_quota_parser_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("ai_quota_parser_test: PASS");
    return 0;
}
