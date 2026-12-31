#pragma once
#include "calendar_winhttp_guard.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace island::calendar {

constexpr size_t kMaxCalendarSources = 16;
constexpr size_t kMaxRedirects = 5;
constexpr size_t kMaxResponseBytes = 4 * 1024 * 1024;
constexpr int kDefaultRefreshMinutes = 15;
constexpr int kMinRefreshMinutes = 1;
constexpr int kMaxRefreshMinutes = 1440;
constexpr int kDefaultLeadMinutes = 15;
constexpr int kMinLeadMinutes = 1;
constexpr int kMaxLeadMinutes = 180;
/// 启用日历但当前无任何订阅源时写入 nextPollSec_ 的静默哨兵值，阻断空轮询与 stateRev_ 空转自增。
constexpr int64_t kNoSourcesPollSentinel = std::numeric_limits<int64_t>::max();

enum class SourceKind {
    Ics,
    CalDav,
    LocalFile,
};

struct CalendarConfig {
    bool enabled = false;
    int refreshMinutes = kDefaultRefreshMinutes;
    int leadMinutes = kDefaultLeadMinutes;

    void clamp();
};

struct CalendarSource {
    std::string id;
    std::string name;
    std::string url;
    SourceKind kind = SourceKind::Ics;
    std::string username;
    bool enabled = true;
    bool hasCredential = false;
    bool operator==(const CalendarSource&) const noexcept = default;
};

struct CalendarEvent {
    std::string uid;
    std::string sourceId;
    std::string sourceName;
    std::string summary;
    std::string location;
    std::string meetingUrl;
    int64_t startSec = 0;
    int64_t endSec = 0;
    bool allDay = false;
    bool cancelled = false;
    bool hasRecurrenceId = false;
    int64_t recurrenceIdSec = 0;
};

struct CalendarCountdown {
    std::string uid;
    std::string sourceId;
    std::string sourceName;
    std::string summary;
    std::string location;
    std::string meetingUrl;
    int64_t startSec = 0;
    int64_t endSec = 0;
    bool allDay = false;
    bool ongoing = false;
    int64_t remainingSec = 0;
    float progress = 0.0f;
};

struct CalendarSourceStatus {
    std::string id;
    std::string name;
    SourceKind kind = SourceKind::Ics;
    bool enabled = true;
    bool ok = false;
    size_t eventCount = 0;
    int64_t lastSyncSec = 0;
    std::string error;
};

struct CalendarSyncSnapshot {
    bool pending = false;
    int64_t lastSyncSec = 0;
    std::string lastError;
    std::vector<CalendarSourceStatus> statuses;
    std::optional<CalendarCountdown> activeEvent;
    std::vector<CalendarCountdown> upcomingEvents;
};

struct ParsedUrl {
    std::string scheme;
    std::string host;
    uint16_t port = 443;
    std::string pathAndQuery;
    bool isIpv6Literal = false;
};

struct HttpResponse {
    int statusCode = 0;
    std::string body;
    std::string locationHeader;
    std::string error;

    bool ok() const noexcept { return error.empty() && statusCode >= 200 && statusCode < 300; }
};

using DnsResolverFn = std::function<std::vector<std::string>(const std::string& host, std::string* errorOut)>;
using HttpRequestFn = std::function<HttpResponse(
    const std::string& method,
    const ParsedUrl& url,
    const std::string& pinnedIp,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    size_t maxResponseBytes)>;

std::string sourceKindToString(SourceKind kind);
std::optional<SourceKind> parseSourceKind(std::string_view text);
bool isValidSourceId(std::string_view id);

// 严格网络安全校验：支持 webcal(s):// 自动转 https://，拒绝非公网 IP、localhost、内网域名及不安全重定向。
std::string normalizeCalendarUrl(std::string_view raw);
bool validateLocalIcsPath(std::string_view utf8Path, std::string* errorOut = nullptr);
bool parseHttpsUrl(std::string_view url, ParsedUrl& out, std::string* errorOut = nullptr);
bool isBlockedHostname(std::string_view host);
bool isPublicIpAddress(std::string_view ipText);
bool validateCalendarUrl(std::string_view url, std::string* errorOut = nullptr);
std::string resolveRedirectUrl(const ParsedUrl& current, std::string_view location);
HttpResponse fetchCalendarUrlSecure(
    const std::string& method,
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    const DnsResolverFn& dnsResolver,
    const HttpRequestFn& httpTransport,
    size_t maxRedirects = kMaxRedirects,
    size_t maxResponseBytes = kMaxResponseBytes);
#ifdef _WIN32
HttpResponse winHttpRequestForTesting(
    const std::string& method,
    const ParsedUrl& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    size_t maxResponseBytes,
    std::string* connectedIpOut = nullptr);
#endif

// RFC 5545 ICS 与 CalDAV XML 解析。
std::string unfoldIcsLines(std::string_view raw);
std::string unescapeIcsText(std::string_view text);
int scoreMeetingUrlDomain(std::string_view url);
std::string extractMeetingUrlFromText(std::string_view text);
std::vector<std::string> extractCalDavCalendarData(std::string_view xmlBody);
std::vector<CalendarEvent> parseIcsEvents(
    std::string_view icsText,
    std::string_view sourceId,
    std::string_view sourceName,
    int64_t windowStartSec,
    int64_t windowEndSec,
    std::string* errorOut = nullptr);

// 倒计时筛选与格式化（无有效日程时严格返回 std::nullopt，绝不伪造数据）。
std::optional<CalendarCountdown> selectActiveCountdown(
    const std::vector<CalendarEvent>& events,
    int64_t nowSec,
    int leadMinutes);
std::vector<CalendarCountdown> collectUpcomingEvents(
    const std::vector<CalendarEvent>& events,
    int64_t nowSec,
    int64_t horizonSec,
    size_t maxItems = 6);
std::string formatCountdownCompact(const CalendarCountdown& countdown);
std::string formatTimeRange(int64_t startSec, int64_t endSec, bool allDay);

struct CalendarTestStage {
    std::string stage; // "config" | "dns" | "tls" | "http" | "auth" | "parse"
    bool ok = false;
    std::string code;
    std::string detail;
    int64_t latencyMs = 0;
};

struct CalendarSourceTestResult {
    bool ok = false;
    std::string stage;       // failing stage ("config"/"dns"/"tls"/"http"/"auth"/"parse") or "ok"
    std::string code;        // "ok" | "config_invalid" | "dns_failed" | "ssrf_blocked" | "tls_error" | "http_error" | "auth_failed" | "parse_error" | "file_error"
    std::string message;     // human-readable Chinese diagnosis
    std::string remediation; // actionable Chinese remediation suggestion
    int httpStatus = 0;
    size_t eventCount = 0;
    int64_t totalLatencyMs = 0;
    std::vector<CalendarTestStage> stages;
};

CalendarSourceTestResult testCalendarSourceDryRun(
    const CalendarSource& source,
    const std::string& secret,
    int64_t nowSec,
    const DnsResolverFn& dnsResolver = {},
    const HttpRequestFn& httpTransport = {});

// Windows DPAPI 凭据安全存储（严禁明文落盘或写入日志）。
bool saveCalendarCredentialDpapi(
    const std::filesystem::path& dataDir,
    const std::string& sourceId,
    const std::string& username,
    const std::string& secret,
    std::string* errorOut = nullptr);
bool loadCalendarCredentialDpapi(
    const std::filesystem::path& dataDir,
    const std::string& sourceId,
    std::string& usernameOut,
    std::string& secretOut);
void removeCalendarCredentialDpapi(const std::filesystem::path& dataDir, const std::string& sourceId);
bool hasCalendarCredentialDpapi(const std::filesystem::path& dataDir, const std::string& sourceId);

// 后台异步日历同步引擎（常驻后台线程 + 条件变量唤醒，永不阻塞 IPC 线程）。
class CalendarSyncMonitor {
public:
    CalendarSyncMonitor() = default;
    ~CalendarSyncMonitor();

    CalendarSyncMonitor(const CalendarSyncMonitor&) = delete;
    CalendarSyncMonitor& operator=(const CalendarSyncMonitor&) = delete;

    void setTransportForTesting(DnsResolverFn dnsResolver, HttpRequestFn httpTransport);
    /// 无锁快速判断当前时间是否到达下一次同步周期，避免主线程 tick 高频加锁或磁盘 IO。
    bool shouldPoll(const CalendarConfig& cfg, int64_t nowSec) const noexcept;
    void triggerRefresh(
        const CalendarConfig& cfg,
        const std::vector<CalendarSource>& sources,
        const std::filesystem::path& dataDir,
        bool force = false);
    bool syncOnceForTesting(
        const CalendarConfig& cfg,
        const std::vector<CalendarSource>& sources,
        const std::filesystem::path& dataDir,
        int64_t nowSec);
    CalendarSyncSnapshot snapshot(const CalendarConfig& cfg, int64_t nowSec) const;
    uint64_t snapshotRevision() const noexcept { return stateRev_.load(std::memory_order_acquire); }
    std::optional<CalendarCountdown> activeCountdown(const CalendarConfig& cfg, int64_t nowSec) const;
    std::vector<CalendarEvent> eventsSnapshot() const;
    void removeSource(const std::string& sourceId, const std::filesystem::path& dataDir);
    void stop();

private:
    struct Job {
        uint64_t gen = 0;
        CalendarConfig cfg;
        std::vector<CalendarSource> sources;
        std::filesystem::path dataDir;
    };

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<CalendarEvent> events_;
    std::vector<CalendarSourceStatus> statuses_;
    int64_t lastSyncSec_ = 0;
    std::string lastError_;
    Job nextJob_{};
    uint64_t latestGen_ = 0;
    bool stopping_ = false;
    std::atomic<bool> pending_{false};
    std::atomic<uint64_t> stateRev_{1};
    std::atomic<int64_t> nextPollSec_{0};
    int64_t lastPollSec_ = 0;
    DnsResolverFn customDns_;
    HttpRequestFn customHttp_;
    CancelGroup cancelGroup_;
    std::jthread worker_;

    void executeJob(const Job& job, int64_t nowSec);
    void workerLoop(std::stop_token stopToken);
};

} // namespace island::calendar
