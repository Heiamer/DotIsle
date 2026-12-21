#include "calendar_sync.h"
#include "../src/calendar_fetch_win32.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>

using namespace island::calendar_sync;

namespace {

int gFailures = 0;

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " << #expr << "\n";                            \
            ++gFailures;                                                                                               \
        }                                                                                                              \
    } while (false)

class MockFetchAdapter final : public ICalendarFetchAdapter {
public:
    std::unordered_map<std::string, FetchResult> responses;
    int callCount = 0;

    FetchResult fetch(const CalendarSource& source, size_t /*maxBytes*/) override {
        ++callCount;
        if (auto it = responses.find(source.id); it != responses.end()) {
            return it->second;
        }
        return FetchResult{false, {}, "not found for " + source.url};
    }
};

// 2026-12-19 10:00:00 UTC
constexpr int64_t kBaseUtc = 1797674400;

void testUnfoldingAndTimezones() {
    const std::string ics = "BEGIN:VCALENDAR\r\n"
                            "VERSION:2.0\r\n"
                            "BEGIN:VEVENT\r\n"
                            "UID:evt-utc-1\r\n"
                            "SUMMARY:DotIsle Release\r\n"
                            "  Review\\, Phase 7\r\n"
                            "DESCRIPTION:Line1\\nJoin here: https://meeting.tencent.com/dm/abc123456\r\n"
                            "LOCATION:Room A\\; Floor 3\r\n"
                            "DTSTART:20261219T100500Z\r\n"
                            "DTEND:20261219T103500Z\r\n"
                            "END:VEVENT\r\n"
                            "BEGIN:VEVENT\r\n"
                            "UID:evt-tzid-1\r\n"
                            "SUMMARY:Shanghai Standup\r\n"
                            "DTSTART;TZID=Asia/Shanghai:20261219T180500\r\n"
                            "DURATION:PT30M\r\n"
                            "END:VEVENT\r\n"
                            "BEGIN:VEVENT\r\n"
                            "UID:evt-allday-1\r\n"
                            "SUMMARY:Company Holiday\r\n"
                            "DTSTART;VALUE=DATE:20261219\r\n"
                            "END:VEVENT\r\n"
                            "BEGIN:VEVENT\r\n"
                            "UID:evt-cancelled\r\n"
                            "SUMMARY:Cancelled Sync\r\n"
                            "STATUS:CANCELLED\r\n"
                            "DTSTART:20261219T101000Z\r\n"
                            "END:VEVENT\r\n"
                            "END:VCALENDAR\r\n";

    IcsParseOptions opts;
    opts.localUtcOffsetSec = 8 * 3600;
    const auto res = parseIcsContent(ics, opts);
    CHECK(res.events.size() == 3);

    CHECK(res.events[0].uid == "evt-utc-1");
    CHECK(res.events[0].summary == "DotIsle Release Review, Phase 7");
    CHECK(res.events[0].location == "Room A; Floor 3");
    CHECK(res.events[0].startUtcSec == kBaseUtc + 5 * 60);
    CHECK(res.events[0].endUtcSec == kBaseUtc + 35 * 60);
    CHECK(!res.events[0].allDay);
    CHECK(res.events[0].meetingUrl == "https://meeting.tencent.com/dm/abc123456");
    CHECK(res.events[0].meetingPlatform == "腾讯会议");

    // 18:05 Asia/Shanghai == 10:05 UTC
    CHECK(res.events[1].uid == "evt-tzid-1");
    CHECK(res.events[1].startUtcSec == kBaseUtc + 5 * 60);
    CHECK(res.events[1].endUtcSec == kBaseUtc + 35 * 60);

    CHECK(res.events[2].uid == "evt-allday-1");
    CHECK(res.events[2].allDay);
    CHECK(res.events[2].endUtcSec - res.events[2].startUtcSec == 86400);
}

void testRRuleDailyAndWeekly() {
    // 2026-12-14 is Monday (09:00 UTC = 1797238800)
    const int64_t mon9Utc = 1797238800;
    const std::string ics = "BEGIN:VCALENDAR\r\n"
                            "BEGIN:VEVENT\r\n"
                            "UID:daily-standup\r\n"
                            "SUMMARY:Daily Sync\r\n"
                            "DTSTART:20261214T090000Z\r\n"
                            "DTEND:20261214T091500Z\r\n"
                            "RRULE:FREQ=DAILY;COUNT=4\r\n"
                            "END:VEVENT\r\n"
                            "BEGIN:VEVENT\r\n"
                            "UID:weekday-scrum\r\n"
                            "SUMMARY:Weekday Scrum\r\n"
                            "DTSTART:20261214T093000Z\r\n"
                            "DTEND:20261214T094500Z\r\n"
                            "RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR;COUNT=3\r\n"
                            "END:VEVENT\r\n"
                            "END:VCALENDAR\r\n";

    IcsParseOptions opts;
    opts.localUtcOffsetSec = 0;
    opts.windowStartUtcSec = mon9Utc;
    opts.windowEndUtcSec = mon9Utc + 7 * 86400;
    const auto res = parseIcsContent(ics, opts);

    int dailyCount = 0;
    int weeklyCount = 0;
    for (const auto& ev : res.events) {
        if (ev.uid == "daily-standup") ++dailyCount;
        if (ev.uid == "weekday-scrum") ++weeklyCount;
    }
    CHECK(dailyCount == 4);
    CHECK(weeklyCount == 3);
}

void testVTodoAndMeetingPlatforms() {
    const std::string ics = "BEGIN:VCALENDAR\r\n"
                            "BEGIN:VTODO\r\n"
                            "UID:todo-1\r\n"
                            "SUMMARY:Ship Step 7 PR\r\n"
                            "DUE:20261219T120000Z\r\n"
                            "PRIORITY:1\r\n"
                            "STATUS:NEEDS-ACTION\r\n"
                            "END:VTODO\r\n"
                            "BEGIN:VTODO\r\n"
                            "UID:todo-done\r\n"
                            "SUMMARY:Already Finished\r\n"
                            "STATUS:COMPLETED\r\n"
                            "END:VTODO\r\n"
                            "END:VCALENDAR\r\n";

    const auto res = parseIcsContent(ics);
    CHECK(res.todos.size() == 2);
    CHECK(res.todos[0].uid == "todo-1");
    CHECK(!res.todos[0].completed);
    CHECK(res.todos[0].hasDue);
    CHECK(res.todos[0].priority == 1);
    CHECK(res.todos[1].completed);

    // Meeting link extraction across all supported platforms
    auto zoom = extractMeetingLink("Join Zoom: https://us02web.zoom.us/j/123456789?pwd=xyz");
    CHECK(zoom && zoom->platform == "Zoom");
    auto teams = extractMeetingLink("https://teams.microsoft.com/l/meetup-join/19%3ameeting");
    CHECK(teams && teams->platform == "Teams");
    auto tencent = extractMeetingLink("腾讯会议：https://meeting.tencent.com/dm/888999");
    CHECK(tencent && tencent->platform == "腾讯会议");
    auto feishu = extractMeetingLink("飞书会议 https://vc.feishu.cn/j/99887766");
    CHECK(feishu && feishu->platform == "飞书会议");
    auto ding = extractMeetingLink("钉钉会议 https://meeting.dingtalk.com/j/112233");
    CHECK(ding && ding->platform == "钉钉会议");
    auto gmeet = extractMeetingLink("Google Meet: https://meet.google.com/abc-defg-hij");
    CHECK(gmeet && gmeet->platform == "Google Meet");

    // Non-HTTPS or unsafe meeting links must be rejected
    CHECK(!extractMeetingLink("http://zoom.us/j/123456").has_value());
    CHECK(!isSafeMeetingUrl("javascript:alert(1)"));
    CHECK(!isSafeMeetingUrl("file:///C:/Windows/System32/calc.exe"));
    CHECK(!isSafeMeetingUrl("https://user:pass@zoom.us/j/123"));
}

void testUrlAndPathSecurityValidation() {
    // Valid URLs / paths (strictly public HTTPS without userinfo)
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://calendar.example.com/work.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://calendar.example.com:8443/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://[2606:2800:220:1:248:1893:25c8:1946]:8443/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::CalDav, "https://caldav.icloud.com/12345/calendars/home/"));
    CHECK(isValidSourceUrl(SourceType::LocalIcsFile, "C:\\Users\\Alice\\calendar.ics"));
    CHECK(isValidSourceUrl(SourceType::LocalIcsFile, "/tmp/team-schedule.ics"));

    // Non-HTTPS schemes (http, ftp, data, file) and userinfo (@) must all be rejected
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "http://calendar.example.com:8080/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "http://caldav.icloud.com/12345/calendars/home/"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "HTTP://caldav.example.com/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "http://alice:secret@calendar.example.com/work.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "https://user:pass@caldav.example.com/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://token@calendar.example.com/work.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "ftp://calendar.example.com/work.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "data:text/calendar,BEGIN:VCALENDAR"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "data://text/calendar;base64,QkVHSU4="));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://printer.local/cal.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "https://caldav.corp.internal/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://metadata.google.internal/computeMetadata/v1/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://metadata.goog/computeMetadata/v1/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://instance-data/latest/meta-data/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://a..example.com/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://.example.com/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://192.0.2.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://198.18.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://198.51.100.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://203.0.113.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://224.0.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://255.255.255.255/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[ff02::1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[fec0::1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::127.0.0.1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[2002:7f00:0001::1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[64:ff9b::10.0.0.1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[2606:2800:220:1:248:1893:25c8:1946%25eth0]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://127.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://0x7f.0.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://0177.0x0.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://0x/feed.ics"));

    // SSRF targets (loopback, unspecified, link-local / cloud metadata, ULA IPv6, obfuscated IPs) must be rejected
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://localhost/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://localhost:8443/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://LOCALHOST./feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://sub.localhost/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "https://api.localhost:8443/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "http://127.0.0.1:8080/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://127.0.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "https://127.255.0.1:8443/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://0.0.0.0/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://169.254.169.254/latest/meta-data/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "http://169.254.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "https://[::1]:8443/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[0:0:0:0:0:0:0:1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[fe80::1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[fe80::1%25eth0]:8443/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[fc00::1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[fd12:3456:789a::1]:443/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::ffff:127.0.0.1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::ffff:169.254.169.254]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://2130706433/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://0x7f000001/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://0177.0.0.1/feed.ics"));

    // RFC 1918 private IPv4, CGNAT, and IPv4-mapped IPv6 private ranges must be rejected
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://10.0.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "http://10.255.255.254/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://172.16.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://172.31.255.254/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://192.168.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "https://192.168.1.10:8443/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://100.64.0.1/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://100.127.255.254/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::ffff:10.0.0.1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::ffff:172.16.0.1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::ffff:192.168.1.1]/feed.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://[::ffff:100.64.0.1]/feed.ics"));

    // Adjacent public IPv4 ranges must remain allowed
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://11.0.0.1/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://172.15.0.1/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://172.32.0.1/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://192.167.1.1/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://100.63.0.1/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://100.128.0.1/feed.ics"));

    // Redirect target resolution & validation (relative paths, fragment stripping, downgrade/SSRF blocking)
    {
        auto r1 =
            resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/v1/feed.ics", "/v2/cal.ics#sec");
        CHECK(r1.has_value() && *r1 == "https://cal.example.com/v2/cal.ics");

        auto r2 = resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/v1/feed.ics",
                                                "next.ics?k=1#frag");
        CHECK(r2.has_value() && *r2 == "https://cal.example.com/v1/next.ics?k=1");

        auto r3 = resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/v1/feed.ics",
                                                "//cdn.example.com/cal.ics");
        CHECK(r3.has_value() && *r3 == "https://cdn.example.com/cal.ics");

        // Block HTTPS -> HTTP downgrade
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "http://cal.example.com/feed.ics")
                   .has_value());
        // Block loopback, metadata, RFC 1918, CGNAT, and non-HTTP schemes
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://127.0.0.1/internal.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://169.254.169.254/latest/meta-data/")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://10.0.0.5/private.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://192.168.1.1/private.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://100.64.0.1/cgnat.ics")
                   .has_value());
        CHECK(
            !resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics", "file:///etc/passwd")
                 .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "ftp://cal.example.com/feed.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://user:pass@cal.example.com/feed.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://svc.internal/feed.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics",
                                             "https://printer.local/feed.ics")
                   .has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics", "").has_value());
        CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/feed.ics", "#only-frag")
                   .has_value());
    }

    // Engine rejects credential-bearing HTTP source configs
    {
        CalendarSyncEngine engine;
        CalendarSource httpCreds;
        httpCreds.id = "http-creds";
        httpCreds.type = SourceType::IcsUrl;
        httpCreds.url = "http://calendar.example.com/private.ics";
        httpCreds.username = "alice";
        httpCreds.credentialRef = "${DOTISLE_PASS}";
        CHECK(!engine.addOrUpdateSource(httpCreds));

        CalendarSource httpCalDav;
        httpCalDav.id = "http-caldav";
        httpCalDav.type = SourceType::CalDav;
        httpCalDav.url = "http://caldav.example.com/dav/";
        CHECK(!engine.addOrUpdateSource(httpCalDav));
    }

    // Invalid URLs / schemes / path traversal
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "javascript:alert(1)"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "file:///etc/passwd"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://calendar.example.com/a b.ics"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "https://calendar.example.com/\r\nX-Inject: 1"));
    CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "../secret.ics"));
    CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "C:\\Users\\..\\Windows\\evil.ics"));
    CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "\\\\fileserver\\share\\cal.ics"));
    CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "//fileserver/share/cal.ics"));
    CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "/tmp/not-a-calendar.txt"));
    CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "file:///tmp/a.ics"));

    // Credential redaction
    const std::string redacted = redactSensitiveText(
        "GET https://alice:supersecret@caldav.example.com/dav?token=tok123&password=p456&secret=sec789 "
        "Authorization: Basic dXNlcjpwYXNz\r\nfailed");
    CHECK(redacted.find("supersecret") == std::string::npos);
    CHECK(redacted.find("tok123") == std::string::npos);
    CHECK(redacted.find("p456") == std::string::npos);
    CHECK(redacted.find("sec789") == std::string::npos);
    CHECK(redacted.find("dXNlcjpwYXNz") == std::string::npos);
    CHECK(redacted.find("***") != std::string::npos);
}

void testEngineReminderWindowDismissSnoozeAndSources() {
    auto mock = std::make_shared<MockFetchAdapter>();
    mock->responses["work"] = FetchResult{
        true,
        "BEGIN:VCALENDAR\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:mtg-design\r\n"
        "SUMMARY:DotIsle Architecture Sync\r\n"
        "LOCATION:https://vc.feishu.cn/j/55667788\r\n"
        "DTSTART:20261219T100530Z\r\n"
        "DTEND:20261219T103530Z\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:mtg-later\r\n"
        "SUMMARY:Afternoon Demo\r\n"
        "DTSTART:20261219T140000Z\r\n"
        "DTEND:20261219T150000Z\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VTODO\r\n"
        "UID:todo-review\r\n"
        "SUMMARY:Verify 2x HiDPI Previews\r\n"
        "STATUS:NEEDS-ACTION\r\n"
        "END:VTODO\r\n"
        "END:VCALENDAR\r\n",
        {},
    };

    CalendarSyncEngine engine(mock);
    CalendarSource badSrc;
    badSrc.id = "bad";
    badSrc.type = SourceType::LocalIcsFile;
    badSrc.url = "../../etc/passwd.ics";
    std::string err;
    CHECK(!engine.addOrUpdateSource(badSrc, &err));
    CHECK(!err.empty());

    CalendarSource work;
    work.id = "work";
    work.name = "工作日程";
    work.type = SourceType::IcsUrl;
    work.url = "https://calendar.example.com/work.ics";
    work.enabled = true;
    CHECK(engine.addOrUpdateSource(work));
    CHECK(engine.shouldSync(kBaseUtc));

    const size_t synced = engine.syncNow(kBaseUtc, 8 * 3600);
    CHECK(synced == 1);
    CHECK(!engine.shouldSync(kBaseUtc + 60)); // within 30 min interval

    // At kBaseUtc (10:00:00Z), mtg-design starts at 10:05:30Z -> 330s -> "05:30"
    auto snap = engine.buildSnapshot(kBaseUtc, 8 * 3600);
    CHECK(snap.upcomingEvents.size() == 2);
    CHECK(snap.pendingTodos.size() == 1);
    CHECK(snap.activeReminder.has_value());
    CHECK(snap.activeReminder->uid == "mtg-design");
    CHECK(snap.activeReminder->secondsUntilStart == 330);
    CHECK(snap.activeReminder->countdownText == "05:30");
    CHECK(snap.activeReminder->meetingPlatform == "飞书会议");
    CHECK(engine.findSafeMeetingUrl(snap.activeReminder->occurrenceId).has_value());

    // Snooze for 2 minutes (120s)
    CHECK(engine.dismissReminder(snap.activeReminder->occurrenceId, 120, kBaseUtc));
    auto snapSnoozed = engine.buildSnapshot(kBaseUtc + 60, 8 * 3600);
    CHECK(!snapSnoozed.activeReminder.has_value());

    // After snooze expires (at +130s, 200s remaining = "03:20"), reminder reappears
    auto snapAfterSnooze = engine.buildSnapshot(kBaseUtc + 130, 8 * 3600);
    CHECK(snapAfterSnooze.activeReminder.has_value());
    CHECK(snapAfterSnooze.activeReminder->countdownText == "03:20");

    // Permanent dismiss
    CHECK(engine.dismissReminder(snapAfterSnooze.activeReminder->occurrenceId, 0, kBaseUtc + 130));
    CHECK(!engine.buildSnapshot(kBaseUtc + 200, 8 * 3600).activeReminder.has_value());

    // Local todo check-off
    CHECK(engine.toggleTodoCompleted("todo-review", true));
    CHECK(engine.buildSnapshot(kBaseUtc, 8 * 3600).pendingTodos.empty());
    CHECK(engine.toggleTodoCompleted("todo-review", false));
    CHECK(engine.buildSnapshot(kBaseUtc, 8 * 3600).pendingTodos.size() == 1);

    // Disable & remove source
    CHECK(engine.setSourceEnabled("work", false));
    CHECK(engine.buildSnapshot(kBaseUtc, 8 * 3600).upcomingEvents.empty());
    CHECK(engine.removeSource("work"));
    CHECK(engine.config().sources.empty());
}

void testLocalFileAdapterAndLosslessSettingsJson() {
    const auto tempDir = std::filesystem::temp_directory_path() / "dotisle_calendar_sync_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    // 1. Test local .ics file adapter
    const auto icsPath = tempDir / "local.ics";
    {
        std::ofstream ofs(icsPath, std::ios::binary);
        ofs << "BEGIN:VCALENDAR\r\n"
            << "BEGIN:VEVENT\r\n"
            << "UID:local-evt-1\r\n"
            << "SUMMARY:Local ICS Meeting\r\n"
            << "DTSTART:20261219T100200Z\r\n"
            << "DTEND:20261219T103000Z\r\n"
            << "END:VEVENT\r\n"
            << "END:VCALENDAR\r\n";
    }
    CalendarSyncEngine engine;
    CalendarSource localSrc;
    localSrc.id = "local-1";
    localSrc.name = "本地日历";
    localSrc.type = SourceType::LocalIcsFile;
    localSrc.url = icsPath.string();
    CHECK(engine.addOrUpdateSource(localSrc));
    CHECK(engine.syncNow(kBaseUtc, 8 * 3600) == 1);
    auto snap = engine.buildSnapshot(kBaseUtc, 8 * 3600);
    CHECK(snap.activeReminder.has_value());
    CHECK(snap.activeReminder->countdownText == "02:00");

    // 2. Test lossless settings.json persistence
    const auto settingsPath = tempDir / "settings.json";
    {
        std::ofstream ofs(settingsPath, std::ios::binary);
        ofs << "{\n"
            << "  \"CustomUnknownField\": \"keep-me\",\n"
            << "  \"IslandOpacity\": 88\n"
            << "}\n";
    }

    CalendarSyncConfig cfg;
    cfg.enabled = true;
    cfg.reminderLeadMinutes = 15;
    cfg.syncIntervalMinutes = 60;
    cfg.todayOnly = true;
    cfg.showTodos = false;
    cfg.oneClickJoinEnabled = true;
    CalendarSource s1;
    s1.id = "cal-work";
    s1.name = "飞书工作日历";
    s1.type = SourceType::CalDav;
    s1.url = "https://caldav.example.com/work/";
    s1.colorHex = "#10B981";
    s1.username = "alice@example.com";
    s1.credentialRef = "${DOTISLE_CALDAV_PASS}";
    cfg.sources.push_back(s1);
    cfg.sources.push_back(localSrc);

    CHECK(saveConfigToSettingsJson(settingsPath, cfg));

    // Verify unknown keys are preserved
    std::ifstream ifs(settingsPath, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string raw = oss.str();
    CHECK(raw.find("\"CustomUnknownField\": \"keep-me\"") != std::string::npos);
    CHECK(raw.find("\"IslandOpacity\": 88") != std::string::npos);

    CalendarSyncConfig loaded;
    CHECK(loadConfigFromSettingsJson(settingsPath, loaded));
    CHECK(loaded.enabled == cfg.enabled);
    CHECK(loaded.reminderLeadMinutes == 15);
    CHECK(loaded.syncIntervalMinutes == 60);
    CHECK(loaded.todayOnly == true);
    CHECK(loaded.showTodos == false);
    CHECK(loaded.sources.size() == 2);
    CHECK(loaded.sources[0].id == "cal-work");
    CHECK(loaded.sources[0].type == SourceType::CalDav);
    CHECK(loaded.sources[0].username == "alice@example.com");
    CHECK(loaded.sources[0].credentialRef == "${DOTISLE_CALDAV_PASS}");
    CHECK(loaded.sources[1].type == SourceType::LocalIcsFile);
    CHECK(loaded.sources[1].url == localSrc.url);

    std::filesystem::remove_all(tempDir, ec);
}

void testConcurrentFetchAndHttp304Caching() {
    class ConcurrentAnd304Adapter final : public ICalendarFetchAdapter {
    public:
        std::atomic<int> inFlight{0};
        std::atomic<int> maxInFlight{0};
        std::atomic<int> callCount{0};
        std::mutex mu;
        std::unordered_map<std::string, FetchCacheValidators> seenValidators;
        bool return304OnMatchingEtag = true;

        FetchResult fetch(const CalendarSource& source, size_t maxBytes) override {
            return fetch(source, maxBytes, FetchCacheValidators{});
        }

        FetchResult fetch(const CalendarSource& source, size_t /*maxBytes*/,
                          const FetchCacheValidators& validators) override {
            const int cur = inFlight.fetch_add(1) + 1;
            int prevMax = maxInFlight.load();
            while (cur > prevMax && !maxInFlight.compare_exchange_weak(prevMax, cur)) {}
            ++callCount;
            {
                std::lock_guard<std::mutex> lock(mu);
                seenValidators[source.id] = validators;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            inFlight.fetch_sub(1);

            const std::string expectedEtag = "\"etag-" + source.id + "\"";
            const std::string expectedLm = "Sat, 19 Dec 2026 09:00:00 GMT";
            if (return304OnMatchingEtag && validators.etag == expectedEtag) {
                FetchResult r;
                r.ok = true;
                r.notModified = true;
                r.etag = expectedEtag;
                r.lastModified = expectedLm;
                return r;
            }

            FetchResult r;
            r.ok = true;
            r.etag = expectedEtag;
            r.lastModified = expectedLm;
            r.body = "BEGIN:VCALENDAR\r\n"
                     "BEGIN:VEVENT\r\n"
                     "UID:evt-" +
                     source.id +
                     "\r\n"
                     "SUMMARY:Meeting " +
                     source.id +
                     "\r\n"
                     "DTSTART:20261219T100500Z\r\n"
                     "DTEND:20261219T103500Z\r\n"
                     "END:VEVENT\r\n"
                     "BEGIN:VTODO\r\n"
                     "UID:todo-" +
                     source.id +
                     "\r\n"
                     "SUMMARY:Task " +
                     source.id +
                     "\r\n"
                     "STATUS:NEEDS-ACTION\r\n"
                     "END:VTODO\r\n"
                     "END:VCALENDAR\r\n";
            return r;
        }
    };

    auto adapter = std::make_shared<ConcurrentAnd304Adapter>();
    CalendarSyncEngine engine(adapter);
    for (int i = 0; i < 4; ++i) {
        CalendarSource s;
        s.id = "src-" + std::to_string(i);
        s.name = "Source " + std::to_string(i);
        s.type = SourceType::IcsUrl;
        s.url = "https://calendar.example.com/feed-" + std::to_string(i) + ".ics";
        s.enabled = true;
        CHECK(engine.addOrUpdateSource(s));
    }

    // 1. Concurrent fetch across 4 sources (each sleeps 120ms): must complete well under sequential 480ms
    const auto t0 = std::chrono::steady_clock::now();
    const size_t synced1 = engine.syncNow(kBaseUtc, 8 * 3600);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(synced1 == 4);
    CHECK(adapter->maxInFlight.load() >= 2);
    CHECK(elapsedMs < 400);

    const auto snap1 = engine.buildSnapshot(kBaseUtc, 8 * 3600);
    CHECK(snap1.upcomingEvents.size() == 4);
    CHECK(snap1.pendingTodos.size() == 4);

    // 2. Second sync sends stored ETag / Last-Modified and receives HTTP 304:
    // cached events & todos must be preserved and lastSyncTime updated without reparsing.
    const size_t synced2 = engine.syncNow(kBaseUtc + 1800, 8 * 3600);
    CHECK(synced2 == 4);
    for (int i = 0; i < 4; ++i) {
        const std::string id = "src-" + std::to_string(i);
        CHECK(adapter->seenValidators[id].etag == "\"etag-" + id + "\"");
        CHECK(adapter->seenValidators[id].lastModified == "Sat, 19 Dec 2026 09:00:00 GMT");
    }
    const auto snap2 = engine.buildSnapshot(kBaseUtc, 8 * 3600);
    CHECK(snap2.upcomingEvents.size() == 4);
    CHECK(snap2.pendingTodos.size() == 4);
    CHECK(snap2.lastGlobalSyncTime == kBaseUtc + 1800);
    for (const auto& s : snap2.config.sources) {
        CHECK(s.lastSyncTime == kBaseUtc + 1800);
        CHECK(s.eventCount == 1);
        CHECK(s.todoCount == 1);
    }

    // 3. Pre-parsed payload path swaps vectors directly without needing raw icsBody
    CalendarSyncEngine::SourceFetchPayload preParsed;
    preParsed.sourceId = "src-0";
    preParsed.ok = true;
    preParsed.hasParsed = true;
    CalendarEvent ev;
    ev.uid = "preparsed-evt";
    ev.occurrenceId = "preparsed-evt@" + std::to_string(kBaseUtc + 300);
    ev.summary = "Preparsed Meeting";
    ev.startUtcSec = kBaseUtc + 300;
    ev.endUtcSec = kBaseUtc + 1800;
    preParsed.parsed.events.push_back(ev);
    std::vector<CalendarSyncEngine::SourceFetchPayload> batch;
    batch.push_back(std::move(preParsed));
    CHECK(engine.applyFetchedPayloads(std::move(batch), kBaseUtc + 3600, 8 * 3600) == 1);
    const auto snap3 = engine.buildSnapshot(kBaseUtc, 8 * 3600);
    bool foundPreparsed = false;
    for (const auto& item : snap3.upcomingEvents) {
        if (item.uid == "preparsed-evt" && item.sourceName == "Source 0") foundPreparsed = true;
    }
    CHECK(foundPreparsed);
}

void testValarmAndMalformedIcsStability() {
    // 1. VALARM must NOT overwrite enclosing VEVENT SUMMARY / DESCRIPTION / DURATION,
    //    and extreme / negative-overflow / malformed TRIGGER values must safely degrade.
    {
        const std::string ics = "BEGIN:VCALENDAR\r\n"
                                "BEGIN:VEVENT\r\n"
                                "UID:valarm-iso-1\r\n"
                                "SUMMARY:Quarterly Architecture Review\r\n"
                                "DESCRIPTION:Main agenda https://meet.google.com/abc-defg-hij\r\n"
                                "DTSTART:20261219T100500Z\r\n"
                                "DURATION:PT45M\r\n"
                                "BEGIN:VALARM\r\n"
                                "ACTION:DISPLAY\r\n"
                                "SUMMARY:ALARM OVERWRITE ATTEMPT\r\n"
                                "DESCRIPTION:ALARM DESC OVERWRITE\r\n"
                                "DURATION:PT5M\r\n"
                                "REPEAT:3\r\n"
                                "TRIGGER:-PT15M\r\n"
                                "END:VALARM\r\n"
                                "BEGIN:VALARM\r\n"
                                "ACTION:DISPLAY\r\n"
                                "TRIGGER;RELATED=END:-P2147483647W\r\n"
                                "DURATION:-PT10M\r\n"
                                "REPEAT:999999999\r\n"
                                "END:VALARM\r\n"
                                "BEGIN:VALARM\r\n"
                                "ACTION:DISPLAY\r\n"
                                "TRIGGER;VALUE=DATE-TIME:20261219T095500Z\r\n"
                                "END:VALARM\r\n"
                                "BEGIN:VALARM\r\n"
                                "ACTION:DISPLAY\r\n"
                                "TRIGGER;VALUE=DATE-TIME:99999999T999999Z\r\n"
                                "END:VALARM\r\n"
                                "END:VEVENT\r\n"
                                // Unclosed VALARM inside VEVENT must recover cleanly on END:VEVENT
                                "BEGIN:VEVENT\r\n"
                                "UID:valarm-unclosed\r\n"
                                "SUMMARY:Unclosed Alarm Event\r\n"
                                "DTSTART:20261219T110000Z\r\n"
                                "DTEND:20261219T113000Z\r\n"
                                "BEGIN:VALARM\r\n"
                                "SUMMARY:Truncated Alarm Title\r\n"
                                "TRIGGER:-P999999999D\r\n"
                                "END:VEVENT\r\n"
                                "END:VCALENDAR\r\n";

        const auto res = parseIcsContent(ics);
        CHECK(res.events.size() == 2);
        CHECK(res.events[0].uid == "valarm-iso-1");
        CHECK(res.events[0].summary == "Quarterly Architecture Review");
        CHECK(res.events[0].description == "Main agenda https://meet.google.com/abc-defg-hij");
        CHECK(res.events[0].endUtcSec - res.events[0].startUtcSec == 45 * 60);
        CHECK(res.events[0].meetingPlatform == "Google Meet");

        CHECK(res.events[1].uid == "valarm-unclosed");
        CHECK(res.events[1].summary == "Unclosed Alarm Event");
        CHECK(res.events[1].endUtcSec - res.events[1].startUtcSec == 30 * 60);
    }

    // 2. Deeply nested BEGIN:VALARM / BEGIN:VEVENT must be bounded and never crash
    {
        std::string deep = "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:deep-1\r\nSUMMARY:Outer\r\n"
                           "DTSTART:20261219T100000Z\r\nDTEND:20261219T103000Z\r\n";
        for (int i = 0; i < 400; ++i) {
            deep += "BEGIN:VALARM\r\nTRIGGER:-PT5M\r\n";
        }
        deep += "SUMMARY:InnerPoison\r\n";
        for (int i = 0; i < 400; ++i) {
            deep += "END:VALARM\r\n";
        }
        deep += "END:VEVENT\r\n";
        for (int i = 0; i < 400; ++i) {
            deep += "BEGIN:VEVENT\r\n";
        }
        for (int i = 0; i < 400; ++i) {
            deep += "END:VEVENT\r\n";
        }
        deep += "BEGIN:VEVENT\r\nUID:after-deep\r\nSUMMARY:Still Alive\r\n"
                "DTSTART:20261219T120000Z\r\nDTEND:20261219T123000Z\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";

        const auto res = parseIcsContent(deep);
        CHECK(res.events.size() == 2);
        CHECK(res.events[0].uid == "deep-1");
        CHECK(res.events[0].summary == "Outer");
        CHECK(res.events[1].uid == "after-deep");
        CHECK(res.events[1].summary == "Still Alive");
    }

    // 3. UTF-8 BOM, invalid UTF-8 bytes, embedded NUL, bare CR, super-long folded lines,
    //    malformed dates/timezones, and adversarial RRULEs
    {
        std::string ics;
        // Double UTF-8 BOM + bare CR + folded super-long description
        ics += "\xEF\xBB\xBF\xEF\xBB\xBF";
        ics += "BEGIN:VCALENDAR\r";
        ics += "BEGIN:VEVENT\r";
        ics += "UID:bom-nul-long\r";
        ics += "SUMMARY:BOM\xFF\xFE";
        ics.push_back('\0');
        ics += "Safe\r";
        ics += "DESCRIPTION:Start";
        for (int i = 0; i < 1200; ++i) {
            ics += "\r\n ";
            ics.append(100, 'A');
        }
        ics += "\r\nDTSTART;TZID=\"UTC+14:30\":20261219T180500\r\n"; // invalid TZID -> fallback to localUtcOffsetSec
        ics += "DTEND:20261219T103500Z\r\n";
        ics += "END:VEVENT\r\n";
        // Invalid calendar dates (Feb 31, non-leap Feb 29, trailing garbage) must be rejected
        ics += "BEGIN:VEVENT\r\nUID:bad-feb31\r\nDTSTART:20260231T100000Z\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:bad-feb29\r\nDTSTART:20250229T100000Z\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:bad-trail\r\nDTSTART:20261219T100000X\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:bad-date\r\nDTSTART;VALUE=DATE:20261219GARBAGE\r\nEND:VEVENT\r\n";
        // Adversarial RRULEs: sub-daily, zero/negative interval, zero count, invalid BYDAY, unbounded far-past DAILY
        ics += "BEGIN:VEVENT\r\nUID:rr-secondly\r\nDTSTART:20261219T100000Z\r\n"
               "RRULE:FREQ=SECONDLY;INTERVAL=1\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:rr-zero-int\r\nDTSTART:20261219T100000Z\r\n"
               "RRULE:FREQ=DAILY;INTERVAL=0\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:rr-neg-int\r\nDTSTART:20261219T100000Z\r\n"
               "RRULE:FREQ=DAILY;INTERVAL=-5\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:rr-zero-cnt\r\nDTSTART:20261219T100000Z\r\n"
               "RRULE:FREQ=DAILY;COUNT=0\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:rr-bad-byday\r\nDTSTART:20261219T100000Z\r\n"
               "RRULE:FREQ=WEEKLY;BYDAY=XX,YY\r\nEND:VEVENT\r\n";
        ics += "BEGIN:VEVENT\r\nUID:rr-far-past\r\nDTSTART:19900101T100000Z\r\n"
               "RRULE:FREQ=DAILY\r\nEND:VEVENT\r\n";
        // Truncated VEVENT at EOF
        ics += "BEGIN:VEVENT\r\nUID:truncated\r\nDTSTART:20261219T100000Z\r\n";

        IcsParseOptions opts;
        opts.localUtcOffsetSec = 8 * 3600;
        opts.windowStartUtcSec = kBaseUtc;
        opts.windowEndUtcSec = kBaseUtc + 3 * 86400;
        opts.maxOccurrencesPerEvent = 16;

        const auto res = parseIcsContent(ics, opts);
        // bom-nul-long + 5 degraded single-occurrence invalid-rrule events + 3 bounded far-past occurrences = 9
        bool sawBomEvent = false;
        bool sawBadDate = false;
        int farPastCount = 0;
        int zeroIntCount = 0;
        for (const auto& ev : res.events) {
            if (ev.uid == "bom-nul-long") {
                sawBomEvent = true;
                CHECK(ev.description.size() <= 64u * 1024u);
                CHECK(ev.startUtcSec == kBaseUtc + 5 * 60);
            }
            if (ev.uid == "bad-feb31" || ev.uid == "bad-feb29" || ev.uid == "bad-trail" || ev.uid == "bad-date" ||
                ev.uid == "truncated") {
                sawBadDate = true;
            }
            if (ev.uid == "rr-far-past") ++farPastCount;
            if (ev.uid == "rr-zero-int") ++zeroIntCount;
        }
        CHECK(sawBomEvent);
        CHECK(!sawBadDate);
        CHECK(farPastCount >= 1 && farPastCount <= 4);
        CHECK(zeroIntCount == 1);
    }

    // 4. Empty input safely degrades
    {
        const auto emptyRes = parseIcsContent("");
        CHECK(emptyRes.events.empty());
        CHECK(emptyRes.todos.empty());
    }
}

void testCalDavXmlParsingAndDegradation() {
    // 1. Valid CalDAV multistatus XML with entity-escaped ICS, CDATA ICS, and empty/self-closing nodes
    {
        const std::string xml =
            "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
            "<D:multistatus xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">\r\n"
            "  <D:response>\r\n"
            "    <D:propstat><D:prop>\r\n"
            "      <C:calendar-data/>\r\n"
            "      <C:calendar-data></C:calendar-data>\r\n"
            "      <C:calendar-data>BEGIN:VCALENDAR&#13;&#10;"
            "BEGIN:VEVENT&#13;&#10;"
            "UID:caldav-xml-1&#13;&#10;"
            "SUMMARY:Design &amp; Security &lt;Review&gt;&#13;&#10;"
            "DTSTART:20261219T100500Z&#13;&#10;"
            "DTEND:20261219T103500Z&#13;&#10;"
            "END:VEVENT&#13;&#10;"
            "END:VCALENDAR</C:calendar-data>\r\n"
            "    </D:prop></D:propstat>\r\n"
            "  </D:response>\r\n"
            "  <D:response>\r\n"
            "    <D:propstat><D:prop>\r\n"
            "      <cal:calendar-data xmlns:cal=\"urn:ietf:params:xml:ns:caldav\"><![CDATA[BEGIN:VCALENDAR\r\n"
            "BEGIN:VEVENT\r\n"
            "UID:caldav-cdata-2\r\n"
            "SUMMARY:CDATA Sync\r\n"
            "DTSTART:20261219T110000Z\r\n"
            "DTEND:20261219T113000Z\r\n"
            "END:VEVENT\r\n"
            "END:VCALENDAR]]></cal:calendar-data>\r\n"
            "    </D:prop></D:propstat>\r\n"
            "  </D:response>\r\n"
            "</D:multistatus>\r\n";

        const auto res = parseIcsContent(xml);
        CHECK(res.events.size() == 2);
        CHECK(res.events[0].uid == "caldav-xml-1");
        CHECK(res.events[0].summary == "Design & Security <Review>");
        CHECK(res.events[1].uid == "caldav-cdata-2");
        CHECK(res.events[1].summary == "CDATA Sync");
    }

    // 2. Malformed, truncated, XXE/DOCTYPE, deeply nested, and empty XML must safely degrade without crashing
    {
        const std::string truncated = "<?xml version=\"1.0\"?><D:multistatus><D:response>"
                                      "<C:calendar-data>BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:cut";
        CHECK(parseIcsContent(truncated).events.empty());

        const std::string unclosedCdata = "<D:multistatus><C:calendar-data><![CDATA[BEGIN:VCALENDAR";
        CHECK(parseIcsContent(unclosedCdata).events.empty());

        const std::string unclosedComment = "<D:multistatus><!-- unclosed comment <C:calendar-data>";
        CHECK(parseIcsContent(unclosedComment).events.empty());

        const std::string xxe = "<?xml version=\"1.0\"?>\n"
                                "<!DOCTYPE foo [<!ENTITY xxe SYSTEM \"file:///etc/passwd\">]>\n"
                                "<D:multistatus><C:calendar-data>BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\n"
                                "UID:xxe-1\r\nSUMMARY:&xxe;\r\nDTSTART:20261219T100500Z\r\nEND:VEVENT\r\nEND:VCALENDAR"
                                "</C:calendar-data></D:multistatus>";
        const auto xxeRes = parseIcsContent(xxe);
        CHECK(xxeRes.events.size() == 1);
        CHECK(xxeRes.events[0].summary == "&xxe;"); // entity NOT expanded

        std::string deepXml;
        for (int i = 0; i < 1500; ++i)
            deepXml += "<d:n>";
        for (int i = 0; i < 1500; ++i)
            deepXml += "</d:n>";
        CHECK(parseIcsContent(deepXml).events.empty());

        CHECK(parseIcsContent("<D:multistatus/>").events.empty());
        CHECK(parseIcsContent("<html><body>404 Not Found</body></html>").events.empty());
    }

    // 3. End-to-end CalDAV sync through CalendarSyncEngine with malformed + valid XML
    {
        auto mock = std::make_shared<MockFetchAdapter>();
        mock->responses["dav-ok"] = FetchResult{
            true,
            "<D:multistatus><D:response><C:calendar-data>BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\n"
            "UID:dav-e2e-1\r\nSUMMARY:CalDAV Standup\r\nDTSTART:20261219T100400Z\r\n"
            "DTEND:20261219T103400Z\r\nEND:VEVENT\r\nEND:VCALENDAR</C:calendar-data></D:response></D:multistatus>",
            {},
        };
        mock->responses["dav-empty"] = FetchResult{true, "<D:multistatus><C:calendar-data/></D:multistatus>", {}};

        CalendarSyncEngine engine(mock);
        CalendarSource s1;
        s1.id = "dav-ok";
        s1.name = "CalDAV Work";
        s1.type = SourceType::CalDav;
        s1.url = "https://caldav.example.com/calendars/work/";
        CHECK(engine.addOrUpdateSource(s1));

        CalendarSource s2;
        s2.id = "dav-empty";
        s2.name = "CalDAV Empty";
        s2.type = SourceType::CalDav;
        s2.url = "https://caldav.example.com/calendars/empty/";
        CHECK(engine.addOrUpdateSource(s2));

        CHECK(engine.syncNow(kBaseUtc, 8 * 3600) == 2);
        const auto snap = engine.buildSnapshot(kBaseUtc, 8 * 3600);
        CHECK(snap.upcomingEvents.size() == 1);
        CHECK(snap.upcomingEvents[0].uid == "dav-e2e-1");
        CHECK(snap.activeReminder.has_value());
        CHECK(snap.activeReminder->countdownText == "04:00");
    }
}

void testConcurrentFetchStopTokenCancellation() {
    struct CancellableMockAdapter final : public ICalendarFetchAdapter {
        std::atomic<int> started{0};
        std::atomic<int> cancelled{0};

        FetchResult fetch(const CalendarSource&, size_t) override { return {}; }

        FetchResult fetch(const CalendarSource& source, size_t, const FetchCacheValidators&,
                          std::stop_token stopToken) override {
            started.fetch_add(1, std::memory_order_relaxed);
            if (stopToken.stop_requested()) {
                cancelled.fetch_add(1, std::memory_order_relaxed);
                return FetchResult{false, {}, "cancelled"};
            }
            if (source.id == "slow-1") {
                for (int i = 0; i < 200; ++i) {
                    if (stopToken.stop_requested()) {
                        cancelled.fetch_add(1, std::memory_order_relaxed);
                        return FetchResult{false, {}, "cancelled"};
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            return FetchResult{true,
                               "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:" + source.id +
                                   "\r\nSUMMARY:Event\r\nDTSTART:20261219T100500Z\r\nEND:VEVENT\r\nEND:VCALENDAR",
                               {}};
        }
    };

    std::vector<CalendarSource> sources;
    for (int i = 1; i <= 6; ++i) {
        CalendarSource s;
        s.id = (i == 1) ? "slow-1" : ("src-" + std::to_string(i));
        s.name = s.id;
        s.type = SourceType::IcsUrl;
        s.url = "https://calendar.example.com/" + s.id + ".ics";
        sources.push_back(std::move(s));
    }

    // 1. Pre-cancelled stop_token must perform zero adapter fetches
    {
        CancellableMockAdapter adapter;
        std::stop_source preStopped;
        preStopped.request_stop();
        const auto res =
            fetchAndParseSourcesConcurrent(sources, {}, adapter, kBaseUtc, 8 * 3600, 3, preStopped.get_token());
        CHECK(res.size() == sources.size());
        CHECK(adapter.started.load() == 0);
    }

    // 2. Cancelling mid-flight must abort slow source and skip remaining queued sources promptly
    {
        CancellableMockAdapter adapter;
        std::stop_source stopSource;
        const auto t0 = std::chrono::steady_clock::now();
        std::jthread canceller([&]() {
            for (int i = 0; i < 100 && adapter.started.load(std::memory_order_relaxed) == 0; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            stopSource.request_stop();
        });
        const auto res =
            fetchAndParseSourcesConcurrent(sources, {}, adapter, kBaseUtc, 8 * 3600, 1, stopSource.get_token());
        canceller.join();
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(res.size() == sources.size());
        CHECK(adapter.started.load() == 1);
        CHECK(adapter.cancelled.load() >= 1);
        CHECK(elapsedMs < 500);
    }
}

void testCorruptedAndEmptySettingsPreserved() {
    namespace fs = std::filesystem;
    const fs::path tmpDir = fs::temp_directory_path() / "dotisle_calendar_corrupt_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    CalendarSyncConfig cfg{};
    cfg.enabled = true;
    cfg.reminderLeadMinutes = 15;

    const fs::path corruptPath = tmpDir / "corrupt.json";
    const std::string broken = "{broken calendar json";
    {
        std::ofstream ofs(corruptPath, std::ios::binary);
        ofs << broken;
    }
    CHECK(!saveConfigToSettingsJson(corruptPath, cfg));
    {
        std::ifstream ifs(corruptPath, std::ios::binary);
        const std::string after((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        CHECK(after == broken);
    }

    const fs::path emptyPath = tmpDir / "empty.json";
    { std::ofstream ofs(emptyPath, std::ios::binary); }
    CHECK(!saveConfigToSettingsJson(emptyPath, cfg));
    CHECK(fs::file_size(emptyPath, ec) == 0);

    const fs::path freshPath = tmpDir / "fresh.json";
    CHECK(saveConfigToSettingsJson(freshPath, cfg));
    CalendarSyncConfig loaded{};
    CHECK(loadConfigFromSettingsJson(freshPath, loaded));
    CHECK(loaded.reminderLeadMinutes == 15);

    fs::remove_all(tmpDir, ec);
}

void testAtomicHandleSlotRegistryConcurrentCancelOnce() {
    constexpr int kWorkers = 4;
    constexpr int kIterations = 250;
    constexpr int kTotalHandles = kWorkers * kIterations;

    detail::AtomicHandleSlotRegistry registry;
    std::vector<std::atomic<int>> closeCounts(static_cast<size_t>(kTotalHandles));
    for (auto& c : closeCounts)
        c.store(0, std::memory_order_relaxed);

    auto closeFakeHandle = [&](void* h) {
        if (!h) return;
        const auto idx = static_cast<size_t>(reinterpret_cast<uintptr_t>(h) - 1u);
        closeCounts[idx].fetch_add(1, std::memory_order_relaxed);
    };

    std::atomic<bool> stopCanceller{false};
    std::thread canceller([&]() {
        try {
            while (!stopCanceller.load(std::memory_order_acquire)) {
                auto handles = registry.takeAllSlots();
                for (void* h : handles) {
                    closeFakeHandle(h);
                }
                std::this_thread::yield();
            }
        } catch (...) {}
    });

    std::vector<std::thread> workers;
    workers.reserve(kWorkers);
    for (int w = 0; w < kWorkers; ++w) {
        workers.emplace_back([&, w]() {
            try {
                for (int i = 0; i < kIterations; ++i) {
                    const uintptr_t handleId = static_cast<uintptr_t>(w * kIterations + i + 1);
                    std::atomic<void*> slot{reinterpret_cast<void*>(handleId)};
                    registry.registerSlot(&slot);
                    // Simulate worker thread lock-free reads while canceller races via takeAllSlots().
                    for (int r = 0; r < 8; ++r) {
                        void* observed = slot.load(std::memory_order_acquire);
                        if (!observed) break;
                        CHECK(observed == reinterpret_cast<void*>(handleId));
                    }
                    if ((i & 1) == 0) {
                        closeFakeHandle(registry.takeSlot(&slot));
                    }
                    closeFakeHandle(registry.unregisterAndTakeSlot(&slot));
                    CHECK(slot.load(std::memory_order_acquire) == nullptr);
                }
            } catch (...) {}
        });
    }

    for (auto& t : workers)
        t.join();
    stopCanceller.store(true, std::memory_order_release);
    canceller.join();

    // Every registered handle must be closed exactly once (never leaked, never double-closed).
    for (int idx = 0; idx < kTotalHandles; ++idx) {
        CHECK(closeCounts[static_cast<size_t>(idx)].load(std::memory_order_relaxed) == 1);
    }
}

} // namespace

int main() {
    testUnfoldingAndTimezones();
    testRRuleDailyAndWeekly();
    testVTodoAndMeetingPlatforms();
    testUrlAndPathSecurityValidation();
    testEngineReminderWindowDismissSnoozeAndSources();
    testLocalFileAdapterAndLosslessSettingsJson();
    testCorruptedAndEmptySettingsPreserved();
    testConcurrentFetchAndHttp304Caching();
    testValarmAndMalformedIcsStability();
    testCalDavXmlParsingAndDegradation();
    testConcurrentFetchStopTokenCancellation();
    testAtomicHandleSlotRegistryConcurrentCancelOnce();

    if (gFailures == 0) {
        std::cout << "calendar_sync_test: ALL PASSED\n";
        return 0;
    }
    std::cerr << "calendar_sync_test: " << gFailures << " FAILURE(S)\n";
    return 1;
}
