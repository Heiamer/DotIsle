#include "calendar_sync.h"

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
    // Valid URLs / paths
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://calendar.example.com/work.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "http://calendar.example.com:8080/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::IcsUrl, "https://[2606:2800:220:1:248:1893:25c8:1946]:8443/feed.ics"));
    CHECK(isValidSourceUrl(SourceType::CalDav, "https://caldav.icloud.com/12345/calendars/home/"));
    CHECK(isValidSourceUrl(SourceType::CalDav, "https://user:pass@caldav.example.com/dav/"));
    CHECK(isValidSourceUrl(SourceType::LocalIcsFile, "C:\\Users\\Alice\\calendar.ics"));
    CHECK(isValidSourceUrl(SourceType::LocalIcsFile, "/tmp/team-schedule.ics"));

    // CalDAV and credential-bearing URLs must strictly require HTTPS
    CHECK(!isValidSourceUrl(SourceType::CalDav, "http://caldav.icloud.com/12345/calendars/home/"));
    CHECK(!isValidSourceUrl(SourceType::CalDav, "HTTP://caldav.example.com/dav/"));
    CHECK(!isValidSourceUrl(SourceType::IcsUrl, "http://alice:secret@calendar.example.com/work.ics"));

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
    const std::string redacted =
        redactSensitiveText("GET https://alice:supersecret@caldav.example.com/dav?token=tok123&password=p456 failed");
    CHECK(redacted.find("supersecret") == std::string::npos);
    CHECK(redacted.find("tok123") == std::string::npos);
    CHECK(redacted.find("p456") == std::string::npos);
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

} // namespace

int main() {
    testUnfoldingAndTimezones();
    testRRuleDailyAndWeekly();
    testVTodoAndMeetingPlatforms();
    testUrlAndPathSecurityValidation();
    testEngineReminderWindowDismissSnoozeAndSources();
    testLocalFileAdapterAndLosslessSettingsJson();
    testConcurrentFetchAndHttp304Caching();

    if (gFailures == 0) {
        std::cout << "calendar_sync_test: ALL PASSED\n";
        return 0;
    }
    std::cerr << "calendar_sync_test: " << gFailures << " FAILURE(S)\n";
    return 1;
}
