#include "calendar_sync.h"
#include "calendar_duration.h"
#include "calendar_winhttp_guard.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <ctime>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

using namespace island::calendar;

void testUrlAndSsrfValidation() {
    std::string err;
    // 合法 HTTPS URL
    CHECK(validateCalendarUrl("https://calendar.google.com/calendar/ical/team/basic.ics", &err));
    CHECK(validateCalendarUrl("https://caldav.icloud.com:443/12345/calendars/home/", &err));
    CHECK(validateCalendarUrl("https://93.184.216.34/cal.ics", &err));
    CHECK(validateCalendarUrl("https://[2606:2800:220:1:248:1893:25c8:1946]/cal.ics", &err));

    // 拒绝非 HTTPS 协议
    CHECK(!validateCalendarUrl("http://calendar.google.com/basic.ics", &err));
    CHECK(!validateCalendarUrl("file:///C:/Windows/win.ini", &err));
    CHECK(!validateCalendarUrl("ftp://example.com/cal.ics", &err));
    CHECK(!validateCalendarUrl("javascript:alert(1)", &err));
    CHECK(!validateCalendarUrl("", &err));

    // 拒绝 URL 嵌入凭据、空白与控制字符
    CHECK(!validateCalendarUrl("https://user:secret@calendar.example.com/a.ics", &err));
    CHECK(!validateCalendarUrl("https://calendar.example.com/a.ics\r\nX-Inject: 1", &err));
    CHECK(!validateCalendarUrl("https://calendar.example.com/a .ics", &err));

    // 拒绝本机与内网域名
    CHECK(!validateCalendarUrl("https://localhost/cal.ics", &err));
    CHECK(!validateCalendarUrl("https://sub.localhost/cal.ics", &err));
    CHECK(!validateCalendarUrl("https://printer.local/cal.ics", &err));
    CHECK(!validateCalendarUrl("https://metadata.internal/cal.ics", &err));
    CHECK(!validateCalendarUrl("https://intranet/cal.ics", &err));

    // 拒绝私有 / 回环 / 链路本地 / CGNAT / 多播 / 保留 IPv4
    CHECK(!isPublicIpAddress("127.0.0.1"));
    CHECK(!isPublicIpAddress("127.255.255.254"));
    CHECK(!isPublicIpAddress("10.0.0.1"));
    CHECK(!isPublicIpAddress("172.16.0.1"));
    CHECK(!isPublicIpAddress("172.31.255.255"));
    CHECK(!isPublicIpAddress("192.168.1.1"));
    CHECK(!isPublicIpAddress("169.254.169.254"));
    CHECK(!isPublicIpAddress("100.64.0.1"));
    CHECK(!isPublicIpAddress("0.0.0.0"));
    CHECK(!isPublicIpAddress("224.0.0.1"));
    CHECK(!isPublicIpAddress("255.255.255.255"));
    CHECK(isPublicIpAddress("93.184.216.34"));
    CHECK(isPublicIpAddress("1.1.1.1"));

    // 拒绝 IPv6 回环 / 链路本地 / ULA / IPv4-mapped / NAT64 / 6to4 私网
    CHECK(!isPublicIpAddress("::1"));
    CHECK(!isPublicIpAddress("::"));
    CHECK(!isPublicIpAddress("fe80::1"));
    CHECK(!isPublicIpAddress("fc00::1"));
    CHECK(!isPublicIpAddress("fd12:3456:789a::1"));
    CHECK(!isPublicIpAddress("::ffff:127.0.0.1"));
    CHECK(!isPublicIpAddress("::ffff:192.168.0.1"));
    CHECK(!isPublicIpAddress("::ffff:10.0.0.8"));
    CHECK(!isPublicIpAddress("64:ff9b::10.0.0.1"));
    CHECK(!isPublicIpAddress("64:ff9b::169.254.169.254"));
    CHECK(isPublicIpAddress("2606:2800:220:1:248:1893:25c8:1946"));
    CHECK(isPublicIpAddress("::ffff:93.184.216.34"));

    // 私有 IP 字面量 URL 直接被拒
    CHECK(!validateCalendarUrl("https://127.0.0.1/cal.ics", &err));
    CHECK(!validateCalendarUrl("https://169.254.169.254/latest/meta-data/", &err));
    CHECK(!validateCalendarUrl("https://[::1]/cal.ics", &err));
    CHECK(!validateCalendarUrl("https://[::ffff:127.0.0.1]/cal.ics", &err));
}

void testRedirectAndDnsRebindingDefense() {
    // 1. DNS 返回混杂私有 IP 时必须拦截
    auto badDns = [](const std::string&, std::string*) -> std::vector<std::string> {
        return {"93.184.216.34", "10.0.0.9"};
    };
    bool transportCalled = false;
    auto dummyHttp = [&](const std::string&, const ParsedUrl&, const std::string&,
                         const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        transportCalled = true;
        return HttpResponse{200, "BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n", "", ""};
    };
    auto r1 = fetchCalendarUrlSecure("GET", "https://cal.example.com/a.ics", {}, "", badDns, dummyHttp);
    CHECK(!r1.ok());
    CHECK(!transportCalled);

    // 2. 重定向降级到 HTTP 必须拦截
    auto goodDns = [](const std::string& host, std::string*) -> std::vector<std::string> {
        if (host == "rebind.example.com") return {"169.254.169.254"};
        return {"93.184.216.34"};
    };
    auto downgradeHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                            const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        return HttpResponse{302, "", "http://cal.example.com/insecure.ics", ""};
    };
    auto r2 = fetchCalendarUrlSecure("GET", "https://cal.example.com/start.ics", {}, "", goodDns, downgradeHttp);
    CHECK(!r2.ok());

    // 3. 重定向到解析为内网元数据 IP 的域名必须拦截
    auto ssrfRedirectHttp = [](const std::string&, const ParsedUrl& url, const std::string&,
                               const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        if (url.pathAndQuery == "/start.ics") {
            return HttpResponse{302, "", "https://rebind.example.com/meta.ics", ""};
        }
        return HttpResponse{200, "SHOULD_NOT_REACH", "", ""};
    };
    auto r3 = fetchCalendarUrlSecure("GET", "https://cal.example.com/start.ics", {}, "", goodDns, ssrfRedirectHttp);
    CHECK(!r3.ok());
    CHECK(r3.body.empty());

    // 4. 合法 HTTPS -> HTTPS 同源相对路径重定向保留 Authorization（适配 CalDAV 尾斜杠跳转），跨源重定向必须剥离 Authorization
    bool sameOriginSawAuth = false;
    auto validRedirectHttp = [&](const std::string&, const ParsedUrl& url, const std::string&,
                                 const std::vector<std::pair<std::string, std::string>>& headers, const std::string&, size_t) {
        if (url.pathAndQuery == "/old.ics") {
            return HttpResponse{301, "", "/new/feed.ics", ""};
        }
        for (const auto& [k, v] : headers) {
            if (k == "Authorization") sameOriginSawAuth = true;
        }
        return HttpResponse{200, "BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n", "", ""};
    };
    auto r4 = fetchCalendarUrlSecure(
        "GET",
        "https://cal.example.com/old.ics",
        {{"Authorization", "Basic dXNlcjpwYXNz"}},
        "",
        goodDns,
        validRedirectHttp);
    CHECK(r4.ok());
    CHECK(sameOriginSawAuth);

    bool crossOriginSawAuth = false;
    auto crossOriginRedirectHttp = [&](const std::string&, const ParsedUrl& url, const std::string&,
                                       const std::vector<std::pair<std::string, std::string>>& headers, const std::string&, size_t) {
        if (url.host == "cal.example.com") {
            return HttpResponse{302, "", "https://cdn.other.example.com/feed.ics", ""};
        }
        for (const auto& [k, v] : headers) {
            if (k == "Authorization") crossOriginSawAuth = true;
        }
        return HttpResponse{200, "BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n", "", ""};
    };
    auto r4Cross = fetchCalendarUrlSecure(
        "GET",
        "https://cal.example.com/old.ics",
        {{"Authorization", "Basic dXNlcjpwYXNz"}},
        "",
        goodDns,
        crossOriginRedirectHttp);
    CHECK(r4Cross.ok());
    CHECK(!crossOriginSawAuth);

    // 5. 超过最大重定向次数必须拦截
    int hops = 0;
    auto tooManyRedirects = [&](const std::string&, const ParsedUrl&, const std::string&,
                                const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        ++hops;
        return HttpResponse{302, "", "/hop" + std::to_string(hops), ""};
    };
    auto r5 = fetchCalendarUrlSecure("GET", "https://cal.example.com/hop0", {}, "", goodDns, tooManyRedirects, 3);
    CHECK(!r5.ok());
    CHECK(hops == 4);

    // 6. 响应体超限必须拦截
    auto oversizedHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                            const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        return HttpResponse{200, std::string(1024, 'A'), "", ""};
    };
    auto r6 = fetchCalendarUrlSecure("GET", "https://cal.example.com/big.ics", {}, "", goodDns, oversizedHttp, 3, 256);
    CHECK(!r6.ok());
    CHECK(r6.body.empty());
}

void testIcsParsingFoldingEscapingAndTimezones() {
    // 2026-06-15 00:00:00Z = 1781481600
    // 2026-06-15 10:00:00+08:00 = 2026-06-15 02:00:00Z = 1781488800
    const int64_t dayStartUtc = 1781481600;
    const std::string ics =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VTIMEZONE\r\n"
        "TZID:Custom/Nepal\r\n"
        "BEGIN:STANDARD\r\n"
        "DTSTART:19700101T000000\r\n"
        "TZOFFSETFROM:+0545\r\n"
        "TZOFFSETTO:+0545\r\n"
        "END:STANDARD\r\n"
        "END:VTIMEZONE\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-shanghai\r\n"
        "SUMMARY:DotIsle\\, 周会\\; 架构\r\n"
        " 评审\\n二期\\\\终版\r\n"
        "LOCATION:大会议室 A\r\n"
        "DESCRIPTION:会议链接 https://meet.example.com/room-42 请提前入场\r\n"
        "DTSTART;TZID=Asia/Shanghai:20260615T100000\r\n"
        "DURATION:PT45M\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-vtz\r\n"
        "SUMMARY:Custom TZ Event\r\n"
        "DTSTART;TZID=Custom/Nepal:20260615T074500\r\n"
        "DTEND;TZID=Custom/Nepal:20260615T081500\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-cancelled\r\n"
        "SUMMARY:Should Be Ignored\r\n"
        "STATUS:CANCELLED\r\n"
        "DTSTART:20260615T030000Z\r\n"
        "DTEND:20260615T040000Z\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-allday\r\n"
        "SUMMARY:发布日\r\n"
        "DTSTART;VALUE=DATE;TZID=UTC:20260615\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-missing-dtstart\r\n"
        "SUMMARY:Broken Event Without Start\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-malformed-dtstart\r\n"
        "SUMMARY:Bad Date\r\n"
        "DTSTART:20260230T100000Z\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";

    std::string err;
    auto events = parseIcsEvents(ics, "src1", "Work", dayStartUtc - 3600, dayStartUtc + 86400, &err);
    CHECK(err.empty());
    // 只有 evt-allday, evt-shanghai, evt-vtz 有效（cancelled / missing / malformed 全部被拒绝）
    CHECK(events.size() == 3);

    bool foundShanghai = false;
    bool foundVtz = false;
    bool foundAllDay = false;
    for (const auto& ev : events) {
        if (ev.uid == "evt-shanghai") {
            foundShanghai = true;
            CHECK(ev.summary == "DotIsle, 周会; 架构评审\n二期\\终版");
            CHECK(ev.location == "大会议室 A");
            CHECK(ev.meetingUrl == "https://meet.example.com/room-42");
            CHECK(ev.startSec == dayStartUtc + 2 * 3600);
            CHECK(ev.endSec == ev.startSec + 45 * 60);
            CHECK(!ev.allDay);
        } else if (ev.uid == "evt-vtz") {
            foundVtz = true;
            // 07:45 +05:45 == 02:00Z
            CHECK(ev.startSec == dayStartUtc + 2 * 3600);
            CHECK(ev.endSec == dayStartUtc + 2 * 3600 + 30 * 60);
        } else if (ev.uid == "evt-allday") {
            foundAllDay = true;
            CHECK(ev.allDay);
            CHECK(ev.startSec == dayStartUtc);
            CHECK(ev.endSec == dayStartUtc + 86400);
        }
    }
    CHECK(foundShanghai);
    CHECK(foundVtz);
    CHECK(foundAllDay);

    // 畸形与空 ICS 必须报错且返回 0 条日程
    std::string badErr;
    auto emptyRes = parseIcsEvents("", "s", "n", 0, 1000, &badErr);
    CHECK(emptyRes.empty() && !badErr.empty());
    badErr.clear();
    auto garbageRes = parseIcsEvents("NOT AN ICS FILE", "s", "n", 0, 1000, &badErr);
    CHECK(garbageRes.empty() && !badErr.empty());
}

void testRruleExdateAndRecurrenceId() {
    // 2026-06-15 是星期一 (09:00Z = 1781514000)
    const int64_t mon9z = 1781481600 + 9 * 3600;
    const std::string ics =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        // 每周一/三/五，共 4 次：6/15(Mon), 6/17(Wed), 6/19(Fri), 6/22(Mon)
        // EXDATE 排除 6/17(Wed)；RECURRENCE-ID 覆盖 6/19(Fri) 改到 11:00Z
        "BEGIN:VEVENT\r\n"
        "UID:standup\r\n"
        "SUMMARY:Daily Standup\r\n"
        "DTSTART:20260615T090000Z\r\n"
        "DURATION:PT30M\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR;COUNT=4\r\n"
        "EXDATE:20260617T090000Z\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:standup\r\n"
        "RECURRENCE-ID:20260619T090000Z\r\n"
        "SUMMARY:Standup Moved\r\n"
        "DTSTART:20260619T110000Z\r\n"
        "DURATION:PT30M\r\n"
        "END:VEVENT\r\n"
        // 每月最后一个周五（2026-06 最后一个周五是 2026-06-26）
        "BEGIN:VEVENT\r\n"
        "UID:monthly-review\r\n"
        "SUMMARY:Monthly Review\r\n"
        "DTSTART:20260601T100000Z\r\n"
        "DURATION:PT1H\r\n"
        "RRULE:FREQ=MONTHLY;BYDAY=-1FR;COUNT=1\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";

    std::string err;
    auto events = parseIcsEvents(ics, "src1", "Work", mon9z - 3600, mon9z + 14 * 86400, &err);
    CHECK(err.empty());
    // standup: 6/15(09Z), 6/19(11Z override), 6/22(09Z) -> 3 个；monthly-review: 6/26(10Z) -> 1 个
    CHECK(events.size() == 4);
    if (events.size() == 4) {
        CHECK(events[0].startSec == mon9z);
        CHECK(events[0].summary == "Daily Standup");
        CHECK(events[1].startSec == mon9z + 4 * 86400 + 2 * 3600);
        CHECK(events[1].summary == "Standup Moved");
        CHECK(events[2].startSec == mon9z + 7 * 86400);
        CHECK(events[3].uid == "monthly-review");
        // 2026-06-26 10:00Z = mon9z + 11 days + 1 hour
        CHECK(events[3].startSec == mon9z + 11 * 86400 + 3600);
    }
}

void testCalDavXmlAndCountdownLifecycle() {
    const int64_t nowSec = 1781514000; // 2026-06-15 09:00:00Z
    const std::string caldavXml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<D:multistatus xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">"
        "<D:response><D:propstat><D:prop><C:calendar-data>"
        "BEGIN:VCALENDAR\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:cdav-1\r\n"
        "SUMMARY:产品评审 &amp; 排期\r\n"
        "DTSTART:20260615T091000Z\r\n"
        "DTEND:20260615T094000Z\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n"
        "</C:calendar-data></D:prop></D:propstat></D:response>"
        "</D:multistatus>";

    auto blobs = extractCalDavCalendarData(caldavXml);
    CHECK(blobs.size() == 1);

    CalendarSyncMonitor monitor;
    auto dns = [](const std::string&, std::string*) -> std::vector<std::string> { return {"93.184.216.34"}; };
    auto http = [&](const std::string& method, const ParsedUrl&, const std::string&,
                    const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        CHECK(method == "REPORT");
        return HttpResponse{207, caldavXml, "", ""};
    };
    monitor.setTransportForTesting(dns, http);

    CalendarConfig cfg;
    cfg.enabled = true;
    cfg.leadMinutes = 15;
    cfg.refreshMinutes = 15;

    CalendarSource src;
    src.id = "work-caldav";
    src.name = "公司日历";
    src.url = "https://caldav.example.com/calendars/work/";
    src.kind = SourceKind::CalDav;
    src.enabled = true;

    CHECK(monitor.syncOnceForTesting(cfg, {src}, {}, nowSec));

    // 1. 提前 10 分钟（在 15 分钟窗口内）-> 展示即将开始倒计时
    auto cdUpcoming = monitor.activeCountdown(cfg, nowSec);
    CHECK(cdUpcoming.has_value());
    if (cdUpcoming) {
        CHECK(!cdUpcoming->ongoing);
        CHECK(cdUpcoming->summary == "产品评审 & 排期");
        CHECK(cdUpcoming->remainingSec == 600);
        CHECK(!formatCountdownCompact(*cdUpcoming).empty());
    }

    // 2. 提前 20 分钟（超出 15 分钟窗口）-> 必须为空，不伪造
    CHECK(!monitor.activeCountdown(cfg, nowSec - 600).has_value());

    // 3. 进行中（开始后 10 分钟，共 30 分钟）-> ongoing == true, progress ~= 1/3
    auto cdOngoing = monitor.activeCountdown(cfg, nowSec + 20 * 60);
    CHECK(cdOngoing.has_value());
    if (cdOngoing) {
        CHECK(cdOngoing->ongoing);
        CHECK(cdOngoing->remainingSec == 20 * 60);
        CHECK(std::fabs(cdOngoing->progress - (1.0f / 3.0f)) < 0.02f);
    }

    // 4. 日程结束后（nowSec + 40m == endSec）-> 自动隐藏（std::nullopt）
    CHECK(!monitor.activeCountdown(cfg, nowSec + 40 * 60).has_value());

    // 5. 关闭开关 -> 必须为空
    CalendarConfig offCfg = cfg;
    offCfg.enabled = false;
    CHECK(!monitor.activeCountdown(offCfg, nowSec).has_value());

    // 6. 网络失败时不得伪造日程，且 snapshot 返回明确错误
    auto failHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                       const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        return HttpResponse{503, "", "", ""};
    };
    monitor.setTransportForTesting(dns, failHttp);
    CHECK(!monitor.syncOnceForTesting(cfg, {src}, {}, nowSec));
    auto errSnap = monitor.snapshot(cfg, nowSec);
    CHECK(!errSnap.activeEvent.has_value());
    CHECK(!errSnap.lastError.empty());
}

void testWebcalNormalizationAndLocalIcsFileSource() {
    // 1. webcal:// & webcals:// 自动规范化为 https://
    CHECK(normalizeCalendarUrl("webcal://p42-caldav.icloud.com/published/2/demo") == "https://p42-caldav.icloud.com/published/2/demo");
    CHECK(normalizeCalendarUrl("WEBCALS://cal.feishu.cn/feed.ics") == "https://cal.feishu.cn/feed.ics");
    CHECK(normalizeCalendarUrl("  \"webcal://cal.example.com/a.ics\"  ") == "https://cal.example.com/a.ics");

    // 2. 本地 .ics 文件源安全校验（拒绝非 .ics、相对路径、不存在文件）
    CHECK(!validateLocalIcsPath("relative/test.ics"));
    CHECK(!validateLocalIcsPath("C:\\Windows\\System32\\cmd.exe"));

    auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_cal_local_test";
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);
    auto icsPath = tmpDir / "meeting.ics";
    constexpr int64_t nowSec = 1775001600LL; // 2026-04-01T00:00:00Z
    {
        std::ofstream ofs(icsPath, std::ios::binary | std::ios::trunc);
        ofs << "BEGIN:VCALENDAR\r\n"
               "VERSION:2.0\r\n"
               "BEGIN:VEVENT\r\n"
               "UID:local-file-ev-1\r\n"
               "SUMMARY:本地导入会议\r\n"
               "LOCATION:腾讯会议\r\n"
               "DESCRIPTION:点击入会 https://meeting.tencent.com/dm/demo123.\r\n"
               "DTSTART:20260401T000800Z\r\n"
               "DTEND:20260401T003800Z\r\n"
               "END:VEVENT\r\n"
               "END:VCALENDAR\r\n";
    }
    std::string pathUtf8 = icsPath.u8string().empty() ? icsPath.string() : std::string(reinterpret_cast<const char*>(icsPath.u8string().data()), icsPath.u8string().size());
    CHECK(validateLocalIcsPath(pathUtf8));

    CalendarConfig cfg{true, 15, 15};
    CalendarSource localSrc;
    localSrc.id = "cal-local-1";
    localSrc.name = "本地会议";
    localSrc.url = pathUtf8;
    localSrc.kind = SourceKind::LocalFile;
    localSrc.enabled = true;

    CalendarSyncMonitor monitor;
    CHECK(monitor.syncOnceForTesting(cfg, {localSrc}, {}, nowSec));
    auto cd = monitor.activeCountdown(cfg, nowSec);
    CHECK(cd.has_value());
    if (cd) {
        CHECK(cd->summary == "本地导入会议");
        CHECK(cd->meetingUrl == "https://meeting.tencent.com/dm/demo123");
        CHECK(cd->remainingSec == 8 * 60);
    }
    std::filesystem::remove_all(tmpDir, ec);
}

void testIcsDurationOverflowAndEdgeCases() {
    int64_t sec = 0;

    // 1. 合法正向与负向持续时间
    CHECK(parseIcsDuration("PT45M", sec) && sec == 45 * 60);
    CHECK(parseIcsDuration("PT30M", sec) && sec == 30 * 60);
    CHECK(parseIcsDuration("P1D", sec) && sec == 86400);
    CHECK(parseIcsDuration("P2W", sec) && sec == 2 * 7 * 86400);
    CHECK(parseIcsDuration("P1DT2H30M15S", sec) && sec == 86400 + 2 * 3600 + 30 * 60 + 15);
    CHECK(parseIcsDuration("PT1H0M30S", sec) && sec == 3630);
    CHECK(parseIcsDuration("P1DT2H0M3S", sec) && sec == 86400 + 2 * 3600 + 3);
    CHECK(parseIcsDuration("PT2M30S", sec) && sec == 150);
    CHECK(parseIcsDuration("PT45S", sec) && sec == 45);
    CHECK(parseIcsDuration("+PT1H", sec) && sec == 3600);
    CHECK(parseIcsDuration("-PT15M", sec) && sec == -900);
    CHECK(parseIcsDuration("PT0S", sec) && sec == 0);
    CHECK(parseIcsDuration("-PT0S", sec) && sec == 0);
    CHECK(parseIcsDuration("  \tp1dt2h\r\n", sec) && sec == 86400 + 2 * 3600);

    // 2. 精确安全上限边界（kMaxIcsDurationSeconds = 1000 * 366 * 86400 = 366000D）与任意前导零
    CHECK(parseIcsDuration("P366000D", sec) && sec == kMaxIcsDurationSeconds);
    CHECK(parseIcsDuration("-P366000D", sec) && sec == -kMaxIcsDurationSeconds);
    CHECK(parseIcsDuration("P365999DT24H", sec) && sec == kMaxIcsDurationSeconds);
    CHECK(parseIcsDuration("P52285W", sec) && sec == 52285LL * kDurationSecondsPerWeek);
    CHECK(parseIcsDuration("-P52285W", sec) && sec == -52285LL * kDurationSecondsPerWeek);

    std::string leadingZeroTime = "PT" + std::string(200, '0') + "45S";
    CHECK(parseIcsDuration(leadingZeroTime, sec) && sec == 45);
    std::string leadingZeroWeek = "P" + std::string(200, '0') + "2W";
    CHECK(parseIcsDuration(leadingZeroWeek, sec) && sec == 2 * kDurationSecondsPerWeek);
    std::string allZeroDays = "P" + std::string(200, '0') + "D";
    CHECK(parseIcsDuration(allZeroDays, sec) && sec == 0);

    // 3. 溢出与超长重复片段必须严格拒绝，且不得篡改 outSec（零伪造回退）
    const int64_t kSentinel = -123456789LL;
    auto expectReject = [&](std::string_view input) {
        int64_t out = kSentinel;
        CHECK(!parseIcsDuration(input, out));
        CHECK(out == kSentinel);
    };

    // 16,000 个 999999999W 重复拼接（原实现触发有符号 64 位整数溢出 UB 并回绕为负数）
    std::string maliciousRepeat = "P";
    maliciousRepeat.reserve(1 + 16000 * 10);
    for (int i = 0; i < 16000; ++i) {
        maliciousRepeat += "999999999W";
    }
    expectReject(maliciousRepeat);

    // 单项乘法越界 / 累加越界 / 超大数字
    expectReject("P999999999W");
    expectReject("P52286W");
    expectReject("P366001D");
    expectReject("P366000DT1S");
    expectReject("-P366000DT1S");
    expectReject("PT999999999999999999999999S");
    expectReject("P999999999999999999D");

    // 4. 空串、符号异常、RFC 5545 dur-value 互斥/乱序、重复单位、重复/孤立 T 及非法单位必须拒绝
    expectReject("");
    expectReject("   \t\r\n");
    expectReject("P");
    expectReject("+P");
    expectReject("-P");
    expectReject("PT");
    expectReject("P1DT");
    expectReject("PT1HT2M");
    expectReject("P1W1D");
    expectReject("P1WT1H");
    expectReject("P52285W5D");
    expectReject("P1D1W");
    expectReject("PT1S1H");
    expectReject("PT1M2H");
    expectReject("PT1S1M");
    expectReject("PT1H30S");
    expectReject("P1DT2H3S");
    expectReject("-PT1H30S");
    expectReject("+P1DT2H3S");
    expectReject("P1W1W");
    expectReject("P1D2D");
    expectReject("PT1H2H");
    expectReject("PT1M2M");
    expectReject("PT1S2S");
    expectReject("--PT1M");
    expectReject("+-PT1M");
    expectReject("-+PT1M");
    expectReject("PT-1M");
    expectReject("PT+1M");
    expectReject("P1H");
    expectReject("PT1D");
    expectReject("PT1W");
    expectReject("P1Y");
    expectReject("P1X");
    expectReject("PT1M2");
    expectReject("1D");

    // 5. 端到端 ICS 解析：恶意溢出 DURATION 不触发 UB，也不回绕为负时长
    const int64_t dayStartUtc = 1781481600; // 2026-06-15 00:00:00Z
    std::string maliciousIcs =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:evt-overflow-dur\r\n"
        "SUMMARY:Overflow Duration Event\r\n"
        "DTSTART:20260615T010000Z\r\n"
        "DURATION:" + maliciousRepeat + "\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    std::string err;
    auto events = parseIcsEvents(maliciousIcs, "src-overflow", "SecTest", dayStartUtc, dayStartUtc + 86400, &err);
    CHECK(err.empty());
    CHECK(events.size() == 1);
    if (events.size() == 1) {
        // 溢出 DURATION 被安全拒绝后未采纳非法值，不会产生负时长或回绕 endSec
        CHECK(events[0].startSec == dayStartUtc + 3600);
        CHECK(events[0].endSec == events[0].startSec);
    }
}

void testWinHttpConnectedIpExtraction() {
    auto asciiWideToUtf8 = [](std::wstring_view w) {
        std::string out;
        out.reserve(w.size());
        for (wchar_t ch : w) {
            out.push_back(static_cast<char>(ch));
        }
        return out;
    };

    // 模拟真实 WinHTTP CONNECTED_TO_SERVER 回调参数：dwStatusInformationLength 为 WCHAR 字符数（含结尾 NUL）
    const wchar_t loopback[] = L"127.0.0.1";
    auto wLoopback = extractConnectedServerIpWide(loopback, 10); // wcslen=9 + 1 NUL
    CHECK(wLoopback == L"127.0.0.1");
    CHECK(!isPublicIpAddress(asciiWideToUtf8(wLoopback)));

    const wchar_t publicV4[] = L"93.184.216.34";
    auto wPublicV4 = extractConnectedServerIpWide(publicV4, 14); // wcslen=13 + 1 NUL
    CHECK(wPublicV4 == L"93.184.216.34");
    CHECK(isPublicIpAddress(asciiWideToUtf8(wPublicV4)));

    const wchar_t publicV6[] = L"2606:2800:220:1:248:1893:25c8:1946";
    auto wPublicV6 = extractConnectedServerIpWide(publicV6, 35); // wcslen=34 + 1 NUL
    CHECK(wPublicV6 == L"2606:2800:220:1:248:1893:25c8:1946");
    CHECK(isPublicIpAddress(asciiWideToUtf8(wPublicV6)));

    const wchar_t loopbackV6[] = L"::1";
    auto wLoopbackV6 = extractConnectedServerIpWide(loopbackV6, 4);
    CHECK(wLoopbackV6 == L"::1");
    CHECK(!isPublicIpAddress(asciiWideToUtf8(wLoopbackV6)));

    // 无结尾 NUL 的有界缓冲区（验证不越界读取）
    const wchar_t unterminated[7] = {L'1', L'.', L'1', L'.', L'1', L'.', L'1'};
    auto wUnterm = extractConnectedServerIpWide(unterminated, 7);
    CHECK(wUnterm == L"1.1.1.1");
    CHECK(isPublicIpAddress(asciiWideToUtf8(wUnterm)));

    // 空指针 / 零长度 / 仅 NUL
    CHECK(extractConnectedServerIpWide(nullptr, 10).empty());
    CHECK(extractConnectedServerIpWide(publicV4, 0).empty());
    const wchar_t onlyNul[] = L"";
    CHECK(extractConnectedServerIpWide(onlyNul, 1).empty());
}

void testRedirectUrlRfc3986Resolution() {
    ParsedUrl base;
    CHECK(parseHttpsUrl("https://cal.example/a/b.ics?old=1", base));

    // 1. 查询相对、空查询与 fragment 相对解析（保留基址路径 /a/b.ics）
    CHECK(resolveRedirectUrl(base, "?new=2") == "https://cal.example/a/b.ics?new=2");
    CHECK(resolveRedirectUrl(base, "?") == "https://cal.example/a/b.ics?");
    CHECK(resolveRedirectUrl(base, "#section") == "https://cal.example/a/b.ics?old=1#section");
    CHECK(resolveRedirectUrl(base, "?new=2#top") == "https://cal.example/a/b.ics?new=2#top");
    CHECK(resolveRedirectUrl(base, "c.ics#frag") == "https://cal.example/a/c.ics#frag");

    // 2. 相对路径查询参数中嵌套另一个 URL（含 ://）不得误判为绝对 URL
    CHECK(resolveRedirectUrl(base, "next?url=https://x.test/") == "https://cal.example/a/next?url=https://x.test/");
    CHECK(resolveRedirectUrl(base, "sub/a:b.ics?redirect=https://y.test/cal") ==
          "https://cal.example/a/sub/a:b.ics?redirect=https://y.test/cal");

    // 3. 点段（. / ..）合并与 remove_dot_segments 规范化
    CHECK(resolveRedirectUrl(base, "../c/./d.ics?k=1#f") == "https://cal.example/c/d.ics?k=1#f");
    CHECK(resolveRedirectUrl(base, ".") == "https://cal.example/a/");
    CHECK(resolveRedirectUrl(base, "..") == "https://cal.example/");
    CHECK(resolveRedirectUrl(base, "../../../g.ics") == "https://cal.example/g.ics");
    CHECK(resolveRedirectUrl(base, "/x/y/../z/./feed.ics?a=1") == "https://cal.example/x/z/feed.ics?a=1");

    // 4. 协议相对（//）、绝对 URI（含点段规范化）、非 HTTPS scheme 透传与空白处理
    CHECK(resolveRedirectUrl(base, "//cdn.example:8443/p/../q.ics?k=2#h") ==
          "https://cdn.example:8443/q.ics?k=2#h");
    CHECK(resolveRedirectUrl(base, "https://other.example/m/./n/../o.ics?v=1#frag") ==
          "https://other.example/m/o.ics?v=1#frag");
    CHECK(resolveRedirectUrl(base, "http://cal.example/insecure.ics") == "http://cal.example/insecure.ics");
    CHECK(resolveRedirectUrl(base, "javascript:alert(1)") == "javascript:alert(1)");
    CHECK(resolveRedirectUrl(base, "").empty());
    CHECK(resolveRedirectUrl(base, "   \t ").empty());

    // 5. IPv6 + 非默认端口基址
    ParsedUrl ipv6Base;
    CHECK(parseHttpsUrl("https://[2606:2800:220:1:248:1893:25c8:1946]:8443/a/b.ics?old=1", ipv6Base));
    CHECK(resolveRedirectUrl(ipv6Base, "?new=2") ==
          "https://[2606:2800:220:1:248:1893:25c8:1946]:8443/a/b.ics?new=2");

    // 6. 端到端 fetchCalendarUrlSecure 重定向链验证：查询相对 -> 嵌套 URL 查询 -> 点段 + fragment
    auto goodDns = [](const std::string&, std::string*) -> std::vector<std::string> {
        return {"93.184.216.34"};
    };
    std::vector<std::string> seenPaths;
    auto chainHttp = [&](const std::string&, const ParsedUrl& url, const std::string&,
                         const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
        seenPaths.push_back(url.pathAndQuery);
        if (url.pathAndQuery == "/a/b.ics?old=1") {
            return HttpResponse{302, "", "?new=2", ""};
        }
        if (url.pathAndQuery == "/a/b.ics?new=2") {
            return HttpResponse{302, "", "next?url=https://x.test/", ""};
        }
        if (url.pathAndQuery == "/a/next?url=https://x.test/") {
            return HttpResponse{302, "", "../final/./cal.ics#sec", ""};
        }
        return HttpResponse{200, "BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n", "", ""};
    };
    auto rChain = fetchCalendarUrlSecure("GET", "https://cal.example.com/a/b.ics?old=1", {}, "", goodDns, chainHttp);
    CHECK(rChain.ok());
    CHECK(seenPaths.size() == 4);
    if (seenPaths.size() == 4) {
        CHECK(seenPaths[0] == "/a/b.ics?old=1");
        CHECK(seenPaths[1] == "/a/b.ics?new=2");
        CHECK(seenPaths[2] == "/a/next?url=https://x.test/");
        CHECK(seenPaths[3] == "/final/cal.ics");
    }
}

void testAsyncWinHttpCoordinatorConcurrency() {
    struct FakeHandleState {
        std::atomic<int> closeCount{0};
        std::atomic<int> activeUsers{0};
        std::atomic<int> raceViolations{0};
    };

    // 1. 重入关闭测试：在 withHandle 内部同步触发 onSsrfBlocked，验证无死锁且关闭严格延迟到 API 返回之后
    {
        FakeHandleState state;
        using Coord = AsyncRequestCoordinator<FakeHandleState*, std::function<bool(FakeHandleState*)>>;
        std::shared_ptr<Coord> ctx;
        ctx = std::make_shared<Coord>(&state, [&](FakeHandleState* h) {
            if (h->activeUsers.load(std::memory_order_acquire) != 0) {
                h->raceViolations.fetch_add(1, std::memory_order_relaxed);
            }
            h->closeCount.fetch_add(1, std::memory_order_acq_rel);
            ctx->onHandleClosing();
            return true;
        });

        bool ran = ctx->withHandle([&](FakeHandleState* h) {
            h->activeUsers.fetch_add(1, std::memory_order_acq_rel);
            ctx->onSsrfBlocked();
            // 此时 API 尚未返回，句柄不得被提前关闭
            if (h->closeCount.load(std::memory_order_acquire) != 0) {
                h->raceViolations.fetch_add(1, std::memory_order_relaxed);
            }
            h->activeUsers.fetch_sub(1, std::memory_order_acq_rel);
            return false;
        });
        CHECK(!ran);
        CHECK(ctx->isSsrfBlocked());
        CHECK(ctx->isHandleClosing());
        CHECK(state.closeCount.load() == 1);
        CHECK(state.raceViolations.load() == 0);
        // 后续 withHandle 必须安全拒绝，绝不触碰已关闭句柄
        CHECK(!ctx->withHandle([](FakeHandleState*) { return true; }));
    }

    // 2. 高并发压力循环：模拟 WinHTTP 异步回调线程与主线程交错调用 API / SSRF 中止 / HANDLE_CLOSING 排空与对象析构
    constexpr int kIterations = 200;
    int totalCloseCount = 0;
    int totalViolations = 0;

    for (int iter = 0; iter < kIterations; ++iter) {
        auto state = std::make_shared<FakeHandleState>();
        using Coord = AsyncRequestCoordinator<FakeHandleState*, std::function<bool(FakeHandleState*)>>;

        std::thread closingThread;
        std::shared_ptr<Coord>* callbackHolder = nullptr;

        auto ctx = std::make_shared<Coord>(state.get(), [&](FakeHandleState* h) {
            if (h->activeUsers.load(std::memory_order_acquire) != 0) {
                h->raceViolations.fetch_add(1, std::memory_order_relaxed);
            }
            h->closeCount.fetch_add(1, std::memory_order_acq_rel);
            // 模拟 WinHTTP 在关闭句柄后异步投递 HANDLE_CLOSING 并释放 dwContext 持有器
            closingThread = std::thread([holder = callbackHolder]() {
                std::unique_ptr<std::shared_ptr<Coord>> owned(holder);
                (*owned)->onHandleClosing();
            });
            return true;
        });
        callbackHolder = new std::shared_ptr<Coord>(ctx);

        ctx->prepareStage(AsyncWinHttpStage::SendComplete);

        std::thread callbackThread([ctx, iter]() {
            if ((iter % 2) == 0) {
                ctx->recordConnectedIp("127.0.0.1");
                ctx->onSsrfBlocked();
            } else {
                ctx->recordConnectedIp("93.184.216.34");
                ctx->onStageComplete(AsyncWinHttpStage::SendComplete);
            }
        });

        bool apiOk = ctx->withHandle([](FakeHandleState* h) {
            h->activeUsers.fetch_add(1, std::memory_order_acq_rel);
            std::this_thread::yield();
            if (h->closeCount.load(std::memory_order_acquire) != 0) {
                h->raceViolations.fetch_add(1, std::memory_order_relaxed);
            }
            h->activeUsers.fetch_sub(1, std::memory_order_acq_rel);
            return true;
        });

        if (apiOk) {
            auto res = ctx->waitForStage();
            if ((iter % 2) == 0) {
                CHECK(res.ssrfBlocked);
            } else {
                CHECK(res.completed || res.handleClosing);
            }
        }

        // 模拟 AsyncWinHttpCloser 析构：唯一关闭 + 等待 HANDLE_CLOSING 排空
        ctx->requestClose();
        ctx->waitForHandleClosing();

        callbackThread.join();
        if (closingThread.joinable()) {
            closingThread.join();
        }

        totalCloseCount += state->closeCount.load();
        totalViolations += state->raceViolations.load();
    }

    CHECK(totalCloseCount == kIterations);
    CHECK(totalViolations == 0);
}

#ifdef _WIN32
void testRealWinHttpSsrfCallbackLoopback() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        CHECK(false);
        return;
    }

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(listenSock != INVALID_SOCKET);
    if (listenSock == INVALID_SOCKET) {
        return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0; // 让系统分配临时端口
    CHECK(bind(listenSock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(listen(listenSock, 16) == 0);

    sockaddr_in boundAddr{};
    int boundLen = sizeof(boundAddr);
    CHECK(getsockname(listenSock, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen) == 0);
    const uint16_t port = ntohs(boundAddr.sin_port);
    CHECK(port != 0);

    std::atomic<bool> stopServer{false};
    std::thread acceptThread([listenSock, &stopServer]() {
        while (!stopServer.load(std::memory_order_acquire)) {
            SOCKET client = accept(listenSock, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                break;
            }
            closesocket(client);
        }
    });

    // 真实 WinHTTP 异步请求连续 8 轮建连 127.0.0.1：
    // 验证 CONNECTED_TO_SERVER 回调拿到完整 "127.0.0.1"（未被 / sizeof(wchar_t) 截断为 "127.0"），
    // 并触发 SSRF 中止 + HANDLE_CLOSING 完整排空，无双关、无 UAF、无泄漏。
    constexpr int kRealWinHttpRounds = 8;
    for (int i = 0; i < kRealWinHttpRounds; ++i) {
        ParsedUrl url;
        url.scheme = "https";
        url.host = "127.0.0.1";
        url.port = port;
        url.pathAndQuery = "/test.ics";
        std::string connectedIp;
        HttpResponse resp = winHttpRequestForTesting("GET", url, {}, "", 4096, &connectedIp);
        CHECK(connectedIp == "127.0.0.1");
        CHECK(!resp.ok());
        CHECK(resp.error.find("SSRF") != std::string::npos);
    }

    stopServer.store(true, std::memory_order_release);
    closesocket(listenSock);
    acceptThread.join();
}
#endif

double processCpuMillis() {
#ifdef _WIN32
    FILETIME createTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (!GetProcessTimes(GetCurrentProcess(), &createTime, &exitTime, &kernelTime, &userTime)) {
        return 0.0;
    }
    auto toUint64 = [](const FILETIME& ft) -> uint64_t {
        return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
    };
    const uint64_t total100ns = toUint64(kernelTime) + toUint64(userTime);
    return static_cast<double>(total100ns) / 10000.0;
#else
    timespec ts{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0) {
        return 0.0;
    }
    return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) / 1e6;
#endif
}

std::string buildSingleEventIcs(const std::string& uid, const std::string& summary) {
    return "BEGIN:VCALENDAR\r\n"
           "VERSION:2.0\r\n"
           "BEGIN:VEVENT\r\n"
           "UID:" + uid + "\r\n"
           "SUMMARY:" + summary + "\r\n"
           "DTSTART:20260615T091000Z\r\n"
           "DTEND:20260615T094000Z\r\n"
           "END:VEVENT\r\n"
           "END:VCALENDAR\r\n";
}

// 250 ms 窗口内若 worker 处于 100% 单核空转，CPU 耗时约 240+ ms；正常休眠应接近 0 ms。
// 存活性由调用方的恢复用例补充验证（本测量无法区分“睡眠”与“已死”）。
void measureIdleCpuAndSnapshotResponsiveImpl(
    CalendarSyncMonitor& monitor, const CalendarConfig& cfg, int64_t nowSec) {
    const double cpuBefore = processCpuMillis();
    constexpr int kSteps = 5;
    for (int i = 0; i < kSteps; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        auto snap = monitor.snapshot(cfg, nowSec);
        CHECK(!snap.pending);
    }
    const double cpuDeltaMs = processCpuMillis() - cpuBefore;
    CHECK(cpuDeltaMs < 60.0);
}

void testWorkerCancellationNoSpinAndRecovery() {
    const int64_t nowSec = 1781514000; // 2026-06-15 09:00:00Z
    auto goodDns = [](const std::string&, std::string*) -> std::vector<std::string> {
        return {"93.184.216.34"};
    };

    CalendarConfig enabledCfg;
    enabledCfg.enabled = true;
    enabledCfg.refreshMinutes = 15;
    enabledCfg.leadMinutes = 15;

    CalendarConfig disabledCfg = enabledCfg;
    disabledCfg.enabled = false;

    CalendarSource srcA;
    srcA.id = "src-a";
    srcA.name = "Source A";
    srcA.url = "https://cal.example.com/a.ics";
    srcA.kind = SourceKind::Ics;
    srcA.enabled = true;

    CalendarSource srcB;
    srcB.id = "src-b";
    srcB.name = "Source B";
    srcB.url = "https://cal.example.com/b.ics";
    srcB.kind = SourceKind::Ics;
    srcB.enabled = true;

    auto measureIdleCpuAndSnapshotResponsive = [&](CalendarSyncMonitor& monitor, const CalendarConfig& cfg) {
        measureIdleCpuAndSnapshotResponsiveImpl(monitor, cfg, nowSec);
    };

    auto waitForPendingFalse = [&](CalendarSyncMonitor& monitor, const CalendarConfig& cfg) -> bool {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline) {
            if (!monitor.snapshot(cfg, nowSec).pending) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return !monitor.snapshot(cfg, nowSec).pending;
    };

    struct BlockingGate {
        std::mutex mu;
        std::condition_variable cv;
        bool entered = false;
        bool release = false;
        bool exited = false;

        void reset() {
            std::lock_guard lock(mu);
            entered = false;
            release = false;
            exited = false;
        }

        bool waitEntered() {
            std::unique_lock lock(mu);
            return cv.wait_for(lock, std::chrono::seconds(3), [&]() { return entered; });
        }

        void signalRelease() {
            {
                std::lock_guard lock(mu);
                release = true;
            }
            cv.notify_all();
        }

        bool waitExited() {
            std::unique_lock lock(mu);
            return cv.wait_for(lock, std::chrono::seconds(3), [&]() { return exited; });
        }
    };

    CalendarSyncMonitor monitor;
    BlockingGate gate;
    std::atomic<int> srcACalls{0};
    std::atomic<int> srcBCalls{0};

    auto installBlockingTransport = [&]() {
        gate.reset();
        monitor.setTransportForTesting(
            goodDns,
            [&](const std::string&, const ParsedUrl& url, const std::string&,
                const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
                if (url.pathAndQuery == "/b.ics") {
                    srcBCalls.fetch_add(1, std::memory_order_relaxed);
                    return HttpResponse{200, buildSingleEventIcs("ev-b", "B Event"), "", ""};
                }
                srcACalls.fetch_add(1, std::memory_order_relaxed);
                {
                    std::unique_lock lock(gate.mu);
                    gate.entered = true;
                    gate.cv.notify_all();
                    gate.cv.wait_for(lock, std::chrono::seconds(5), [&]() { return gate.release; });
                    gate.exited = true;
                    gate.cv.notify_all();
                }
                return HttpResponse{200, buildSingleEventIcs("ev-a", "A Event"), "", ""};
            });
    };

    // (a) 拉取中禁用同步（triggerRefresh 禁用分支）：取消后 pending 立即清除且 worker 不空转
    installBlockingTransport();
    monitor.triggerRefresh(enabledCfg, {srcA}, {}, true);
    CHECK(gate.waitEntered());
    CHECK(monitor.snapshot(enabledCfg, nowSec).pending);

    monitor.triggerRefresh(disabledCfg, {srcA}, {}, true);
    CHECK(!monitor.snapshot(disabledCfg, nowSec).pending);

    gate.signalRelease();
    CHECK(gate.waitExited());
    measureIdleCpuAndSnapshotResponsive(monitor, disabledCfg);

    // (e1) 禁用后重新启用并触发新刷新（含 force=false 验证 lastPollSec_ 已重置），应正常恢复同步
    std::atomic<int> recoveryCalls{0};
    monitor.setTransportForTesting(
        goodDns,
        [&](const std::string&, const ParsedUrl&, const std::string&,
            const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
            recoveryCalls.fetch_add(1, std::memory_order_relaxed);
            return HttpResponse{200, buildSingleEventIcs("ev-recover-1", "Recovered 1"), "", ""};
        });
    monitor.triggerRefresh(enabledCfg, {srcA}, {}, false);
    CHECK(waitForPendingFalse(monitor, enabledCfg));
    CHECK(recoveryCalls.load() == 1);
    {
        auto snap = monitor.snapshot(enabledCfg, nowSec);
        CHECK(!snap.pending);
        CHECK(snap.statuses.size() == 1);
        if (snap.statuses.size() == 1) {
            CHECK(snap.statuses[0].id == srcA.id);
            CHECK(snap.statuses[0].ok);
        }
    }

    // (b) 拉取中移除日历源（removeSource）：pending 立即清除、源状态移除且 worker 不空转
    installBlockingTransport();
    monitor.triggerRefresh(enabledCfg, {srcA}, {}, true);
    CHECK(gate.waitEntered());
    CHECK(monitor.snapshot(enabledCfg, nowSec).pending);

    monitor.removeSource(srcA.id, {});
    {
        auto snap = monitor.snapshot(enabledCfg, nowSec);
        CHECK(!snap.pending);
        CHECK(snap.statuses.empty());
    }

    gate.signalRelease();
    CHECK(gate.waitExited());
    measureIdleCpuAndSnapshotResponsive(monitor, enabledCfg);

    // (c) 队列任务尚未被 worker 消费前就被取消：worker 必须跳过 executeJob 且不空转
    srcBCalls.store(0, std::memory_order_relaxed);
    installBlockingTransport();
    monitor.triggerRefresh(enabledCfg, {srcA}, {}, true);
    CHECK(gate.waitEntered());

    // 在 Job 1 阻塞于传输层期间，入队 Job 2（srcB）并立即取消，确保 worker 消费前已被标记过期
    monitor.triggerRefresh(enabledCfg, {srcB}, {}, true);
    monitor.triggerRefresh(disabledCfg, {srcB}, {}, true);
    CHECK(!monitor.snapshot(disabledCfg, nowSec).pending);

    gate.signalRelease();
    CHECK(gate.waitExited());
    measureIdleCpuAndSnapshotResponsive(monitor, disabledCfg);
    CHECK(srcBCalls.load() == 0);

    // (e2) 取消后再触发新刷新，验证 worker 仍可正常唤醒并完成新任务
    std::atomic<int> recovery2Calls{0};
    monitor.setTransportForTesting(
        goodDns,
        [&](const std::string&, const ParsedUrl&, const std::string&,
            const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
            recovery2Calls.fetch_add(1, std::memory_order_relaxed);
            return HttpResponse{200, buildSingleEventIcs("ev-recover-2", "Recovered 2"), "", ""};
        });
    monitor.triggerRefresh(enabledCfg, {srcB}, {}, true);
    CHECK(waitForPendingFalse(monitor, enabledCfg));
    CHECK(recovery2Calls.load() == 1);
    {
        auto snap = monitor.snapshot(enabledCfg, nowSec);
        CHECK(!snap.pending);
        CHECK(snap.statuses.size() == 1);
        if (snap.statuses.size() == 1) {
            CHECK(snap.statuses[0].id == srcB.id);
            CHECK(snap.statuses[0].ok);
        }
    }

    // (f) worker 存活期间调用 syncOnceForTesting 推进 latestGen_，不得触发 worker 空转
    CHECK(monitor.syncOnceForTesting(enabledCfg, {srcB}, {}, nowSec));
    CHECK(!monitor.snapshot(enabledCfg, nowSec).pending);
    measureIdleCpuAndSnapshotResponsive(monitor, enabledCfg);

    monitor.stop();
    CHECK(!monitor.snapshot(enabledCfg, nowSec).pending);
}

void testStopRaceAndRemoveSourceBackoffReset() {
    const int64_t nowSec = 1781514000;
    auto goodDns = [](const std::string&, std::string*) -> std::vector<std::string> {
        return {"93.184.216.34"};
    };

    CalendarConfig enabledCfg;
    enabledCfg.enabled = true;
    enabledCfg.refreshMinutes = 15;
    enabledCfg.leadMinutes = 15;

    CalendarSource srcA;
    srcA.id = "src-a";
    srcA.name = "Source A";
    srcA.url = "https://cal.example.com/a.ics";
    srcA.kind = SourceKind::Ics;
    srcA.enabled = true;

    // (1) stop() 之后 triggerRefresh 必须被拒绝：pending 不得卡在 true，也不得复活 worker。
    {
        CalendarSyncMonitor monitor;
        std::atomic<int> calls{0};
        monitor.setTransportForTesting(
            goodDns,
            [&](const std::string&, const ParsedUrl&, const std::string&,
                const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
                calls.fetch_add(1, std::memory_order_relaxed);
                return HttpResponse{200, buildSingleEventIcs("ev-stop", "Stop Race"), "", ""};
            });
        monitor.triggerRefresh(enabledCfg, {srcA}, {}, true);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (monitor.snapshot(enabledCfg, nowSec).pending && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(!monitor.snapshot(enabledCfg, nowSec).pending);
        monitor.stop();
        monitor.triggerRefresh(enabledCfg, {srcA}, {}, true);
        CHECK(!monitor.snapshot(enabledCfg, nowSec).pending);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(calls.load() == 1);
        measureIdleCpuAndSnapshotResponsiveImpl(monitor, enabledCfg, nowSec);
    }

    // (2) removeSource 后退避必须清零：剩余源的下一轮周期轮询立即到期，而非等满 refreshMinutes。
    {
        CalendarSyncMonitor monitor;
        std::atomic<int> calls{0};
        monitor.setTransportForTesting(
            goodDns,
            [&](const std::string&, const ParsedUrl&, const std::string&,
                const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
                calls.fetch_add(1, std::memory_order_relaxed);
                return HttpResponse{200, buildSingleEventIcs("ev-backoff", "Backoff Reset"), "", ""};
            });
        monitor.triggerRefresh(enabledCfg, {srcA}, {}, true);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (monitor.snapshot(enabledCfg, nowSec).pending && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(!monitor.snapshot(enabledCfg, nowSec).pending);
        CHECK(calls.load() == 1);
        monitor.removeSource(srcA.id, {});
        // 退避已清零：shouldPoll 立即返回 true，下一次 triggerRefresh(force=false) 不得被旧 backoff 挡住。
        CHECK(monitor.shouldPoll(enabledCfg, nowSec));
        monitor.triggerRefresh(enabledCfg, {srcA}, {}, false);
        const auto deadline2 = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (monitor.snapshot(enabledCfg, nowSec).pending && std::chrono::steady_clock::now() < deadline2) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(!monitor.snapshot(enabledCfg, nowSec).pending);
        CHECK(calls.load() == 2);
        monitor.stop();
    }
}

void testCancelGroupAndCoordinatorCancellation() {
    // 1. CancelGroup basic registration, RAII auto-unregister, cancel-all, pre-cancelled reject, and reset
    {
        CancelGroup group;
        CHECK(!group.isCancelled());
        CHECK(group.activeCount() == 0);

        std::atomic<int> cancelA{0};
        std::atomic<int> cancelB{0};
        std::atomic<int> cancelScoped{0};

        {
            CancelGroup::ScopedRegistration scoped(&group, [&]() { cancelScoped.fetch_add(1); });
            CHECK(group.activeCount() == 1);
        }
        CHECK(group.activeCount() == 0);
        CHECK(cancelScoped.load() == 0);

        {
            CancelGroup::ScopedRegistration regA(&group, [&]() { cancelA.fetch_add(1); });
            CancelGroup::ScopedRegistration regB(&group, [&]() { cancelB.fetch_add(1); });
            CHECK(group.activeCount() == 2);

            group.cancel();
            CHECK(group.isCancelled());
            CHECK(group.activeCount() == 0);
            CHECK(cancelA.load() == 1);
            CHECK(cancelB.load() == 1);

            // Second cancel is idempotent
            group.cancel();
            CHECK(cancelA.load() == 1);
            CHECK(cancelB.load() == 1);

            // Registering while already cancelled rejects registration cleanly
            std::atomic<int> lateCancel{0};
            CancelGroup::ScopedRegistration regLate(&group, [&]() { lateCancel.fetch_add(1); });
            CHECK(!regLate.registered());
            CHECK(lateCancel.load() == 0);
            CHECK(group.activeCount() == 0);
        }

        // Reset allows new registrations
        group.reset();
        CHECK(!group.isCancelled());
        std::atomic<int> afterReset{0};
        {
            CancelGroup::ScopedRegistration regAfter(&group, [&]() { afterReset.fetch_add(1); });
            CHECK(group.activeCount() == 1);
            CHECK(afterReset.load() == 0);
        }
        CHECK(group.activeCount() == 0);
    }

    // 2. AsyncRequestCoordinator wakes immediately from long waitForStage on CancelGroup::cancel()
    {
        struct DummyHandle {
            std::atomic<int> closed{0};
        };
        DummyHandle dh;
        using Coord = AsyncRequestCoordinator<DummyHandle*, std::function<bool(DummyHandle*)>>;
        std::shared_ptr<Coord> coord;
        coord = std::make_shared<Coord>(&dh, [&](DummyHandle* h) {
            h->closed.fetch_add(1, std::memory_order_acq_rel);
            coord->onHandleClosing();
            return true;
        });

        CancelGroup group;
        coord->prepareStage(AsyncWinHttpStage::ReadComplete);
        std::atomic<bool> waiting{false};
        AsyncWinHttpWaitResult waitRes;

        std::thread waiter([&]() {
            CancelGroup::ScopedRegistration reg(&group, [coord]() { coord->onCancelled(); });
            waiting.store(true, std::memory_order_release);
            waitRes = coord->waitForStage();
        });

        while (!waiting.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        const auto t0 = std::chrono::steady_clock::now();
        group.cancel();
        waiter.join();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();

        CHECK(elapsedMs < 500);
        CHECK(waitRes.cancelled);
        CHECK(!waitRes.completed);
        CHECK(!waitRes.ssrfBlocked);
        CHECK(coord->isCancelled());
        CHECK(dh.closed.load() == 1);
    }

    // 3. Concurrent CancelGroup stress test (register/unregister racing with cancel/reset)
    {
        CancelGroup group;
        std::atomic<bool> stop{false};
        std::atomic<int> cancelInvocations{0};
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&]() {
                while (!stop.load(std::memory_order_acquire)) {
                    CancelGroup::ScopedRegistration reg(&group, [&]() {
                        cancelInvocations.fetch_add(1, std::memory_order_relaxed);
                    });
                    std::this_thread::yield();
                }
            });
        }
        for (int i = 0; i < 40; ++i) {
            group.cancel();
            std::this_thread::yield();
            group.reset();
        }
        stop.store(true, std::memory_order_release);
        for (auto& w : workers) {
            w.join();
        }
        CHECK(group.activeCount() == 0);
        CHECK(cancelInvocations.load() >= 0);
    }
}

void testEmptySourcesNoPollAndNoStateRevChurn() {
    CalendarSyncMonitor monitor;
    CalendarConfig cfg{};
    cfg.enabled = true;
    cfg.refreshMinutes = 15;
    cfg.leadMinutes = 15;

    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "dotisle_cal_empty_test";
    const int64_t nowSec = 1781481600;

    // 首次启用但无订阅源：应立即进入静默哨兵态，后续 shouldPoll 返回 false 且不反复递增 stateRev
    const uint64_t revBefore = monitor.snapshotRevision();
    monitor.triggerRefresh(cfg, {}, tempDir, false);
    CHECK(!monitor.shouldPoll(cfg, nowSec));
    CHECK(!monitor.shouldPoll(cfg, nowSec + 3600));
    const uint64_t revAfterFirst = monitor.snapshotRevision();
    CHECK(revAfterFirst == revBefore); // 原本就无旧状态，幂等不递增

    // 反复调用空源 triggerRefresh 不产生任何 stateRev 抖动
    for (int i = 0; i < 10; ++i) {
        monitor.triggerRefresh(cfg, {}, tempDir, false);
    }
    CHECK(monitor.snapshotRevision() == revAfterFirst);
    CHECK(!monitor.shouldPoll(cfg, nowSec + 7200));

    // 禁用日历后再重新启用但仍无源，依然保持静默
    cfg.enabled = false;
    monitor.triggerRefresh(cfg, {}, tempDir, false);
    CHECK(!monitor.shouldPoll(cfg, nowSec));
    cfg.enabled = true;
    monitor.triggerRefresh(cfg, {}, tempDir, false);
    CHECK(!monitor.shouldPoll(cfg, nowSec));

    monitor.stop();
}

} // namespace

int main() {
    testUrlAndSsrfValidation();
    testRedirectAndDnsRebindingDefense();
    testIcsParsingFoldingEscapingAndTimezones();
    testRruleExdateAndRecurrenceId();
    testCalDavXmlAndCountdownLifecycle();
    testWebcalNormalizationAndLocalIcsFileSource();
    testIcsDurationOverflowAndEdgeCases();
    testWinHttpConnectedIpExtraction();
    testRedirectUrlRfc3986Resolution();
    testAsyncWinHttpCoordinatorConcurrency();
    testWorkerCancellationNoSpinAndRecovery();
    testStopRaceAndRemoveSourceBackoffReset();
    testCancelGroupAndCoordinatorCancellation();
    testEmptySourcesNoPollAndNoStateRevChurn();
#ifdef _WIN32
    testRealWinHttpSsrfCallbackLoopback();
#endif
    std::printf("calendar_sync_test: passed=%d failed=%d\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
