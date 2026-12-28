#include "calendar_sync.h"
#include "calendar_duration.h"
#include "calendar_winhttp_guard.h"
#include "local_ics_path_core.h"
#include "utf8_util.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>
#include "handles.h"
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <unordered_map>

namespace island::calendar {
namespace {

constexpr int64_t kSecondsPerMinute = 60;
constexpr int64_t kSecondsPerHour = 3600;
constexpr int64_t kSecondsPerDay = 86400;
constexpr int kMaxRruleIterations = 4096;
constexpr int kMaxEventsPerSource = 2048;

int64_t unixNowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string asciiLower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string asciiUpper(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

std::string trimAscii(std::string_view input) {
    size_t start = 0;
    while (start < input.size() && (input[start] == ' ' || input[start] == '\t' || input[start] == '\r' || input[start] == '\n')) {
        ++start;
    }
    size_t end = input.size();
    while (end > start && (input[end - 1] == ' ' || input[end - 1] == '\t' || input[end - 1] == '\r' || input[end - 1] == '\n')) {
        --end;
    }
    return std::string(input.substr(start, end - start));
}

bool parseUnsignedInt(std::string_view s, int& out) {
    if (s.empty() || s.size() > 9) return false;
    int64_t val = 0;
    for (unsigned char ch : s) {
        if (!std::isdigit(ch)) return false;
        val = val * 10 + (ch - '0');
    }
    if (val > std::numeric_limits<int>::max()) return false;
    out = static_cast<int>(val);
    return true;
}

bool parseSignedInt(std::string_view s, int& out) {
    if (s.empty()) return false;
    int sign = 1;
    if (s[0] == '+') {
        s.remove_prefix(1);
    } else if (s[0] == '-') {
        sign = -1;
        s.remove_prefix(1);
    }
    int mag = 0;
    if (!parseUnsignedInt(s, mag)) return false;
    out = sign * mag;
    return true;
}

// Howard Hinnant 公历日期与 Unix 天数互转（精确、跨平台、无时区副作用）。
int64_t daysFromCivil(int y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

struct CivilDate {
    int year = 1970;
    int month = 1;
    int day = 1;
};

CivilDate civilFromDays(int64_t z) noexcept {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    y += (m <= 2) ? 1 : 0;
    return {y, static_cast<int>(m), static_cast<int>(d)};
}

bool isLeapYear(int y) noexcept {
    return (y % 4 == 0) && (y % 100 != 0 || y % 400 == 0);
}

int daysInMonth(int y, int m) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeapYear(y)) return 29;
    return kDays[m - 1];
}

// 0 = Sunday .. 6 = Saturday
int weekdayFromDays(int64_t z) noexcept {
    int w = static_cast<int>((z + 4) % 7);
    if (w < 0) w += 7;
    return w;
}

int64_t localUtcOffsetSeconds() {
    std::time_t now = std::time(nullptr);
    std::tm localTm{};
    std::tm gmTm{};
#ifdef _WIN32
    localtime_s(&localTm, &now);
    gmtime_s(&gmTm, &now);
#else
    localtime_r(&now, &localTm);
    gmtime_r(&now, &gmTm);
#endif
    int64_t localDays = daysFromCivil(localTm.tm_year + 1900, static_cast<unsigned>(localTm.tm_mon + 1), static_cast<unsigned>(localTm.tm_mday));
    int64_t gmDays = daysFromCivil(gmTm.tm_year + 1900, static_cast<unsigned>(gmTm.tm_mon + 1), static_cast<unsigned>(gmTm.tm_mday));
    int64_t localSec = localDays * kSecondsPerDay + localTm.tm_hour * 3600 + localTm.tm_min * 60 + localTm.tm_sec;
    int64_t gmSec = gmDays * kSecondsPerDay + gmTm.tm_hour * 3600 + gmTm.tm_min * 60 + gmTm.tm_sec;
    return localSec - gmSec;
}

bool isPublicIpv4Bytes(const uint8_t b[4]) noexcept {
    const uint8_t a = b[0];
    const uint8_t c = b[1];
    const uint8_t d = b[2];
    if (a == 0) return false;                                 // 0.0.0.0/8
    if (a == 10) return false;                                // 10.0.0.0/8 (RFC1918)
    if (a == 100 && (c & 0xC0) == 64) return false;           // 100.64.0.0/10 (CGNAT)
    if (a == 127) return false;                               // 127.0.0.0/8 (loopback)
    if (a == 169 && c == 254) return false;                   // 169.254.0.0/16 (link-local)
    if (a == 172 && (c >= 16 && c <= 31)) return false;       // 172.16.0.0/12 (RFC1918)
    if (a == 192 && c == 0 && d == 0) return false;           // 192.0.0.0/24
    if (a == 192 && c == 0 && d == 2) return false;           // 192.0.2.0/24 (TEST-NET-1)
    if (a == 192 && c == 168) return false;                   // 192.168.0.0/16 (RFC1918)
    if (a == 198 && (c == 18 || c == 19)) return false;       // 198.18.0.0/15 (benchmark)
    if (a == 198 && c == 51 && d == 100) return false;        // 198.51.100.0/24 (TEST-NET-2)
    if (a == 203 && c == 0 && d == 113) return false;         // 203.0.113.0/24 (TEST-NET-3)
    if (a >= 224) return false;                               // 224.0.0.0/4 multicast + 240.0.0.0/4 reserved
    return true;
}

bool isPublicIpv6Bytes(const uint8_t b[16]) noexcept {
    bool allZero = true;
    for (int i = 0; i < 16; ++i) {
        if (b[i] != 0) {
            allZero = false;
            break;
        }
    }
    if (allZero) return false; // ::/128

    bool loopback = true;
    for (int i = 0; i < 15; ++i) {
        if (b[i] != 0) {
            loopback = false;
            break;
        }
    }
    if (loopback && b[15] == 1) return false; // ::1/128

    // IPv4-mapped IPv6 ::ffff:0:0/96
    bool v4Mapped = true;
    for (int i = 0; i < 10; ++i) {
        if (b[i] != 0) {
            v4Mapped = false;
            break;
        }
    }
    if (v4Mapped && b[10] == 0xff && b[11] == 0xff) {
        return isPublicIpv4Bytes(b + 12);
    }

    // IPv4-compatible IPv6 ::a.b.c.d/96
    bool v4Compat = true;
    for (int i = 0; i < 12; ++i) {
        if (b[i] != 0) {
            v4Compat = false;
            break;
        }
    }
    if (v4Compat) {
        return isPublicIpv4Bytes(b + 12);
    }

    // NAT64 well-known prefix 64:ff9b::/96
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xff && b[3] == 0x9b) {
        bool zeroMid = true;
        for (int i = 4; i < 12; ++i) {
            if (b[i] != 0) {
                zeroMid = false;
                break;
            }
        }
        if (zeroMid) return isPublicIpv4Bytes(b + 12);
    }

    // 6to4 2002::/16 (embedded IPv4 at bytes 2..5)
    if (b[0] == 0x20 && b[1] == 0x02) {
        return isPublicIpv4Bytes(b + 2);
    }

    if ((b[0] & 0xfe) == 0xfc) return false;                    // fc00::/7 (ULA)
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return false;    // fe80::/10 (link-local)
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0xc0) return false;    // fec0::/10 (site-local deprecated)
    if (b[0] == 0xff) return false;                             // ff00::/8 (multicast)
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0d && b[3] == 0xb8) return false; // 2001:db8::/32 docs
    return true;
}

bool parseIpLiteral(std::string_view text, bool& isPublic) noexcept {
    std::string cleaned(text);
    if (cleaned.size() >= 2 && cleaned.front() == '[' && cleaned.back() == ']') {
        cleaned = cleaned.substr(1, cleaned.size() - 2);
    }
    // 去掉 IPv6 作用域后缀（如 fe80::1%eth0）
    if (auto pct = cleaned.find('%'); pct != std::string::npos) {
        cleaned.resize(pct);
    }
    if (cleaned.empty()) return false;

    uint8_t v4[4]{};
    if (inet_pton(AF_INET, cleaned.c_str(), v4) == 1) {
        isPublic = isPublicIpv4Bytes(v4);
        return true;
    }
    uint8_t v6[16]{};
    if (inet_pton(AF_INET6, cleaned.c_str(), v6) == 1) {
        isPublic = isPublicIpv6Bytes(v6);
        return true;
    }
    return false;
}

std::string base64Encode(std::string_view input) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= input.size()) {
        uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16) |
                     (static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1])) << 8) |
                     static_cast<uint32_t>(static_cast<unsigned char>(input[i + 2]));
        out.push_back(kTable[(v >> 18) & 0x3f]);
        out.push_back(kTable[(v >> 12) & 0x3f]);
        out.push_back(kTable[(v >> 6) & 0x3f]);
        out.push_back(kTable[v & 0x3f]);
        i += 3;
    }
    size_t rem = input.size() - i;
    if (rem == 1) {
        uint32_t v = static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16;
        out.push_back(kTable[(v >> 18) & 0x3f]);
        out.push_back(kTable[(v >> 12) & 0x3f]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16) |
                     (static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1])) << 8);
        out.push_back(kTable[(v >> 18) & 0x3f]);
        out.push_back(kTable[(v >> 12) & 0x3f]);
        out.push_back(kTable[(v >> 6) & 0x3f]);
        out.push_back('=');
    }
    return out;
}

std::vector<std::string> systemDnsResolve(const std::string& host, std::string* errorOut) {
    std::vector<std::string> ips;
#ifdef _WIN32
    static const bool wsaReady = []() {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    if (!wsaReady) {
        if (errorOut) *errorOut = "Winsock 初始化失败";
        return ips;
    }
#endif
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        if (errorOut) *errorOut = "DNS 解析失败";
        return ips;
    }
    std::set<std::string> seen;
    for (addrinfo* cur = res; cur != nullptr; cur = cur->ai_next) {
        char buf[INET6_ADDRSTRLEN]{};
        if (cur->ai_family == AF_INET) {
            auto* sa = reinterpret_cast<const sockaddr_in*>(cur->ai_addr);
            if (inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) {
                if (seen.insert(buf).second) ips.emplace_back(buf);
            }
        } else if (cur->ai_family == AF_INET6) {
            auto* sa = reinterpret_cast<const sockaddr_in6*>(cur->ai_addr);
            if (inet_ntop(AF_INET6, &sa->sin6_addr, buf, sizeof(buf))) {
                if (seen.insert(buf).second) ips.emplace_back(buf);
            }
        }
    }
    freeaddrinfo(res);
    if (ips.empty() && errorOut) {
        *errorOut = "DNS 未返回有效 IP 地址";
    }
    return ips;
}

void zeroString(std::string& s) {
    if (s.empty()) return;
#ifdef _WIN32
    SecureZeroMemory(s.data(), s.size());
#else
    volatile char* p = s.data();
    for (size_t i = 0; i < s.size(); ++i) p[i] = '\0';
#endif
    s.clear();
}

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view s) {
    return island::utf8::utf8ToWide(s);
}

std::string wideToUtf8(std::wstring_view w) {
    return island::utf8::wideToUtf8(w);
}

void zeroWString(std::wstring& s) {
    if (s.empty()) return;
#ifdef _WIN32
    SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
#else
    volatile wchar_t* p = s.data();
    for (size_t i = 0; i < s.size(); ++i) p[i] = L'\0';
#endif
    s.clear();
}

struct WinHttpCloseHandleOp {
    bool operator()(HINTERNET h) const noexcept {
        return WinHttpCloseHandle(h) != FALSE;
    }
};

using WinHttpAsyncContext = AsyncRequestCoordinator<HINTERNET, WinHttpCloseHandleOp>;

struct WStringZeroGuard {
    std::wstring& target;
    ~WStringZeroGuard() noexcept { zeroWString(target); }
};

struct AsyncWinHttpCloser {
    std::shared_ptr<WinHttpAsyncContext> ctx;
    ~AsyncWinHttpCloser() noexcept {
        if (ctx) {
            ctx->requestClose();
            ctx->waitForHandleClosing();
        }
    }
};

struct ConnectedIpCaptureGuard {
    std::shared_ptr<WinHttpAsyncContext> ctx;
    std::string* out = nullptr;
    ~ConnectedIpCaptureGuard() noexcept {
        if (out && ctx) {
            *out = ctx->lastConnectedIp();
        }
    }
};

void CALLBACK winHttpAsyncCallback(
    HINTERNET /*hInternet*/,
    DWORD_PTR dwContext,
    DWORD dwInternetStatus,
    LPVOID lpvStatusInformation,
    DWORD dwStatusInformationLength) {
    if (dwContext == 0) {
        return;
    }
    auto* holder = reinterpret_cast<std::shared_ptr<WinHttpAsyncContext>*>(dwContext);
    if (!holder || !(*holder)) {
        return;
    }
    // 回调栈帧持有 shared_ptr 副本，确保堆上上下文在本次回调返回前绝不会被析构
    std::shared_ptr<WinHttpAsyncContext> ctx = *holder;

    switch (dwInternetStatus) {
    case WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER: {
        if (!lpvStatusInformation || dwStatusInformationLength == 0) {
            ctx->onSsrfBlocked();
            return;
        }
        // Microsoft Learn 规范：CONNECTED_TO_SERVER 的 dwStatusInformationLength 单位为 WCHAR 字符数（含 NUL），不是字节数
        const std::wstring_view ipWide = extractConnectedServerIpWide(
            reinterpret_cast<const wchar_t*>(lpvStatusInformation),
            static_cast<size_t>(dwStatusInformationLength));
        const std::string ipUtf8 = wideToUtf8(ipWide);
        ctx->recordConnectedIp(ipUtf8);
        if (ipUtf8.empty() || !isPublicIpAddress(ipUtf8)) {
            ctx->onSsrfBlocked();
        }
        break;
    }
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        ctx->onStageComplete(AsyncWinHttpStage::SendComplete);
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        ctx->onStageComplete(AsyncWinHttpStage::HeadersAvailable);
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: {
        DWORD avail = 0;
        if (lpvStatusInformation && dwStatusInformationLength >= sizeof(DWORD)) {
            avail = *reinterpret_cast<const DWORD*>(lpvStatusInformation);
        }
        ctx->onStageComplete(AsyncWinHttpStage::DataAvailable, static_cast<uint32_t>(avail));
        break;
    }
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        ctx->onStageComplete(AsyncWinHttpStage::ReadComplete, static_cast<uint32_t>(dwStatusInformationLength));
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
        DWORD errCode = 0;
        if (lpvStatusInformation && dwStatusInformationLength >= sizeof(WINHTTP_ASYNC_RESULT)) {
            errCode = reinterpret_cast<const WINHTTP_ASYNC_RESULT*>(lpvStatusInformation)->dwError;
        }
        ctx->onRequestError(static_cast<uint32_t>(errCode));
        break;
    }
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: {
        // HANDLE_CLOSING 是 WinHTTP 对该句柄发出的最后一个回调：释放 dwContext 持有器并标记排空完成
        std::unique_ptr<std::shared_ptr<WinHttpAsyncContext>> ownedHolder(holder);
        ctx->onHandleClosing();
        break;
    }
    default:
        break;
    }
}

HttpResponse winHttpRequestImpl(
    const std::string& method,
    const ParsedUrl& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    size_t maxResponseBytes,
    std::string* connectedIpOut,
    CancelGroup* cancelGroup = nullptr) {
    HttpResponse resp;
    if (cancelGroup && cancelGroup->isCancelled()) {
        resp.error = "日历同步已取消";
        return resp;
    }
    // 禁用系统代理/PAC 并启用异步模式（WINHTTP_FLAG_ASYNC）：
    // 异步模式配合堆上 shared_ptr 上下文与 HANDLE_CLOSING 排空，确保 SSRF 中止时句柄/上下文生命周期安全。
    island::UniqueWinHttp session(WinHttpOpen(
        L"DotIsle-Calendar/6.0.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        WINHTTP_FLAG_ASYNC));
    if (!session) {
        resp.error = "WinHTTP 会话初始化失败";
        return resp;
    }
    WinHttpSetTimeouts(session.get(), 8000, 8000, 8000, 15000);

    std::wstring wHost = utf8ToWide(url.host);
    std::wstring wPath = utf8ToWide(url.pathAndQuery.empty() ? "/" : url.pathAndQuery);
    std::wstring wMethod = utf8ToWide(method);

    island::UniqueWinHttp connect(WinHttpConnect(session.get(), wHost.c_str(), url.port, 0));
    if (!connect) {
        resp.error = "无法连接到日历服务器";
        return resp;
    }

    HINTERNET rawReq = WinHttpOpenRequest(
        connect.get(),
        wMethod.c_str(),
        wPath.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!rawReq) {
        resp.error = "创建 HTTPS 请求失败";
        return resp;
    }

    // 禁用自动重定向，确保每一跳重定向都重新执行 HTTPS + SSRF/DNS 校验。
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(rawReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    // headerBlock 与 body 声明在 AsyncWinHttpCloser 之前，确保析构时先等待 HANDLE_CLOSING 再清零/释放缓冲区
    std::wstring headerBlock;
    WStringZeroGuard headerZeroer{headerBlock};
    for (const auto& [k, v] : headers) {
        if (k.find_first_of("\r\n") != std::string::npos || v.find_first_of("\r\n") != std::string::npos) {
            continue;
        }
        headerBlock += utf8ToWide(k);
        headerBlock += L": ";
        headerBlock += utf8ToWide(v);
        headerBlock += L"\r\n";
    }
    std::string body;

    auto ctx = std::make_shared<WinHttpAsyncContext>(rawReq, WinHttpCloseHandleOp{});
    auto* callbackHolder = new std::shared_ptr<WinHttpAsyncContext>(ctx);
    DWORD_PTR dwCtx = reinterpret_cast<DWORD_PTR>(callbackHolder);
    if (!WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &dwCtx, sizeof(dwCtx))) {
        delete callbackHolder;
        WinHttpCloseHandle(rawReq);
        resp.error = "初始化 WinHTTP 请求上下文失败";
        return resp;
    }

    // 建连瞬间二次校验实际对端 IP，封堵 DNS Rebinding TOCTOU，并订阅 HANDLE_CLOSING 排空回调
    const DWORD callbackFlags =
        WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
        WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER |
        WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;
    if (WinHttpSetStatusCallback(rawReq, winHttpAsyncCallback, callbackFlags, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        DWORD_PTR zeroCtx = 0;
        WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &zeroCtx, sizeof(zeroCtx));
        delete callbackHolder;
        WinHttpCloseHandle(rawReq);
        resp.error = "初始化 SSRF 状态回调失败";
        return resp;
    }

    // 析构顺序：先 cancelReg（注销取消回调），再 closer（关闭句柄并等待 HANDLE_CLOSING），再 captureIp，再 body，再 headerZeroer
    ConnectedIpCaptureGuard captureIp{ctx, connectedIpOut};
    AsyncWinHttpCloser closer{ctx};
    CancelGroup::ScopedRegistration cancelReg(cancelGroup, [weakCtx = std::weak_ptr<WinHttpAsyncContext>(ctx)] {
        if (auto c = weakCtx.lock()) {
            c->onCancelled();
        }
    });
    if (!cancelReg.registered()) {
        resp.error = "日历同步已取消";
        return resp;
    }

    LPVOID bodyPtr = requestBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(requestBody.data());
    DWORD bodyLen = static_cast<DWORD>(requestBody.size());
    ctx->prepareStage(AsyncWinHttpStage::SendComplete);
    const bool sendStarted = ctx->withHandle([&](HINTERNET h) {
        return WinHttpSendRequest(
            h,
            headerBlock.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerBlock.c_str(),
            headerBlock.empty() ? 0 : static_cast<DWORD>(headerBlock.size()),
            bodyPtr,
            bodyLen,
            bodyLen,
            dwCtx) != FALSE;
    });
    if (!sendStarted) {
        resp.error = ctx->isSsrfBlocked() ? "目标连接解析到非公网 IP，已中止（SSRF 防护）" : "HTTPS 请求发送失败";
        return resp;
    }
    const auto sendRes = ctx->waitForStage();
    if (sendRes.ssrfBlocked) {
        resp.error = "目标连接解析到非公网 IP，已中止（SSRF 防护）";
        return resp;
    }
    if (!sendRes.completed) {
        resp.error = "HTTPS 请求发送失败";
        return resp;
    }

    ctx->prepareStage(AsyncWinHttpStage::HeadersAvailable);
    const bool recvStarted = ctx->withHandle([](HINTERNET h) {
        return WinHttpReceiveResponse(h, nullptr) != FALSE;
    });
    if (!recvStarted) {
        resp.error = ctx->isSsrfBlocked() ? "目标连接解析到非公网 IP，已中止（SSRF 防护）" : "等待日历服务器响应超时或失败";
        return resp;
    }
    const auto recvRes = ctx->waitForStage();
    if (recvRes.ssrfBlocked) {
        resp.error = "目标连接解析到非公网 IP，已中止（SSRF 防护）";
        return resp;
    }
    if (!recvRes.completed) {
        resp.error = "等待日历服务器响应超时或失败";
        return resp;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    const bool statusOk = ctx->withHandle([&](HINTERNET h) {
        return WinHttpQueryHeaders(
            h,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX) != FALSE;
    });
    if (!statusOk) {
        resp.error = "读取 HTTP 状态码失败";
        return resp;
    }
    resp.statusCode = static_cast<int>(status);

    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        DWORD locSize = 0;
        ctx->withHandle([&](HINTERNET h) {
            WinHttpQueryHeaders(h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &locSize, WINHTTP_NO_HEADER_INDEX);
            return true;
        });
        if (locSize > 0 && locSize <= 16384) {
            std::wstring locBuf(locSize / sizeof(wchar_t), L'\0');
            const bool locOk = ctx->withHandle([&](HINTERNET h) {
                return WinHttpQueryHeaders(h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, locBuf.data(), &locSize, WINHTTP_NO_HEADER_INDEX) != FALSE;
            });
            if (locOk) {
                while (!locBuf.empty() && locBuf.back() == L'\0') locBuf.pop_back();
                resp.locationHeader = wideToUtf8(locBuf);
            }
        }
        return resp;
    }

    for (;;) {
        ctx->prepareStage(AsyncWinHttpStage::DataAvailable);
        const bool queryStarted = ctx->withHandle([](HINTERNET h) {
            return WinHttpQueryDataAvailable(h, nullptr) != FALSE;
        });
        if (!queryStarted) {
            resp.error = ctx->isSsrfBlocked() ? "目标连接解析到非公网 IP，已中止（SSRF 防护）" : "读取响应数据失败";
            return resp;
        }
        const auto availRes = ctx->waitForStage();
        if (availRes.ssrfBlocked) {
            resp.error = "目标连接解析到非公网 IP，已中止（SSRF 防护）";
            return resp;
        }
        if (!availRes.completed) {
            resp.error = "读取响应数据失败";
            return resp;
        }
        const DWORD avail = static_cast<DWORD>(availRes.value);
        if (avail == 0) break;
        if (body.size() + avail > maxResponseBytes) {
            resp.error = "日历响应体超过安全大小限制";
            return resp;
        }
        const size_t oldSize = body.size();
        body.resize(oldSize + avail);

        ctx->prepareStage(AsyncWinHttpStage::ReadComplete);
        const bool readStarted = ctx->withHandle([&](HINTERNET h) {
            return WinHttpReadData(h, body.data() + oldSize, avail, nullptr) != FALSE;
        });
        if (!readStarted) {
            resp.error = ctx->isSsrfBlocked() ? "目标连接解析到非公网 IP，已中止（SSRF 防护）" : "读取响应流中断";
            return resp;
        }
        const auto readRes = ctx->waitForStage();
        if (readRes.ssrfBlocked) {
            resp.error = "目标连接解析到非公网 IP，已中止（SSRF 防护）";
            return resp;
        }
        if (!readRes.completed) {
            resp.error = "读取响应流中断";
            return resp;
        }
        const DWORD readBytes = static_cast<DWORD>(readRes.value);
        body.resize(oldSize + readBytes);
        if (readBytes == 0) break;
    }
    resp.body = std::move(body);
    return resp;
}

HttpResponse winHttpRequest(
    const std::string& method,
    const ParsedUrl& url,
    const std::string& /*pinnedIp*/,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    size_t maxResponseBytes) {
    return winHttpRequestImpl(method, url, headers, requestBody, maxResponseBytes, nullptr);
}
#endif

// ---------- 时区偏移解析（VTIMEZONE + 常见 IANA / Windows 时区表） ----------

bool parseUtcOffsetToken(std::string_view token, int64_t& offsetSec) {
    // 格式：+0800, -0500, +0530, +08:00, -04:30, +080000
    std::string s = trimAscii(token);
    if (s.size() < 5) return false;
    int sign = 1;
    if (s[0] == '+') sign = 1;
    else if (s[0] == '-') sign = -1;
    else return false;

    std::string digits;
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] == ':') continue;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        digits.push_back(s[i]);
    }
    if (digits.size() != 4 && digits.size() != 6) return false;
    int hh = 0, mm = 0, ss = 0;
    if (!parseUnsignedInt(std::string_view(digits).substr(0, 2), hh)) return false;
    if (!parseUnsignedInt(std::string_view(digits).substr(2, 2), mm)) return false;
    if (digits.size() == 6 && !parseUnsignedInt(std::string_view(digits).substr(4, 2), ss)) return false;
    if (hh > 14 || mm > 59 || ss > 59) return false;
    offsetSec = sign * (static_cast<int64_t>(hh) * 3600 + static_cast<int64_t>(mm) * 60 + ss);
    return true;
}

std::optional<int64_t> lookupKnownTimezoneOffset(std::string_view rawTzid) {
    std::string tz = trimAscii(rawTzid);
    if (tz.size() >= 2 && tz.front() == '"' && tz.back() == '"') {
        tz = tz.substr(1, tz.size() - 2);
    }
    if (tz.empty()) return std::nullopt;

    std::string upper = asciiUpper(tz);
    if (upper == "UTC" || upper == "GMT" || upper == "ETC/UTC" || upper == "ETC/GMT" || upper == "Z") {
        return 0;
    }
    if (upper.starts_with("UTC+") || upper.starts_with("UTC-") || upper.starts_with("GMT+") || upper.starts_with("GMT-")) {
        int64_t off = 0;
        if (parseUtcOffsetToken(std::string_view(upper).substr(3), off)) return off;
    }

    static const std::unordered_map<std::string, int64_t> kTzTable = {
        {"ASIA/SHANGHAI", 8 * 3600},
        {"ASIA/CHONGQING", 8 * 3600},
        {"ASIA/HARBIN", 8 * 3600},
        {"ASIA/HONG_KONG", 8 * 3600},
        {"ASIA/TAIPEI", 8 * 3600},
        {"ASIA/MACAU", 8 * 3600},
        {"ASIA/SINGAPORE", 8 * 3600},
        {"CHINA STANDARD TIME", 8 * 3600},
        {"TAIPEI STANDARD TIME", 8 * 3600},
        {"SINGAPORE STANDARD TIME", 8 * 3600},
        {"ASIA/TOKYO", 9 * 3600},
        {"TOKYO STANDARD TIME", 9 * 3600},
        {"ASIA/SEOUL", 9 * 3600},
        {"KOREA STANDARD TIME", 9 * 3600},
        {"ASIA/KOLKATA", 5 * 3600 + 1800},
        {"ASIA/CALCUTTA", 5 * 3600 + 1800},
        {"INDIA STANDARD TIME", 5 * 3600 + 1800},
        {"ASIA/DUBAI", 4 * 3600},
        {"ARABIAN STANDARD TIME", 4 * 3600},
        {"EUROPE/LONDON", 0},
        {"GMT STANDARD TIME", 0},
        {"EUROPE/BERLIN", 1 * 3600},
        {"EUROPE/PARIS", 1 * 3600},
        {"EUROPE/ZURICH", 1 * 3600},
        {"W. EUROPE STANDARD TIME", 1 * 3600},
        {"CENTRAL EUROPE STANDARD TIME", 1 * 3600},
        {"ROMANCE STANDARD TIME", 1 * 3600},
        {"AMERICA/NEW_YORK", -5 * 3600},
        {"EASTERN STANDARD TIME", -5 * 3600},
        {"AMERICA/CHICAGO", -6 * 3600},
        {"CENTRAL STANDARD TIME", -6 * 3600},
        {"AMERICA/DENVER", -7 * 3600},
        {"MOUNTAIN STANDARD TIME", -7 * 3600},
        {"AMERICA/LOS_ANGELES", -8 * 3600},
        {"PACIFIC STANDARD TIME", -8 * 3600},
        {"AUSTRALIA/SYDNEY", 10 * 3600},
        {"AUS EASTERN STANDARD TIME", 10 * 3600},
    };
    if (auto it = kTzTable.find(upper); it != kTzTable.end()) {
        return it->second;
    }
    return std::nullopt;
}

struct ParsedDateTime {
    int64_t epochSec = 0;
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    bool allDay = false;
    int64_t tzOffsetSec = 0;
};

std::optional<int64_t> lookupChronoTimezoneOffset(std::string_view rawTzid, int y, int m, int d, int hh, int mm, int ss) {
    std::string tz = trimAscii(rawTzid);
    if (tz.size() >= 2 && tz.front() == '"' && tz.back() == '"') {
        tz = tz.substr(1, tz.size() - 2);
    }
    if (tz.empty()) return std::nullopt;
    try {
        const auto* zone = std::chrono::locate_zone(tz);
        if (!zone) return std::nullopt;
        auto localDays = std::chrono::local_days{
            std::chrono::year{y} / std::chrono::month{static_cast<unsigned>(m)} / std::chrono::day{static_cast<unsigned>(d)}};
        auto localTp = localDays + std::chrono::hours{hh} + std::chrono::minutes{mm} + std::chrono::seconds{ss};
        auto info = zone->get_info(localTp);
        return std::chrono::duration_cast<std::chrono::seconds>(info.first.offset).count();
    } catch (...) {
        return std::nullopt;
    }
}

bool parseIcsTimestamp(
    std::string_view rawValue,
    std::string_view valueTypeParam,
    std::string_view tzidParam,
    const std::unordered_map<std::string, int64_t>& vtzOffsets,
    ParsedDateTime& out) {
    std::string val = trimAscii(rawValue);
    if (val.empty()) return false;

    const bool forceDate = asciiUpper(valueTypeParam) == "DATE";
    if (forceDate || (val.size() == 8 && val.find('T') == std::string::npos)) {
        if (val.size() != 8) return false;
        int y = 0, m = 0, d = 0;
        if (!parseUnsignedInt(std::string_view(val).substr(0, 4), y) ||
            !parseUnsignedInt(std::string_view(val).substr(4, 2), m) ||
            !parseUnsignedInt(std::string_view(val).substr(6, 2), d)) {
            return false;
        }
        if (y < 1970 || y > 2200 || m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m)) {
            return false;
        }
        int64_t offset = localUtcOffsetSeconds();
        if (!tzidParam.empty()) {
            std::string tzKey = asciiUpper(trimAscii(tzidParam));
            if (auto it = vtzOffsets.find(tzKey); it != vtzOffsets.end()) {
                offset = it->second;
            } else if (auto known = lookupKnownTimezoneOffset(tzidParam)) {
                offset = *known;
            }
        }
        out.year = y;
        out.month = m;
        out.day = d;
        out.hour = 0;
        out.minute = 0;
        out.second = 0;
        out.allDay = true;
        out.tzOffsetSec = offset;
        out.epochSec = daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d)) * kSecondsPerDay - offset;
        return true;
    }

    // YYYYMMDDTHHMMSS[Z]
    bool isUtc = false;
    if (val.back() == 'Z' || val.back() == 'z') {
        isUtc = true;
        val.pop_back();
    }
    if (val.size() != 15 || (val[8] != 'T' && val[8] != 't')) return false;

    int y = 0, m = 0, d = 0, hh = 0, mm = 0, ss = 0;
    if (!parseUnsignedInt(std::string_view(val).substr(0, 4), y) ||
        !parseUnsignedInt(std::string_view(val).substr(4, 2), m) ||
        !parseUnsignedInt(std::string_view(val).substr(6, 2), d) ||
        !parseUnsignedInt(std::string_view(val).substr(9, 2), hh) ||
        !parseUnsignedInt(std::string_view(val).substr(11, 2), mm) ||
        !parseUnsignedInt(std::string_view(val).substr(13, 2), ss)) {
        return false;
    }
    if (y < 1970 || y > 2200 || m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m)) return false;
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 60) return false;
    if (ss == 60) ss = 59;

    int64_t offset = 0;
    if (!isUtc) {
        if (!tzidParam.empty()) {
            std::string tzKey = asciiUpper(trimAscii(tzidParam));
            if (tzKey.size() >= 2 && tzKey.front() == '"' && tzKey.back() == '"') {
                tzKey = tzKey.substr(1, tzKey.size() - 2);
            }
            // 优先用 C++23 IANA 时区数据库精确换算（自动处理夏令时 DST）
            if (auto dstOff = lookupChronoTimezoneOffset(tzidParam, y, m, d, hh, mm, ss)) {
                offset = *dstOff;
            } else if (auto it = vtzOffsets.find(tzKey); it != vtzOffsets.end()) {
                offset = it->second;
            } else if (auto known = lookupKnownTimezoneOffset(tzidParam)) {
                offset = *known;
            } else {
                offset = localUtcOffsetSeconds();
            }
        } else {
            offset = localUtcOffsetSeconds();
        }
    }

    int64_t days = daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    int64_t civilSec = days * kSecondsPerDay + static_cast<int64_t>(hh) * 3600 + static_cast<int64_t>(mm) * 60 + ss;
    out.year = y;
    out.month = m;
    out.day = d;
    out.hour = hh;
    out.minute = mm;
    out.second = ss;
    out.allDay = false;
    out.tzOffsetSec = offset;
    out.epochSec = civilSec - offset;
    return true;
}

struct ByDaySpec {
    int ordinal = 0; // 0 = any, +1..+5, -1..-5
    int weekday = 0; // 0=SU..6=SA
};

struct RRule {
    std::string freq;
    int interval = 1;
    int count = 0;
    std::optional<int64_t> untilSec;
    std::vector<ByDaySpec> byDay;
    std::vector<int> byMonthDay;
    std::vector<int> byMonth;
    bool valid = false;
};

std::optional<int> parseWeekdayCode(std::string_view code) {
    if (code == "SU") return 0;
    if (code == "MO") return 1;
    if (code == "TU") return 2;
    if (code == "WE") return 3;
    if (code == "TH") return 4;
    if (code == "FR") return 5;
    if (code == "SA") return 6;
    return std::nullopt;
}

RRule parseRRule(std::string_view raw, const std::unordered_map<std::string, int64_t>& vtzOffsets) {
    RRule rule;
    std::string s = asciiUpper(trimAscii(raw));
    size_t pos = 0;
    while (pos < s.size()) {
        size_t semi = s.find(';', pos);
        std::string_view part = (semi == std::string::npos) ? std::string_view(s).substr(pos) : std::string_view(s).substr(pos, semi - pos);
        pos = (semi == std::string::npos) ? s.size() : semi + 1;
        auto eq = part.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view k = part.substr(0, eq);
        std::string_view v = part.substr(eq + 1);
        if (k == "FREQ") {
            if (v == "DAILY" || v == "WEEKLY" || v == "MONTHLY" || v == "YEARLY") {
                rule.freq = std::string(v);
            }
        } else if (k == "INTERVAL") {
            int iv = 1;
            if (parseUnsignedInt(v, iv) && iv >= 1) rule.interval = std::min(iv, 1000);
        } else if (k == "COUNT") {
            int cnt = 0;
            if (parseUnsignedInt(v, cnt) && cnt >= 1) rule.count = std::min(cnt, kMaxRruleIterations);
        } else if (k == "UNTIL") {
            ParsedDateTime untilDt{};
            if (parseIcsTimestamp(v, "", "", vtzOffsets, untilDt)) {
                int64_t u = untilDt.epochSec;
                if (untilDt.allDay) u += kSecondsPerDay - 1;
                rule.untilSec = u;
            }
        } else if (k == "BYDAY") {
            size_t bpos = 0;
            constexpr size_t kMaxByDayEntries = 64;
            while (bpos < v.size() && rule.byDay.size() < kMaxByDayEntries) {
                size_t comma = v.find(',', bpos);
                std::string_view tok = (comma == std::string_view::npos) ? v.substr(bpos) : v.substr(bpos, comma - bpos);
                bpos = (comma == std::string_view::npos) ? v.size() : comma + 1;
                if (tok.size() < 2) continue;
                auto wd = parseWeekdayCode(tok.substr(tok.size() - 2));
                if (!wd) continue;
                int ord = 0;
                if (tok.size() > 2) {
                    if (!parseSignedInt(tok.substr(0, tok.size() - 2), ord)) continue;
                    if (ord < -53 || ord > 53) continue;
                }
                const bool dup = std::ranges::any_of(rule.byDay, [&](const ByDaySpec& existing) {
                    return existing.ordinal == ord && existing.weekday == *wd;
                });
                if (!dup) rule.byDay.push_back({ord, *wd});
            }
        } else if (k == "BYMONTHDAY") {
            size_t bpos = 0;
            constexpr size_t kMaxByMonthDayEntries = 64;
            while (bpos < v.size() && rule.byMonthDay.size() < kMaxByMonthDayEntries) {
                size_t comma = v.find(',', bpos);
                std::string_view tok = (comma == std::string_view::npos) ? v.substr(bpos) : v.substr(bpos, comma - bpos);
                bpos = (comma == std::string_view::npos) ? v.size() : comma + 1;
                int md = 0;
                if (parseSignedInt(tok, md) && md >= -31 && md <= 31 && md != 0) {
                    if (std::ranges::find(rule.byMonthDay, md) == rule.byMonthDay.end()) {
                        rule.byMonthDay.push_back(md);
                    }
                }
            }
        } else if (k == "BYMONTH") {
            size_t bpos = 0;
            constexpr size_t kMaxByMonthEntries = 12;
            while (bpos < v.size() && rule.byMonth.size() < kMaxByMonthEntries) {
                size_t comma = v.find(',', bpos);
                std::string_view tok = (comma == std::string_view::npos) ? v.substr(bpos) : v.substr(bpos, comma - bpos);
                bpos = (comma == std::string_view::npos) ? v.size() : comma + 1;
                int mo = 0;
                if (parseUnsignedInt(tok, mo) && mo >= 1 && mo <= 12) {
                    if (std::ranges::find(rule.byMonth, mo) == rule.byMonth.end()) {
                        rule.byMonth.push_back(mo);
                    }
                }
            }
        }
    }
    rule.valid = !rule.freq.empty();
    return rule;
}

std::vector<int64_t> expandRRuleStarts(
    const ParsedDateTime& dtStart,
    const RRule& rule,
    int64_t durationSec,
    int64_t windowStartSec,
    int64_t windowEndSec) {
    std::vector<int64_t> result;
    if (!rule.valid) return result;

    const int64_t timeOfDaySec = static_cast<int64_t>(dtStart.hour) * 3600 +
                                 static_cast<int64_t>(dtStart.minute) * 60 + dtStart.second;
    const int64_t startDay = daysFromCivil(dtStart.year, static_cast<unsigned>(dtStart.month), static_cast<unsigned>(dtStart.day));
    int emittedCount = 0;

    auto tryEmitDay = [&](int64_t dayNum) -> bool {
        int64_t occSec = dayNum * kSecondsPerDay + timeOfDaySec - dtStart.tzOffsetSec;
        if (occSec < dtStart.epochSec) return true;
        if (rule.untilSec && occSec > *rule.untilSec) return false;
        if (occSec > windowEndSec) return false;
        ++emittedCount;
        if (occSec + std::max<int64_t>(0, durationSec) >= windowStartSec) {
            result.push_back(occSec);
        }
        if (rule.count > 0 && emittedCount >= rule.count) return false;
        return true;
    };

    // 当无 COUNT 限制且 DTSTART 远早于窗口起点时，数学快进避免 4096 次上限截断历史日常日程
    const int64_t windowStartDay = (windowStartSec - std::max<int64_t>(0, durationSec)) / kSecondsPerDay - 2;
    const int64_t effectiveEndSec = rule.untilSec ? std::min(windowEndSec, *rule.untilSec) : windowEndSec;
    const int64_t maxTargetDay = effectiveEndSec / kSecondsPerDay + 2;
    const int64_t safeInterval = std::max<int64_t>(1, rule.interval);

    // 跨所有嵌套循环的全局步数预算，防恶意超长 BYDAY/BYMONTH 组合与空匹配规则触发 CPU DoS
    constexpr int kMaxRruleWorkSteps = 16384;
    int workSteps = 0;
    auto consumeWorkStep = [&]() noexcept -> bool {
        return ++workSteps <= kMaxRruleWorkSteps;
    };

    if (rule.freq == "DAILY") {
        int64_t startIter = 0;
        if (rule.count == 0 && startDay < windowStartDay) {
            int64_t diffDays = windowStartDay - startDay;
            startIter = std::max<int64_t>(0, diffDays / safeInterval - 1);
        }
        std::optional<int64_t> prevDayNum;
        for (int iter = 0; iter < kMaxRruleIterations; ++iter) {
            if (!consumeWorkStep()) break;
            int64_t dayNum = startDay + (startIter + static_cast<int64_t>(iter)) * safeInterval;
            if (prevDayNum && dayNum <= *prevDayNum) break;
            prevDayNum = dayNum;
            if (dayNum > maxTargetDay) break;
            CivilDate cd = civilFromDays(dayNum);
            if (!rule.byMonth.empty() && std::ranges::find(rule.byMonth, cd.month) == rule.byMonth.end()) {
                continue;
            }
            if (!rule.byDay.empty()) {
                int wd = weekdayFromDays(dayNum);
                bool match = std::ranges::any_of(rule.byDay, [wd](const ByDaySpec& b) { return b.weekday == wd; });
                if (!match) continue;
            }
            if (!tryEmitDay(dayNum)) break;
        }
    } else if (rule.freq == "WEEKLY") {
        int startWd = weekdayFromDays(startDay);
        // 周一作为 RFC 5545 默认 WKST=MO 周起点
        int offsetFromMon = (startWd + 6) % 7;
        int64_t weekStartMon = startDay - offsetFromMon;
        std::vector<int> targetWeekdays;
        if (rule.byDay.empty()) {
            targetWeekdays.push_back(startWd);
        } else {
            for (const auto& b : rule.byDay) targetWeekdays.push_back(b.weekday);
            std::ranges::sort(targetWeekdays, [](int a, int b) {
                return ((a + 6) % 7) < ((b + 6) % 7);
            });
            targetWeekdays.erase(std::unique(targetWeekdays.begin(), targetWeekdays.end()), targetWeekdays.end());
        }
        int64_t startIter = 0;
        if (rule.count == 0 && weekStartMon < windowStartDay) {
            int64_t stepDays = 7LL * safeInterval;
            startIter = std::max<int64_t>(0, (windowStartDay - weekStartMon) / stepDays - 1);
        }
        bool keepGoing = true;
        std::optional<int64_t> prevWeekMon;
        for (int iter = 0; iter < kMaxRruleIterations && keepGoing; ++iter) {
            if (!consumeWorkStep()) break;
            int64_t curMon = weekStartMon + (startIter + static_cast<int64_t>(iter)) * 7 * safeInterval;
            if (prevWeekMon && curMon <= *prevWeekMon) break;
            prevWeekMon = curMon;
            if (curMon > maxTargetDay) break;
            for (int wd : targetWeekdays) {
                if (!consumeWorkStep()) {
                    keepGoing = false;
                    break;
                }
                int64_t dayNum = curMon + ((wd + 6) % 7);
                if (dayNum < startDay) continue;
                CivilDate cd = civilFromDays(dayNum);
                if (!rule.byMonth.empty() && std::ranges::find(rule.byMonth, cd.month) == rule.byMonth.end()) {
                    continue;
                }
                if (!tryEmitDay(dayNum)) {
                    keepGoing = false;
                    break;
                }
            }
        }
    } else if (rule.freq == "MONTHLY") {
        int64_t startIter = 0;
        if (rule.count == 0 && startDay < windowStartDay) {
            CivilDate wcd = civilFromDays(windowStartDay);
            int64_t diffMonths = (static_cast<int64_t>(wcd.year) * 12 + (wcd.month - 1)) -
                                 (static_cast<int64_t>(dtStart.year) * 12 + (dtStart.month - 1));
            if (diffMonths > safeInterval) {
                startIter = diffMonths / safeInterval - 1;
            }
        }
        bool keepGoing = true;
        std::optional<int64_t> prevTotalMonths;
        for (int iter = 0; iter < kMaxRruleIterations && keepGoing; ++iter) {
            if (!consumeWorkStep()) break;
            const int64_t baseMonths = static_cast<int64_t>(dtStart.year) * 12 + (dtStart.month - 1);
            const int64_t stepIdx = startIter + static_cast<int64_t>(iter);
            if (stepIdx < 0 || stepIdx > (2201LL * 12LL) / safeInterval) break;
            int64_t totalMonths = baseMonths + stepIdx * safeInterval;
            if (prevTotalMonths && totalMonths <= *prevTotalMonths) break;
            prevTotalMonths = totalMonths;
            if (totalMonths < 0) break;
            int y = static_cast<int>(totalMonths / 12);
            int m = static_cast<int>(totalMonths % 12) + 1;
            if (y > 2200) break;
            if (daysFromCivil(y, static_cast<unsigned>(m), 1u) > maxTargetDay) break;
            if (!rule.byMonth.empty() && std::ranges::find(rule.byMonth, m) == rule.byMonth.end()) {
                continue;
            }
            int dim = daysInMonth(y, m);
            std::vector<int> candidateDays;
            if (!rule.byMonthDay.empty()) {
                for (int md : rule.byMonthDay) {
                    if (!consumeWorkStep()) {
                        keepGoing = false;
                        break;
                    }
                    int actual = (md > 0) ? md : (dim + 1 + md);
                    if (actual >= 1 && actual <= dim) candidateDays.push_back(actual);
                }
            } else if (!rule.byDay.empty()) {
                for (const auto& b : rule.byDay) {
                    if (!consumeWorkStep()) {
                        keepGoing = false;
                        break;
                    }
                    std::vector<int> matching;
                    for (int d = 1; d <= dim; ++d) {
                        if (!consumeWorkStep()) {
                            keepGoing = false;
                            break;
                        }
                        if (weekdayFromDays(daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d))) == b.weekday) {
                            matching.push_back(d);
                        }
                    }
                    if (!keepGoing) break;
                    if (b.ordinal == 0) {
                        candidateDays.insert(candidateDays.end(), matching.begin(), matching.end());
                    } else if (b.ordinal > 0 && static_cast<size_t>(b.ordinal) <= matching.size()) {
                        candidateDays.push_back(matching[static_cast<size_t>(b.ordinal - 1)]);
                    } else if (b.ordinal < 0 && static_cast<size_t>(-b.ordinal) <= matching.size()) {
                        candidateDays.push_back(matching[matching.size() - static_cast<size_t>(-b.ordinal)]);
                    }
                }
            } else {
                if (dtStart.day <= dim) candidateDays.push_back(dtStart.day);
            }
            if (!keepGoing) break;
            std::ranges::sort(candidateDays);
            candidateDays.erase(std::unique(candidateDays.begin(), candidateDays.end()), candidateDays.end());
            for (int d : candidateDays) {
                int64_t dayNum = daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
                if (dayNum < startDay) continue;
                if (!tryEmitDay(dayNum)) {
                    keepGoing = false;
                    break;
                }
            }
        }
    } else if (rule.freq == "YEARLY") {
        int64_t startIter = 0;
        if (rule.count == 0 && startDay < windowStartDay) {
            CivilDate wcd = civilFromDays(windowStartDay);
            int64_t diffYears = static_cast<int64_t>(wcd.year) - dtStart.year;
            if (diffYears > safeInterval) {
                startIter = diffYears / safeInterval - 1;
            }
        }
        bool keepGoing = true;
        std::optional<int64_t> prevYear;
        for (int iter = 0; iter < kMaxRruleIterations && keepGoing; ++iter) {
            if (!consumeWorkStep()) break;
            const int64_t stepIdx = startIter + static_cast<int64_t>(iter);
            if (stepIdx < 0 || stepIdx > 2201LL / safeInterval) break;
            const int64_t y64 = static_cast<int64_t>(dtStart.year) + stepIdx * safeInterval;
            if (prevYear && y64 <= *prevYear) break;
            prevYear = y64;
            if (y64 < 1970 || y64 > 2200) break;
            const int y = static_cast<int>(y64);
            if (daysFromCivil(y, 1u, 1u) > maxTargetDay) break;
            std::vector<int> months = rule.byMonth.empty() ? std::vector<int>{dtStart.month} : rule.byMonth;
            std::ranges::sort(months);
            months.erase(std::unique(months.begin(), months.end()), months.end());
            for (int m : months) {
                if (!consumeWorkStep()) {
                    keepGoing = false;
                    break;
                }
                if (daysFromCivil(y, static_cast<unsigned>(m), 1u) > maxTargetDay) {
                    keepGoing = false;
                    break;
                }
                int dim = daysInMonth(y, m);
                std::vector<int> candidateDays;
                if (!rule.byMonthDay.empty()) {
                    for (int md : rule.byMonthDay) {
                        if (!consumeWorkStep()) {
                            keepGoing = false;
                            break;
                        }
                        int actual = (md > 0) ? md : (dim + 1 + md);
                        if (actual >= 1 && actual <= dim) candidateDays.push_back(actual);
                    }
                } else if (!rule.byDay.empty()) {
                    for (const auto& b : rule.byDay) {
                        if (!consumeWorkStep()) {
                            keepGoing = false;
                            break;
                        }
                        std::vector<int> matching;
                        for (int d = 1; d <= dim; ++d) {
                            if (!consumeWorkStep()) {
                                keepGoing = false;
                                break;
                            }
                            if (weekdayFromDays(daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d))) == b.weekday) {
                                matching.push_back(d);
                            }
                        }
                        if (!keepGoing) break;
                        if (b.ordinal == 0) {
                            candidateDays.insert(candidateDays.end(), matching.begin(), matching.end());
                        } else if (b.ordinal > 0 && static_cast<size_t>(b.ordinal) <= matching.size()) {
                            candidateDays.push_back(matching[static_cast<size_t>(b.ordinal - 1)]);
                        } else if (b.ordinal < 0 && static_cast<size_t>(-b.ordinal) <= matching.size()) {
                            candidateDays.push_back(matching[matching.size() - static_cast<size_t>(-b.ordinal)]);
                        }
                    }
                } else if (dtStart.day <= dim) {
                    candidateDays.push_back(dtStart.day);
                }
                if (!keepGoing) break;
                std::ranges::sort(candidateDays);
                candidateDays.erase(std::unique(candidateDays.begin(), candidateDays.end()), candidateDays.end());
                for (int d : candidateDays) {
                    int64_t dayNum = daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
                    if (dayNum < startDay) continue;
                    if (!tryEmitDay(dayNum)) {
                        keepGoing = false;
                        break;
                    }
                }
                if (!keepGoing) break;
            }
        }
    }
    return result;
}

bool hostMatchesSuffix(std::string_view hostLower, std::string_view suffix) noexcept {
    if (hostLower == suffix) return true;
    if (hostLower.size() > suffix.size() && hostLower.ends_with(suffix)) {
        return hostLower[hostLower.size() - suffix.size() - 1] == '.';
    }
    return false;
}

int scoreMeetingUrlDomainInternal(std::string_view url) {
    ParsedUrl parsed;
    if (!parseHttpsUrl(url, parsed, nullptr)) return 0;
    const std::string host = asciiLower(parsed.host);
    const std::string path = asciiLower(parsed.pathAndQuery);

    // Tier 1 (100分)：主流视频会议平台域名（Zoom / Teams / Google Meet / 腾讯会议 / 飞书 / 钉钉 / Webex 等）
    static constexpr std::string_view kPrimaryMeetingDomains[] = {
        "zoom.us",
        "zoom.com.cn",
        "zoomgov.com",
        "teams.microsoft.com",
        "teams.live.com",
        "teams.microsoft.us",
        "meet.google.com",
        "meeting.tencent.com",
        "voovmeeting.com",
        "wemeet.qq.com",
        "vc.feishu.cn",
        "meetings.feishu.cn",
        "vc.larksuite.com",
        "meetings.larksuite.com",
        "meeting.dingtalk.com",
        "n.dingtalk.com",
        "webex.com",
        "meet.jit.si",
        "gotomeeting.com",
        "goto.com",
        "bluejeans.com",
        "chime.aws",
        "whereby.com",
        "welink.huaweicloud.com",
        "meeting.huaweicloud.com",
        "meeting.163.com",
    };
    for (std::string_view domain : kPrimaryMeetingDomains) {
        if (hostMatchesSuffix(host, domain)) return 100;
    }
    // 飞书/钉钉主域名下显式会议路径也按 Tier 1 识别
    if ((hostMatchesSuffix(host, "feishu.cn") || hostMatchesSuffix(host, "larksuite.com")) &&
        (path.find("/vc/") != std::string::npos || path.find("/meeting") != std::string::npos)) {
        return 100;
    }
    if (hostMatchesSuffix(host, "dingtalk.com") &&
        (path.find("/meeting") != std::string::npos || path.find("/video") != std::string::npos)) {
        return 100;
    }

    // Tier 2 (60分)：企业私有部署会议子域（例如 meet.example.com / vc.corp.com / conf.company.cn）
    static constexpr std::string_view kMeetingSubdomainPrefixes[] = {
        "meet.",
        "meeting.",
        "meetings.",
        "vc.",
        "webex.",
        "zoom.",
        "teams.",
        "conf.",
        "conference.",
        "jitsi.",
        "wemeet.",
    };
    for (std::string_view prefix : kMeetingSubdomainPrefixes) {
        if (host.starts_with(prefix)) return 60;
    }

    // 普通正文网页链接返回 0 分，不作为会议入口误抓
    return 0;
}

std::string extractMeetingUrl(std::string_view text) {
    std::string bestUrl;
    int bestScore = 0;
    size_t searchPos = 0;
    while (searchPos < text.size()) {
        auto pos = text.find("https://", searchPos);
        if (pos == std::string_view::npos) break;
        size_t end = pos;
        while (end < text.size()) {
            unsigned char ch = static_cast<unsigned char>(text[end]);
            if (ch <= 0x20 || ch == '"' || ch == '\'' || ch == '<' || ch == '>' || ch == ')' || ch == ']') break;
            ++end;
        }
        std::string candidate(text.substr(pos, end - pos));
        while (!candidate.empty() &&
               (candidate.back() == '.' || candidate.back() == ',' || candidate.back() == ';' || candidate.back() == ':')) {
            candidate.pop_back();
        }
        if (validateCalendarUrl(candidate)) {
            const int score = scoreMeetingUrlDomainInternal(candidate);
            if (score > bestScore) {
                bestScore = score;
                bestUrl = std::move(candidate);
            }
        }
        searchPos = end;
    }
    return bestUrl;
}

std::string unescapeXmlEntities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            auto semi = s.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 10) {
                std::string_view ent = s.substr(i + 1, semi - i - 1);
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos") { out.push_back('\''); i = semi; continue; }
                if (ent == "#13" || ent == "#xD" || ent == "#xd") { out.push_back('\r'); i = semi; continue; }
                if (ent == "#10" || ent == "#xA" || ent == "#xa") { out.push_back('\n'); i = semi; continue; }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string formatUtcCalDavStamp(int64_t epochSec) {
    int64_t days = epochSec >= 0 ? (epochSec / kSecondsPerDay) : ((epochSec - kSecondsPerDay + 1) / kSecondsPerDay);
    int64_t rem = epochSec - days * kSecondsPerDay;
    CivilDate cd = civilFromDays(days);
    int hh = static_cast<int>(rem / 3600);
    int mm = static_cast<int>((rem % 3600) / 60);
    int ss = static_cast<int>(rem % 60);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d%02d%02dT%02d%02d%02dZ", cd.year, cd.month, cd.day, hh, mm, ss);
    return buf;
}

std::string buildCalDavReportBody(int64_t windowStartSec, int64_t windowEndSec) {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
           "<C:calendar-query xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">"
           "<D:prop><D:getetag/><C:calendar-data/></D:prop>"
           "<C:filter><C:comp-filter name=\"VCALENDAR\"><C:comp-filter name=\"VEVENT\">"
           "<C:time-range start=\"" + formatUtcCalDavStamp(windowStartSec) +
           "\" end=\"" + formatUtcCalDavStamp(windowEndSec) + "\"/>"
           "</C:comp-filter></C:comp-filter></C:filter></C:calendar-query>";
}

} // namespace

void CalendarConfig::clamp() {
    refreshMinutes = std::clamp(refreshMinutes, kMinRefreshMinutes, kMaxRefreshMinutes);
    leadMinutes = std::clamp(leadMinutes, kMinLeadMinutes, kMaxLeadMinutes);
}

std::string sourceKindToString(SourceKind kind) {
    if (kind == SourceKind::CalDav) return "caldav";
    if (kind == SourceKind::LocalFile) return "file";
    return "ics";
}

std::optional<SourceKind> parseSourceKind(std::string_view text) {
    std::string lower = asciiLower(trimAscii(text));
    if (lower == "ics" || lower == "ical" || lower == "webcal") return SourceKind::Ics;
    if (lower == "caldav") return SourceKind::CalDav;
    if (lower == "file" || lower == "local" || lower == "local_ics") return SourceKind::LocalFile;
    return std::nullopt;
}

std::string normalizeCalendarUrl(std::string_view raw) {
    std::string s = trimAscii(raw);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = trimAscii(std::string_view(s).substr(1, s.size() - 2));
    }
    std::string lower = asciiLower(s);
    if (lower.starts_with("webcals://")) {
        return "https://" + s.substr(10);
    }
    if (lower.starts_with("webcal://")) {
        return "https://" + s.substr(9);
    }
    return s;
}

namespace {

bool checkLocalIcsFilesystemNodes(const std::filesystem::path& p, std::string* errorOut) {
#ifdef _WIN32
    const std::wstring wpath = p.wstring();
    if (wpath.size() < 4 || wpath[1] != L':' || (wpath[2] != L'\\' && wpath[2] != L'/')) {
        if (errorOut) *errorOut = "本地日历文件必须为合法本地盘符绝对路径";
        return false;
    }
    wchar_t rootDrive[4] = {wpath[0], L':', L'\\', L'\0'};
    const UINT driveType = GetDriveTypeW(rootDrive);
    if (driveType == DRIVE_REMOTE || driveType == DRIVE_UNKNOWN || driveType == DRIVE_NO_ROOT_DIR) {
        if (errorOut) *errorOut = "禁止通过网络映射盘或无效驱动器读取本地日历";
        return false;
    }

    // 逐级检查路径前缀，阻断文件符号链接、目录符号链接、NTFS Junction 与重解析点
    std::filesystem::path walk;
    bool first = true;
    for (const auto& part : p) {
        walk /= part;
        if (first) {
            first = false;
            continue; // root_name (e.g. "C:")
        }
        if (part == L"\\" || part == L"/") {
            continue; // root_directory
        }
        const DWORD attrs = GetFileAttributesW(walk.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            if (errorOut) *errorOut = "指定的本地日历文件不存在或无法读取";
            return false;
        }
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if (errorOut) *errorOut = "禁止通过符号链接或重解析点读取本地日历文件";
            return false;
        }
    }

    const DWORD leafAttrs = GetFileAttributesW(wpath.c_str());
    if (leafAttrs == INVALID_FILE_ATTRIBUTES ||
        (leafAttrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                      FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_OFFLINE)) != 0) {
        if (errorOut) *errorOut = "指定的本地日历文件不存在或不是常规本地文件";
        return false;
    }
    return true;
#else
    std::filesystem::path walk;
    std::error_code ec;
    for (const auto& part : p) {
        walk /= part;
        if (part == "/") {
            continue;
        }
        ec.clear();
        const auto st = std::filesystem::symlink_status(walk, ec);
        if (ec) {
            if (errorOut) *errorOut = "指定的本地日历文件不存在或无法读取";
            return false;
        }
        if (st.type() == std::filesystem::file_type::symlink) {
            if (errorOut) *errorOut = "禁止通过符号链接读取本地日历文件";
            return false;
        }
    }
    ec.clear();
    const auto leafSt = std::filesystem::symlink_status(p, ec);
    if (ec || leafSt.type() != std::filesystem::file_type::regular) {
        if (errorOut) *errorOut = "指定的本地日历文件不存在或不是常规本地文件";
        return false;
    }
    return true;
#endif
}

bool readLocalIcsFileSecure(std::string_view utf8Path, std::string& contentOut, std::string* errorOut) {
    contentOut.clear();
    if (!validateLocalIcsPath(utf8Path, errorOut)) {
        return false;
    }
#ifdef _WIN32
    const std::wstring wpath = utf8ToWide(utf8Path);
    HANDLE hFile = CreateFileW(
        wpath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (errorOut) *errorOut = "无法打开本地日历文件";
        return false;
    }
    island::UniqueHandle fileGuard(hFile);
    if (GetFileType(hFile) != FILE_TYPE_DISK) {
        if (errorOut) *errorOut = "禁止读取非磁盘设备文件";
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(hFile, &info)) {
        if (errorOut) *errorOut = "无法校验本地日历文件属性";
        return false;
    }
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                                  FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_OFFLINE)) != 0) {
        if (errorOut) *errorOut = "禁止通过符号链接或重解析点读取本地日历文件";
        return false;
    }
    const uint64_t fileSize = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) |
                              static_cast<uint64_t>(info.nFileSizeLow);
    if (fileSize == 0 || fileSize > kMaxResponseBytes) {
        if (errorOut) *errorOut = "本地日历文件为空或超过 4MB 安全上限";
        return false;
    }
    contentOut.reserve(static_cast<size_t>(fileSize));
    char buf[8192];
    DWORD readBytes = 0;
    while (ReadFile(hFile, buf, sizeof(buf), &readBytes, nullptr) && readBytes > 0) {
        if (contentOut.size() + readBytes > kMaxResponseBytes) {
            contentOut.clear();
            if (errorOut) *errorOut = "本地日历文件超过 4MB 安全上限";
            return false;
        }
        contentOut.append(buf, readBytes);
    }
    if (contentOut.empty()) {
        if (errorOut) *errorOut = "本地日历文件为空或读取失败";
        return false;
    }
    return true;
#else
    const std::string pathStr(utf8Path);
    const int fd = ::open(pathStr.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        if (errorOut) *errorOut = "无法安全打开本地日历文件（可能为符号链接或无权限）";
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        if (errorOut) *errorOut = "指定的本地日历文件不是常规本地文件";
        return false;
    }
    if (st.st_size <= 0 || static_cast<size_t>(st.st_size) > kMaxResponseBytes) {
        ::close(fd);
        if (errorOut) *errorOut = "本地日历文件为空或超过 4MB 安全上限";
        return false;
    }
    contentOut.reserve(static_cast<size_t>(st.st_size));
    char buf[8192];
    while (true) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0) {
            ::close(fd);
            contentOut.clear();
            if (errorOut) *errorOut = "读取本地日历文件失败";
            return false;
        }
        if (n == 0) break;
        if (contentOut.size() + static_cast<size_t>(n) > kMaxResponseBytes) {
            ::close(fd);
            contentOut.clear();
            if (errorOut) *errorOut = "本地日历文件超过 4MB 安全上限";
            return false;
        }
        contentOut.append(buf, static_cast<size_t>(n));
    }
    ::close(fd);
    return !contentOut.empty();
#endif
}

} // namespace

bool validateLocalIcsPath(std::string_view utf8Path, std::string* errorOut) {
#ifdef _WIN32
    constexpr bool kRequireWindowsDrive = true;
#else
    constexpr bool kRequireWindowsDrive = false;
#endif
    if (!validateLocalIcsPathSyntax(utf8Path, kRequireWindowsDrive, errorOut)) {
        return false;
    }
#ifdef _WIN32
    std::filesystem::path p(utf8ToWide(utf8Path));
#else
    std::filesystem::path p(utf8Path);
#endif
    if (!checkLocalIcsFilesystemNodes(p, errorOut)) {
        return false;
    }
    std::error_code ec;
    auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz == 0 || sz > kMaxResponseBytes) {
        if (errorOut) *errorOut = "本地日历文件为空或超过 4MB 安全上限";
        return false;
    }
    return true;
}

bool isValidSourceId(std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char ch : id) {
        bool ok = std::isalnum(ch) || ch == '-' || ch == '_';
        if (!ok) return false;
    }
    return true;
}

bool isBlockedHostname(std::string_view host) {
    std::string lower = asciiLower(trimAscii(host));
    while (!lower.empty() && lower.back() == '.') lower.pop_back();
    if (lower.empty()) return true;
    if (lower == "localhost" || lower == "ip6-localhost" || lower == "ip6-loopback" || lower == "broadcasthost") {
        return true;
    }
    if (lower.ends_with(".localhost") || lower.ends_with(".local") || lower.ends_with(".internal") ||
        lower.ends_with(".home.arpa") || lower.ends_with(".localdomain")) {
        return true;
    }
    return false;
}

bool isPublicIpAddress(std::string_view ipText) {
    bool isPublic = false;
    if (!parseIpLiteral(ipText, isPublic)) return false;
    return isPublic;
}

bool parseHttpsUrl(std::string_view url, ParsedUrl& out, std::string* errorOut) {
    out = ParsedUrl{};
    if (url.empty() || url.size() > 2048) {
        if (errorOut) *errorOut = "日历地址为空或过长";
        return false;
    }
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch == 0x7f) {
            if (errorOut) *errorOut = "日历地址包含非法控制字符或空白";
            return false;
        }
    }
    auto schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) {
        if (errorOut) *errorOut = "仅支持 https:// 安全协议";
        return false;
    }
    std::string scheme = asciiLower(url.substr(0, schemeEnd));
    if (scheme != "https") {
        if (errorOut) *errorOut = "拒绝非安全协议，仅允许 https://";
        return false;
    }
    std::string_view rest = url.substr(schemeEnd + 3);
    size_t pathStart = rest.find_first_of("/?#");
    std::string_view authority = (pathStart == std::string_view::npos) ? rest : rest.substr(0, pathStart);
    std::string_view pathPart = (pathStart == std::string_view::npos) ? std::string_view("/") : rest.substr(pathStart);
    if (auto hashPos = pathPart.find('#'); hashPos != std::string_view::npos) {
        pathPart = pathPart.substr(0, hashPos);
    }
    if (authority.empty()) {
        if (errorOut) *errorOut = "缺少服务器主机名";
        return false;
    }
    if (authority.find('@') != std::string_view::npos) {
        if (errorOut) *errorOut = "禁止在 URL 中嵌入明文凭据，请使用安全凭据栏";
        return false;
    }

    std::string host;
    uint16_t port = 443;
    bool isIpv6 = false;
    if (authority.front() == '[') {
        auto closeBracket = authority.find(']');
        if (closeBracket == std::string_view::npos) {
            if (errorOut) *errorOut = "IPv6 主机格式无效";
            return false;
        }
        host = std::string(authority.substr(1, closeBracket - 1));
        isIpv6 = true;
        std::string_view after = authority.substr(closeBracket + 1);
        if (!after.empty()) {
            if (after.front() != ':') {
                if (errorOut) *errorOut = "端口格式无效";
                return false;
            }
            int p = 0;
            if (!parseUnsignedInt(after.substr(1), p) || p < 1 || p > 65535) {
                if (errorOut) *errorOut = "端口号超出有效范围";
                return false;
            }
            port = static_cast<uint16_t>(p);
        }
    } else {
        auto colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host = std::string(authority.substr(0, colon));
            int p = 0;
            if (!parseUnsignedInt(authority.substr(colon + 1), p) || p < 1 || p > 65535) {
                if (errorOut) *errorOut = "端口号超出有效范围";
                return false;
            }
            port = static_cast<uint16_t>(p);
        } else {
            host = std::string(authority);
        }
    }

    if (host.empty()) {
        if (errorOut) *errorOut = "服务器主机名为空";
        return false;
    }

    out.scheme = "https";
    out.host = host;
    out.port = port;
    out.pathAndQuery = pathPart.empty() ? "/" : (pathPart.front() == '/' ? std::string(pathPart) : ("/" + std::string(pathPart)));
    out.isIpv6Literal = isIpv6;
    return true;
}

bool validateCalendarUrl(std::string_view url, std::string* errorOut) {
    ParsedUrl parsed;
    if (!parseHttpsUrl(url, parsed, errorOut)) return false;

    if (isBlockedHostname(parsed.host)) {
        if (errorOut) *errorOut = "禁止访问本机或内网保留域名";
        return false;
    }

    bool ipPublic = false;
    if (parseIpLiteral(parsed.host, ipPublic)) {
        if (!ipPublic) {
            if (errorOut) *errorOut = "禁止访问回环、链路本地或私有内网 IP 地址";
            return false;
        }
        return true;
    }

    // 域名至少包含一个点，且不含非法主机名字符
    if (parsed.host.find('.') == std::string::npos) {
        if (errorOut) *errorOut = "禁止访问无后缀内网主机名";
        return false;
    }
    for (unsigned char ch : parsed.host) {
        bool ok = std::isalnum(ch) || ch == '-' || ch == '.';
        if (!ok) {
            if (errorOut) *errorOut = "主机名包含非法字符";
            return false;
        }
    }
    return true;
}

namespace {

struct UriReferenceParts {
    bool hasScheme = false;
    std::string scheme;
    bool hasAuthority = false;
    std::string authority;
    std::string path;
    bool hasQuery = false;
    std::string query;
    bool hasFragment = false;
    std::string fragment;
};

constexpr bool isUriSchemeFirstChar(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

constexpr bool isUriSchemeChar(char ch) noexcept {
    return isUriSchemeFirstChar(ch) || (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.';
}

UriReferenceParts parseUriReference(std::string_view ref) {
    UriReferenceParts parts;
    std::string_view rest = ref;

    // 1. 提取 fragment (#...)
    if (const size_t hashPos = rest.find('#'); hashPos != std::string_view::npos) {
        parts.hasFragment = true;
        parts.fragment = std::string(rest.substr(hashPos + 1));
        rest = rest.substr(0, hashPos);
    }

    // 2. 仅当首字符为 ALPHA 且冒号前全为合法 scheme 字符时，才识别为 scheme:
    if (!rest.empty() && isUriSchemeFirstChar(rest[0])) {
        size_t i = 1;
        while (i < rest.size() && isUriSchemeChar(rest[i])) {
            ++i;
        }
        if (i < rest.size() && rest[i] == ':') {
            parts.hasScheme = true;
            parts.scheme = std::string(rest.substr(0, i));
            rest = rest.substr(i + 1);
        }
    }

    // 3. 提取 query (?...)
    if (const size_t qPos = rest.find('?'); qPos != std::string_view::npos) {
        parts.hasQuery = true;
        parts.query = std::string(rest.substr(qPos + 1));
        rest = rest.substr(0, qPos);
    }

    // 4. 提取 authority (//...) 与 path
    if (rest.starts_with("//")) {
        parts.hasAuthority = true;
        rest = rest.substr(2);
        if (const size_t slashPos = rest.find('/'); slashPos != std::string_view::npos) {
            parts.authority = std::string(rest.substr(0, slashPos));
            parts.path = std::string(rest.substr(slashPos));
        } else {
            parts.authority = std::string(rest);
            parts.path.clear();
        }
    } else {
        parts.path = std::string(rest);
    }

    return parts;
}

// RFC 3986 Section 5.2.3: Merge Paths
std::string mergeUriPaths(bool baseHasAuthority, std::string_view basePath, std::string_view refPath) {
    if (baseHasAuthority && basePath.empty()) {
        std::string merged;
        merged.reserve(1 + refPath.size());
        merged.push_back('/');
        merged.append(refPath);
        return merged;
    }
    const size_t lastSlash = basePath.rfind('/');
    if (lastSlash == std::string_view::npos) {
        return std::string(refPath);
    }
    std::string merged;
    merged.reserve(lastSlash + 1 + refPath.size());
    merged.append(basePath.substr(0, lastSlash + 1));
    merged.append(refPath);
    return merged;
}

// RFC 3986 Section 5.2.4: Remove Dot Segments
std::string removeDotSegments(std::string_view inputPath) {
    std::string in(inputPath);
    std::string out;
    out.reserve(in.size());

    while (!in.empty()) {
        if (in.starts_with("../")) {
            in.erase(0, 3);
        } else if (in.starts_with("./")) {
            in.erase(0, 2);
        } else if (in.starts_with("/./")) {
            in.replace(0, 3, "/");
        } else if (in == "/.") {
            in = "/";
        } else if (in.starts_with("/../")) {
            in.replace(0, 4, "/");
            if (!out.empty()) {
                if (const size_t slash = out.rfind('/'); slash != std::string::npos) {
                    out.resize(slash);
                } else {
                    out.clear();
                }
            }
        } else if (in == "/..") {
            in = "/";
            if (!out.empty()) {
                if (const size_t slash = out.rfind('/'); slash != std::string::npos) {
                    out.resize(slash);
                } else {
                    out.clear();
                }
            }
        } else if (in == "." || in == "..") {
            in.clear();
        } else {
            const size_t segEnd = in.find('/', in[0] == '/' ? 1 : 0);
            if (segEnd == std::string::npos) {
                out.append(in);
                in.clear();
            } else {
                out.append(in, 0, segEnd);
                in.erase(0, segEnd);
            }
        }
    }

    return out;
}

} // namespace

std::string resolveRedirectUrl(const ParsedUrl& current, std::string_view location) {
    const std::string loc = trimAscii(location);
    if (loc.empty()) return {};

    // 拆分基址组件（Base URI）
    UriReferenceParts base;
    base.hasScheme = !current.scheme.empty();
    base.scheme = current.scheme;
    base.hasAuthority = true;
    base.authority = current.isIpv6Literal ? ("[" + current.host + "]") : current.host;
    if (current.port != 443) {
        base.authority += ":" + std::to_string(current.port);
    }
    std::string_view baseRest = current.pathAndQuery;
    if (const size_t hashPos = baseRest.find('#'); hashPos != std::string_view::npos) {
        baseRest = baseRest.substr(0, hashPos);
    }
    if (const size_t qPos = baseRest.find('?'); qPos != std::string_view::npos) {
        base.path = std::string(baseRest.substr(0, qPos));
        base.hasQuery = true;
        base.query = std::string(baseRest.substr(qPos + 1));
    } else {
        base.path = std::string(baseRest);
    }

    // RFC 3986 Section 5.2.2: Transform References（按 scheme: / // / / / ? / 空分派并合并规范化）
    const UriReferenceParts ref = parseUriReference(loc);
    UriReferenceParts target;

    if (ref.hasScheme) {
        target.hasScheme = true;
        target.scheme = ref.scheme;
        target.hasAuthority = ref.hasAuthority;
        target.authority = ref.authority;
        target.path = removeDotSegments(ref.path);
        target.hasQuery = ref.hasQuery;
        target.query = ref.query;
    } else {
        if (ref.hasAuthority) {
            target.hasAuthority = true;
            target.authority = ref.authority;
            target.path = removeDotSegments(ref.path);
            target.hasQuery = ref.hasQuery;
            target.query = ref.query;
        } else {
            if (ref.path.empty()) {
                target.path = base.path;
                if (ref.hasQuery) {
                    target.hasQuery = true;
                    target.query = ref.query;
                } else {
                    target.hasQuery = base.hasQuery;
                    target.query = base.query;
                }
            } else {
                if (ref.path.front() == '/') {
                    target.path = removeDotSegments(ref.path);
                } else {
                    target.path = removeDotSegments(mergeUriPaths(base.hasAuthority, base.path, ref.path));
                }
                target.hasQuery = ref.hasQuery;
                target.query = ref.query;
            }
            target.hasAuthority = base.hasAuthority;
            target.authority = base.authority;
        }
        target.hasScheme = base.hasScheme;
        target.scheme = base.scheme;
    }
    target.hasFragment = ref.hasFragment;
    target.fragment = ref.fragment;

    // RFC 3986 Section 5.3: Component Recomposition
    std::string result;
    if (target.hasScheme) {
        result.append(target.scheme);
        result.push_back(':');
    }
    if (target.hasAuthority) {
        result.append("//");
        result.append(target.authority);
    }
    result.append(target.path);
    if (target.hasQuery) {
        result.push_back('?');
        result.append(target.query);
    }
    if (target.hasFragment) {
        result.push_back('#');
        result.append(target.fragment);
    }
    return result;
}

#ifdef _WIN32
HttpResponse winHttpRequestForTesting(
    const std::string& method,
    const ParsedUrl& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    size_t maxResponseBytes,
    std::string* connectedIpOut) {
    return winHttpRequestImpl(method, url, headers, requestBody, maxResponseBytes, connectedIpOut);
}
#endif

HttpResponse fetchCalendarUrlSecure(
    const std::string& method,
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& requestBody,
    const DnsResolverFn& dnsResolver,
    const HttpRequestFn& httpTransport,
    size_t maxRedirects,
    size_t maxResponseBytes) {
    HttpResponse resp;
    std::string currentUrl = url;
    std::string currentMethod = method;
    std::string currentBody = requestBody;
    std::set<std::string> visitedUrls;

    const DnsResolverFn resolver = dnsResolver ? dnsResolver : DnsResolverFn(systemDnsResolve);
    HttpRequestFn transport = httpTransport;
#ifdef _WIN32
    if (!transport) {
        transport = HttpRequestFn(winHttpRequest);
    }
#endif
    if (!transport) {
        resp.error = "当前平台未配置 HTTPS 传输实现";
        return resp;
    }

    std::string initialHostLower;
    uint16_t initialPort = 443;

    for (size_t hop = 0; hop <= maxRedirects; ++hop) {
        if (!visitedUrls.insert(currentUrl).second) {
            resp.error = "检测到重定向循环，已中止请求";
            return resp;
        }
        std::string urlErr;
        if (!validateCalendarUrl(currentUrl, &urlErr)) {
            resp.error = urlErr;
            return resp;
        }
        ParsedUrl parsed;
        if (!parseHttpsUrl(currentUrl, parsed, &urlErr)) {
            resp.error = urlErr;
            return resp;
        }
        if (hop == 0) {
            initialHostLower = asciiLower(parsed.host);
            initialPort = parsed.port;
        }

        std::string pinnedIp;
        bool ipPublic = false;
        if (parseIpLiteral(parsed.host, ipPublic)) {
            if (!ipPublic) {
                resp.error = "目标 IP 属于非公网地址，已拦截";
                return resp;
            }
            pinnedIp = parsed.host;
        } else {
            std::string dnsErr;
            auto resolvedIps = resolver(parsed.host, &dnsErr);
            if (resolvedIps.empty()) {
                resp.error = dnsErr.empty() ? "DNS 解析失败" : dnsErr;
                return resp;
            }
            // 严防 DNS Rebinding / 多记录混入私网 IP：要求解析出的全部 IP 均必须为公网地址！
            for (const auto& ip : resolvedIps) {
                if (!isPublicIpAddress(ip)) {
                    resp.error = "目标域名解析到私有或回环 IP，已拦截（SSRF 防护）";
                    return resp;
                }
            }
            pinnedIp = resolvedIps.front();
        }

        // 仅在跨源重定向时剥离 Authorization 凭据头，同源路径重定向（如 CalDAV 补尾斜杠）保留认证头
        const bool sameOrigin = (asciiLower(parsed.host) == initialHostLower && parsed.port == initialPort);
        std::vector<std::pair<std::string, std::string>> hopHeaders;
        hopHeaders.reserve(headers.size());
        for (const auto& kv : headers) {
            if (!sameOrigin && asciiLower(kv.first) == "authorization") continue;
            hopHeaders.push_back(kv);
        }

        resp = transport(currentMethod, parsed, pinnedIp, hopHeaders, currentBody, maxResponseBytes);
        if (!resp.error.empty()) {
            return resp;
        }
        if (resp.body.size() > maxResponseBytes) {
            resp.error = "日历响应体超过安全大小限制";
            resp.body.clear();
            return resp;
        }

        if (resp.statusCode == 301 || resp.statusCode == 302 || resp.statusCode == 303 ||
            resp.statusCode == 307 || resp.statusCode == 308) {
            if (hop >= maxRedirects) {
                resp.error = "重定向次数超过安全上限";
                return resp;
            }
            if (resp.locationHeader.empty()) {
                resp.error = "重定向缺少 Location 头";
                return resp;
            }
            currentUrl = resolveRedirectUrl(parsed, resp.locationHeader);
            if (resp.statusCode == 303) {
                currentMethod = "GET";
                currentBody.clear();
            }
            continue;
        }
        return resp;
    }

    resp.error = "重定向次数超过安全上限";
    return resp;
}

// ---------- RFC 5545 ICS / CalDAV 解析 ----------

std::string unfoldIcsLines(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') {
                if (i + 2 < raw.size() && (raw[i + 2] == ' ' || raw[i + 2] == '\t')) {
                    i += 2;
                    continue;
                }
                out.push_back('\n');
                ++i;
                continue;
            }
        } else if (raw[i] == '\n') {
            if (i + 1 < raw.size() && (raw[i + 1] == ' ' || raw[i + 1] == '\t')) {
                ++i;
                continue;
            }
            out.push_back('\n');
            continue;
        }
        out.push_back(raw[i]);
    }
    return out;
}

std::string unescapeIcsText(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            char next = text[i + 1];
            if (next == 'n' || next == 'N') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (next == ',' || next == ';' || next == '\\') {
                out.push_back(next);
                ++i;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

int scoreMeetingUrlDomain(std::string_view url) {
    return scoreMeetingUrlDomainInternal(url);
}

std::string extractMeetingUrlFromText(std::string_view text) {
    return extractMeetingUrl(text);
}

std::vector<std::string> extractCalDavCalendarData(std::string_view xmlBody) {
    std::vector<std::string> results;
    std::string lower = asciiLower(xmlBody);
    size_t pos = 0;
    while (pos < xmlBody.size()) {
        auto tagPos = lower.find("calendar-data", pos);
        if (tagPos == std::string::npos) break;
        auto lt = lower.rfind('<', tagPos);
        if (lt == std::string::npos || (lt + 1 < lower.size() && lower[lt + 1] == '/')) {
            pos = tagPos + 13;
            continue;
        }
        auto gt = xmlBody.find('>', tagPos);
        if (gt == std::string_view::npos) break;
        if (gt > lt && xmlBody[gt - 1] == '/') {
            pos = gt + 1;
            continue;
        }
        // 提取精确开标签限定名（如 "c:calendar-data" 或 "calendar-data"）
        size_t nameEnd = lt + 1;
        while (nameEnd < gt && !std::isspace(static_cast<unsigned char>(lower[nameEnd]))) ++nameEnd;
        std::string qname = lower.substr(lt + 1, nameEnd - (lt + 1));
        if (!qname.ends_with("calendar-data")) {
            pos = gt + 1;
            continue;
        }
        size_t contentStart = gt + 1;
        std::string closeNeedle = "</" + qname;
        size_t closeLt = std::string::npos;
        size_t closeEnd = std::string::npos;
        size_t searchPos = contentStart;
        while ((searchPos = lower.find(closeNeedle, searchPos)) != std::string::npos) {
            size_t after = searchPos + closeNeedle.size();
            while (after < lower.size() && std::isspace(static_cast<unsigned char>(lower[after]))) ++after;
            if (after < lower.size() && lower[after] == '>') {
                closeLt = searchPos;
                closeEnd = after + 1;
                break;
            }
            searchPos += closeNeedle.size();
        }
        if (closeLt == std::string::npos) break;

        std::string_view inner = xmlBody.substr(contentStart, closeLt - contentStart);
        std::string trimmed = trimAscii(inner);
        std::string extracted;
        if (trimmed.find("<![CDATA[") != std::string::npos) {
            size_t cp = 0;
            while (cp < trimmed.size()) {
                auto cdStart = trimmed.find("<![CDATA[", cp);
                if (cdStart == std::string::npos) {
                    extracted += unescapeXmlEntities(std::string_view(trimmed).substr(cp));
                    break;
                }
                if (cdStart > cp) {
                    extracted += unescapeXmlEntities(std::string_view(trimmed).substr(cp, cdStart - cp));
                }
                auto cdEnd = trimmed.find("]]>", cdStart + 9);
                if (cdEnd == std::string::npos) {
                    extracted += trimmed.substr(cdStart + 9);
                    break;
                }
                extracted += trimmed.substr(cdStart + 9, cdEnd - (cdStart + 9));
                cp = cdEnd + 3;
            }
        } else {
            extracted = unescapeXmlEntities(trimmed);
        }
        if (extracted.find("BEGIN:VCALENDAR") != std::string::npos || extracted.find("BEGIN:VEVENT") != std::string::npos) {
            results.push_back(std::move(extracted));
        }
        pos = closeEnd;
    }
    return results;
}

namespace {

struct ContentLine {
    std::string name;
    std::map<std::string, std::string> params;
    std::string value;
};

bool parseContentLine(std::string_view line, ContentLine& out) {
    out = ContentLine{};
    bool inQuote = false;
    size_t colon = std::string_view::npos;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"') inQuote = !inQuote;
        else if (line[i] == ':' && !inQuote) {
            colon = i;
            break;
        }
    }
    if (colon == std::string_view::npos || colon == 0) return false;

    std::string_view left = line.substr(0, colon);
    out.value = std::string(line.substr(colon + 1));

    // 分割属性名与参数（忽略引号内的分号）
    std::vector<std::string_view> tokens;
    size_t start = 0;
    inQuote = false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (left[i] == '"') inQuote = !inQuote;
        else if (left[i] == ';' && !inQuote) {
            tokens.push_back(left.substr(start, i - start));
            start = i + 1;
        }
    }
    tokens.push_back(left.substr(start));
    if (tokens.empty()) return false;

    out.name = asciiUpper(trimAscii(tokens[0]));
    for (size_t i = 1; i < tokens.size(); ++i) {
        auto eq = tokens[i].find('=');
        if (eq == std::string_view::npos) continue;
        std::string pk = asciiUpper(trimAscii(tokens[i].substr(0, eq)));
        std::string pv = trimAscii(tokens[i].substr(eq + 1));
        if (pv.size() >= 2 && pv.front() == '"' && pv.back() == '"') {
            pv = pv.substr(1, pv.size() - 2);
        }
        out.params[pk] = std::move(pv);
    }
    return !out.name.empty();
}

struct RawVEvent {
    std::string uid;
    std::string summary;
    std::string location;
    std::string description;
    std::string url;
    std::vector<std::string> conferenceUrls;
    std::string status;
    std::string rruleRaw;
    bool hasDtStart = false;
    ParsedDateTime dtStart{};
    bool hasDtEnd = false;
    ParsedDateTime dtEnd{};
    bool hasDuration = false;
    int64_t durationSec = 0;
    bool hasRecurrenceId = false;
    ParsedDateTime recurrenceId{};
    std::vector<int64_t> exdates;
};

} // namespace

std::vector<CalendarEvent> parseIcsEvents(
    std::string_view icsText,
    std::string_view sourceId,
    std::string_view sourceName,
    int64_t windowStartSec,
    int64_t windowEndSec,
    std::string* errorOut) {
    std::vector<CalendarEvent> events;
    if (icsText.empty()) {
        if (errorOut) *errorOut = "ICS 内容为空";
        return events;
    }

    std::string unfolded = unfoldIcsLines(icsText);
    if (unfolded.find("BEGIN:VCALENDAR") == std::string::npos && unfolded.find("BEGIN:VEVENT") == std::string::npos) {
        if (errorOut) *errorOut = "无效的 ICS 日历格式（缺少 VCALENDAR/VEVENT）";
        return events;
    }

    // 第一遍：收集 VTIMEZONE 偏移映射
    std::unordered_map<std::string, int64_t> vtzOffsets;
    {
        bool inTz = false;
        bool inSub = false;
        std::string curTzid;
        std::istringstream iss(unfolded);
        std::string line;
        while (std::getline(iss, line)) {
            std::string trimmed = trimAscii(line);
            if (trimmed.empty()) continue;
            std::string upper = asciiUpper(trimmed);
            if (upper == "BEGIN:VTIMEZONE") {
                inTz = true;
                inSub = false;
                curTzid.clear();
                continue;
            }
            if (upper == "END:VTIMEZONE") {
                inTz = false;
                inSub = false;
                curTzid.clear();
                continue;
            }
            if (!inTz) continue;
            if (upper == "BEGIN:STANDARD" || upper == "BEGIN:DAYLIGHT") {
                inSub = true;
                continue;
            }
            if (upper == "END:STANDARD" || upper == "END:DAYLIGHT") {
                inSub = false;
                continue;
            }
            ContentLine cl;
            if (!parseContentLine(trimmed, cl)) continue;
            if (cl.name == "TZID" && !inSub) {
                curTzid = asciiUpper(trimAscii(cl.value));
            } else if (cl.name == "TZOFFSETTO" && inSub && !curTzid.empty()) {
                int64_t off = 0;
                if (parseUtcOffsetToken(cl.value, off)) {
                    // 优先保留 STANDARD 或首次记录的偏移
                    if (!vtzOffsets.contains(curTzid)) {
                        vtzOffsets[curTzid] = off;
                    }
                }
            }
        }
    }

    // 第二遍：解析全部 VEVENT
    std::vector<RawVEvent> rawEvents;
    {
        bool inEvent = false;
        int nestedDepth = 0;
        RawVEvent cur{};
        std::istringstream iss(unfolded);
        std::string line;
        while (std::getline(iss, line)) {
            std::string trimmed = trimAscii(line);
            if (trimmed.empty()) continue;
            std::string upper = asciiUpper(trimmed);
            if (upper == "BEGIN:VEVENT") {
                inEvent = true;
                nestedDepth = 0;
                cur = RawVEvent{};
                continue;
            }
            if (!inEvent) continue;
            if (upper.starts_with("BEGIN:")) {
                ++nestedDepth;
                continue;
            }
            if (upper == "END:VEVENT" && nestedDepth == 0) {
                inEvent = false;
                rawEvents.push_back(std::move(cur));
                if (rawEvents.size() >= kMaxEventsPerSource) break;
                continue;
            }
            if (upper.starts_with("END:")) {
                if (nestedDepth > 0) --nestedDepth;
                continue;
            }
            if (nestedDepth > 0) continue; // 跳过 VALARM 等嵌套子组件

            ContentLine cl;
            if (!parseContentLine(trimmed, cl)) continue;
            auto getParam = [&](const std::string& key) -> std::string_view {
                auto it = cl.params.find(key);
                return it != cl.params.end() ? std::string_view(it->second) : std::string_view{};
            };

            if (cl.name == "UID") {
                cur.uid = trimAscii(cl.value);
            } else if (cl.name == "SUMMARY") {
                cur.summary = unescapeIcsText(cl.value);
            } else if (cl.name == "LOCATION") {
                cur.location = unescapeIcsText(cl.value);
            } else if (cl.name == "DESCRIPTION") {
                cur.description = unescapeIcsText(cl.value);
            } else if (cl.name == "URL") {
                cur.url = trimAscii(cl.value);
            } else if (cl.name == "CONFERENCE" ||
                       cl.name == "X-GOOGLE-CONFERENCE" ||
                       cl.name == "X-MICROSOFT-SKYPETEAMSMEETINGURL" ||
                       cl.name == "X-ZOOM-JOIN-URL" ||
                       cl.name == "X-LARK-MEETING-URL" ||
                       cl.name == "X-FEISHU-MEETING-URL" ||
                       cl.name == "X-TENCENT-MEETING-URL" ||
                       cl.name == "X-WEBEX-MEETING-URL") {
                std::string confVal = trimAscii(cl.value);
                if (!confVal.empty()) cur.conferenceUrls.push_back(std::move(confVal));
            } else if (cl.name == "STATUS") {
                cur.status = asciiUpper(trimAscii(cl.value));
            } else if (cl.name == "RRULE") {
                cur.rruleRaw = cl.value;
            } else if (cl.name == "DTSTART") {
                ParsedDateTime dt{};
                if (parseIcsTimestamp(cl.value, getParam("VALUE"), getParam("TZID"), vtzOffsets, dt)) {
                    cur.hasDtStart = true;
                    cur.dtStart = dt;
                }
            } else if (cl.name == "DTEND") {
                ParsedDateTime dt{};
                if (parseIcsTimestamp(cl.value, getParam("VALUE"), getParam("TZID"), vtzOffsets, dt)) {
                    cur.hasDtEnd = true;
                    cur.dtEnd = dt;
                }
            } else if (cl.name == "DURATION") {
                int64_t dur = 0;
                if (parseIcsDuration(cl.value, dur) && dur >= 0) {
                    cur.hasDuration = true;
                    cur.durationSec = dur;
                }
            } else if (cl.name == "RECURRENCE-ID") {
                ParsedDateTime dt{};
                if (parseIcsTimestamp(cl.value, getParam("VALUE"), getParam("TZID"), vtzOffsets, dt)) {
                    cur.hasRecurrenceId = true;
                    cur.recurrenceId = dt;
                }
            } else if (cl.name == "EXDATE") {
                std::string_view valType = getParam("VALUE");
                std::string_view tzid = getParam("TZID");
                size_t p = 0;
                while (p < cl.value.size()) {
                    auto comma = cl.value.find(',', p);
                    std::string_view tok = (comma == std::string::npos)
                                               ? std::string_view(cl.value).substr(p)
                                               : std::string_view(cl.value).substr(p, comma - p);
                    p = (comma == std::string::npos) ? cl.value.size() : comma + 1;
                    ParsedDateTime ex{};
                    if (parseIcsTimestamp(tok, valType, tzid, vtzOffsets, ex)) {
                        cur.exdates.push_back(ex.epochSec);
                    }
                }
            }
        }
    }

    // 收集带 RECURRENCE-ID 的覆盖/取消实例，按 (UID, recurrenceIdSec) 索引
    std::set<std::pair<std::string, int64_t>> overriddenKeys;
    for (const auto& raw : rawEvents) {
        if (raw.hasRecurrenceId && !raw.uid.empty()) {
            overriddenKeys.emplace(raw.uid, raw.recurrenceId.epochSec);
        }
    }

    auto makeEvent = [&](const RawVEvent& raw, int64_t startSec, int64_t durationSec) -> CalendarEvent {
        CalendarEvent ev;
        ev.uid = raw.uid;
        ev.sourceId = std::string(sourceId);
        ev.sourceName = std::string(sourceName);
        ev.summary = trimAscii(raw.summary);
        ev.location = trimAscii(raw.location);
        // 优先级：1. 标准会议字段（CONFERENCE / X-*-CONFERENCE / X-*-MEETING-URL）
        //         2. URL 字段（若命中会议域名）
        //         3. LOCATION 中的会议链接
        //         4. DESCRIPTION 中的会议链接（过滤普通正文网页，仅接受会议域名）
        //         5. 若以上均无且 URL 为合法 HTTPS，再作为兜底
        {
            std::string bestConf;
            int bestConfScore = -1;
            for (const auto& c : raw.conferenceUrls) {
                if (!validateCalendarUrl(c)) continue;
                const int sc = scoreMeetingUrlDomainInternal(c);
                if (sc > bestConfScore) {
                    bestConfScore = sc;
                    bestConf = c;
                }
            }
            if (!bestConf.empty()) {
                ev.meetingUrl = std::move(bestConf);
            } else if (!raw.url.empty() && validateCalendarUrl(raw.url) && scoreMeetingUrlDomainInternal(raw.url) > 0) {
                ev.meetingUrl = raw.url;
            } else {
                ev.meetingUrl = extractMeetingUrl(raw.location);
                if (ev.meetingUrl.empty()) ev.meetingUrl = extractMeetingUrl(raw.description);
                if (ev.meetingUrl.empty() && !raw.url.empty() && validateCalendarUrl(raw.url)) {
                    ev.meetingUrl = raw.url;
                }
            }
        }
        ev.startSec = startSec;
        ev.endSec = startSec + std::max<int64_t>(0, durationSec);
        ev.allDay = raw.dtStart.allDay;
        ev.cancelled = (raw.status == "CANCELLED");
        ev.hasRecurrenceId = raw.hasRecurrenceId;
        ev.recurrenceIdSec = raw.hasRecurrenceId ? raw.recurrenceId.epochSec : 0;
        return ev;
    };

    for (const auto& raw : rawEvents) {
        // 严禁伪造时间：缺失或畸形 DTSTART 的 VEVENT 必须直接拒绝！
        if (!raw.hasDtStart) continue;
        if (raw.status == "CANCELLED") continue;

        int64_t durationSec = 0;
        if (raw.hasDtEnd && raw.dtEnd.epochSec >= raw.dtStart.epochSec) {
            durationSec = raw.dtEnd.epochSec - raw.dtStart.epochSec;
        } else if (raw.hasDuration) {
            durationSec = raw.durationSec;
        } else if (raw.dtStart.allDay) {
            durationSec = kSecondsPerDay;
        } else {
            durationSec = 0;
        }

        if (!raw.rruleRaw.empty() && !raw.hasRecurrenceId) {
            RRule rule = parseRRule(raw.rruleRaw, vtzOffsets);
            if (rule.valid) {
                auto starts = expandRRuleStarts(raw.dtStart, rule, durationSec, windowStartSec, windowEndSec);
                for (int64_t st : starts) {
                    if (std::ranges::find(raw.exdates, st) != raw.exdates.end()) continue;
                    if (!raw.uid.empty() && overriddenKeys.contains({raw.uid, st})) continue;
                    events.push_back(makeEvent(raw, st, durationSec));
                    if (events.size() >= kMaxEventsPerSource) break;
                }
                if (events.size() >= kMaxEventsPerSource) break;
                continue;
            }
        }

        int64_t st = raw.dtStart.epochSec;
        int64_t en = st + durationSec;
        if (en < windowStartSec || st > windowEndSec) continue;
        events.push_back(makeEvent(raw, st, durationSec));
        if (events.size() >= kMaxEventsPerSource) break;
    }

    std::ranges::sort(events, [](const CalendarEvent& a, const CalendarEvent& b) {
        if (a.startSec != b.startSec) return a.startSec < b.startSec;
        return a.endSec < b.endSec;
    });
    return events;
}

// ---------- 倒计时筛选与格式化 ----------

std::optional<CalendarCountdown> selectActiveCountdown(
    const std::vector<CalendarEvent>& events,
    int64_t nowSec,
    int leadMinutes) {
    const int64_t leadSec = static_cast<int64_t>(std::clamp(leadMinutes, kMinLeadMinutes, kMaxLeadMinutes)) * 60;
    std::optional<CalendarCountdown> bestUpcoming;
    std::optional<CalendarCountdown> bestOngoing;

    for (const auto& ev : events) {
        if (ev.cancelled) continue;
        if (ev.startSec <= 0) continue;

        const bool ongoing = (ev.startSec <= nowSec && nowSec < ev.endSec);
        const bool upcoming = (nowSec < ev.startSec && (ev.startSec - nowSec) <= leadSec);
        if (!ongoing && !upcoming) continue;

        CalendarCountdown cd;
        cd.uid = ev.uid;
        cd.sourceId = ev.sourceId;
        cd.sourceName = ev.sourceName;
        cd.summary = ev.summary.empty() ? "未命名日程" : ev.summary;
        cd.location = ev.location;
        cd.meetingUrl = ev.meetingUrl;
        cd.startSec = ev.startSec;
        cd.endSec = ev.endSec;
        cd.allDay = ev.allDay;
        cd.ongoing = ongoing;

        if (ongoing) {
            cd.remainingSec = std::max<int64_t>(0, ev.endSec - nowSec);
            int64_t total = std::max<int64_t>(1, ev.endSec - ev.startSec);
            cd.progress = std::clamp(static_cast<float>(nowSec - ev.startSec) / static_cast<float>(total), 0.0f, 1.0f);
            if (!bestOngoing || cd.endSec < bestOngoing->endSec) {
                bestOngoing = std::move(cd);
            }
        } else {
            cd.remainingSec = std::max<int64_t>(0, ev.startSec - nowSec);
            cd.progress = std::clamp(1.0f - static_cast<float>(cd.remainingSec) / static_cast<float>(std::max<int64_t>(1, leadSec)), 0.0f, 1.0f);
            if (!bestUpcoming || cd.startSec < bestUpcoming->startSec) {
                bestUpcoming = std::move(cd);
            }
        }
    }

    // 若有 5 分钟内即将开始的日程，优先提醒即将开始；否则优先展示正在进行的日程
    if (bestUpcoming && (!bestOngoing || bestUpcoming->remainingSec <= 300)) {
        return bestUpcoming;
    }
    if (bestOngoing) return bestOngoing;
    return bestUpcoming;
}

std::vector<CalendarCountdown> collectUpcomingEvents(
    const std::vector<CalendarEvent>& events,
    int64_t nowSec,
    int64_t horizonSec,
    size_t maxItems) {
    std::vector<CalendarCountdown> out;
    for (const auto& ev : events) {
        if (ev.cancelled || ev.startSec <= 0) continue;
        const bool ongoing = (ev.startSec <= nowSec && nowSec < ev.endSec);
        const bool future = (nowSec < ev.startSec && (ev.startSec - nowSec) <= horizonSec);
        if (!ongoing && !future) continue;

        CalendarCountdown cd;
        cd.uid = ev.uid;
        cd.sourceId = ev.sourceId;
        cd.sourceName = ev.sourceName;
        cd.summary = ev.summary.empty() ? "未命名日程" : ev.summary;
        cd.location = ev.location;
        cd.meetingUrl = ev.meetingUrl;
        cd.startSec = ev.startSec;
        cd.endSec = ev.endSec;
        cd.allDay = ev.allDay;
        cd.ongoing = ongoing;
        cd.remainingSec = ongoing ? std::max<int64_t>(0, ev.endSec - nowSec) : std::max<int64_t>(0, ev.startSec - nowSec);
        out.push_back(std::move(cd));
        if (out.size() >= maxItems) break;
    }
    return out;
}

std::string formatCountdownCompact(const CalendarCountdown& countdown) {
    int64_t rem = std::max<int64_t>(0, countdown.remainingSec);
    int64_t hours = rem / 3600;
    int64_t mins = (rem % 3600) / 60;
    int64_t secs = rem % 60;
    char buf[64]{};
    if (countdown.ongoing) {
        if (hours > 0) {
            std::snprintf(buf, sizeof(buf), "进行中 %lldh%02lldm", static_cast<long long>(hours), static_cast<long long>(mins));
        } else if (mins > 0) {
            std::snprintf(buf, sizeof(buf), "进行中 %lld分", static_cast<long long>(mins));
        } else {
            std::snprintf(buf, sizeof(buf), "剩余 %02lld:%02lld", static_cast<long long>(mins), static_cast<long long>(secs));
        }
    } else {
        if (hours > 0) {
            std::snprintf(buf, sizeof(buf), "%lldh%02lldm后", static_cast<long long>(hours), static_cast<long long>(mins));
        } else if (mins >= 5) {
            std::snprintf(buf, sizeof(buf), "%lld分后", static_cast<long long>(mins));
        } else {
            std::snprintf(buf, sizeof(buf), "%02lld:%02lld", static_cast<long long>(mins), static_cast<long long>(secs));
        }
    }
    return buf;
}

std::string formatTimeRange(int64_t startSec, int64_t endSec, bool allDay) {
    if (allDay) return "全天";
    std::time_t st = static_cast<std::time_t>(startSec);
    std::time_t en = static_cast<std::time_t>(endSec);
    std::tm stTm{}, enTm{};
#ifdef _WIN32
    if (localtime_s(&stTm, &st) != 0 || localtime_s(&enTm, &en) != 0) return {};
#else
    if (!localtime_r(&st, &stTm) || !localtime_r(&en, &enTm)) return {};
#endif
    char buf[48]{};
    if (endSec > startSec) {
        bool crossDay = (stTm.tm_year != enTm.tm_year || stTm.tm_yday != enTm.tm_yday);
        if (crossDay) {
            std::snprintf(buf, sizeof(buf), "%02d:%02d - 次日 %02d:%02d", stTm.tm_hour, stTm.tm_min, enTm.tm_hour, enTm.tm_min);
        } else {
            std::snprintf(buf, sizeof(buf), "%02d:%02d - %02d:%02d", stTm.tm_hour, stTm.tm_min, enTm.tm_hour, enTm.tm_min);
        }
    } else {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", stTm.tm_hour, stTm.tm_min);
    }
    return buf;
}

// ---------- Windows DPAPI 凭据存储 ----------

namespace {
std::filesystem::path credentialFilePath(const std::filesystem::path& dataDir, const std::string& sourceId) {
    return dataDir / "calendar" / (sourceId + ".dpapi");
}
} // namespace

bool saveCalendarCredentialDpapi(
    const std::filesystem::path& dataDir,
    const std::string& sourceId,
    const std::string& username,
    const std::string& secret,
    std::string* errorOut) {
    if (dataDir.empty() || !isValidSourceId(sourceId)) {
        if (errorOut) *errorOut = "凭据存储目录或日历源 ID 无效";
        return false;
    }
    if (username.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
        secret.find_first_of("\r\n\0", 0, 3) != std::string::npos) {
        if (errorOut) *errorOut = "凭据用户名或密码包含非法换行或控制字符";
        return false;
    }
#ifdef _WIN32
    std::string payload = username + "\n" + secret;
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(payload.data());
    inBlob.cbData = static_cast<DWORD>(payload.size());
    DATA_BLOB outBlob{};
    bool ok = CryptProtectData(&inBlob, L"DotIsle.Calendar", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob) != FALSE;
    SecureZeroMemory(payload.data(), payload.size());
    if (!ok) {
        if (errorOut) *errorOut = "DPAPI 加密凭据失败";
        return false;
    }
    std::error_code ec;
    auto target = credentialFilePath(dataDir, sourceId);
    std::filesystem::create_directories(target.parent_path(), ec);
    auto tmp = target;
    tmp += ".tmp";
    bool written = false;
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs.write(reinterpret_cast<const char*>(outBlob.pbData), static_cast<std::streamsize>(outBlob.cbData));
            ofs.flush();
            written = ofs.good();
        }
    }
    LocalFree(outBlob.pbData);
    if (!written) {
        std::filesystem::remove(tmp, ec);
        if (errorOut) *errorOut = "写入加密凭据文件失败";
        return false;
    }
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::filesystem::remove(target, ec);
        ec.clear();
        std::filesystem::rename(tmp, target, ec);
    }
    if (ec) {
        std::filesystem::remove(tmp, ec);
        if (errorOut) *errorOut = "替换加密凭据文件失败";
        return false;
    }
    return true;
#else
    (void)username;
    (void)secret;
    if (errorOut) *errorOut = "DPAPI 仅在 Windows 平台可用";
    return false;
#endif
}

bool loadCalendarCredentialDpapi(
    const std::filesystem::path& dataDir,
    const std::string& sourceId,
    std::string& usernameOut,
    std::string& secretOut) {
    usernameOut.clear();
    secretOut.clear();
    if (dataDir.empty() || !isValidSourceId(sourceId)) return false;
#ifdef _WIN32
    auto target = credentialFilePath(dataDir, sourceId);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(target, ec)) return false;
    std::ifstream ifs(target, std::ios::binary);
    if (!ifs) return false;
    std::string cipher((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (cipher.empty() || cipher.size() > 65536) return false;

    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(cipher.data());
    inBlob.cbData = static_cast<DWORD>(cipher.size());
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }
    std::string plain(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    auto nl = plain.find('\n');
    if (nl == std::string::npos) {
        secretOut = plain;
    } else {
        usernameOut = plain.substr(0, nl);
        secretOut = plain.substr(nl + 1);
    }
    SecureZeroMemory(plain.data(), plain.size());
    return true;
#else
    return false;
#endif
}

void removeCalendarCredentialDpapi(const std::filesystem::path& dataDir, const std::string& sourceId) {
    if (dataDir.empty() || !isValidSourceId(sourceId)) return;
    std::error_code ec;
    std::filesystem::remove(credentialFilePath(dataDir, sourceId), ec);
}

bool hasCalendarCredentialDpapi(const std::filesystem::path& dataDir, const std::string& sourceId) {
    if (dataDir.empty() || !isValidSourceId(sourceId)) return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(credentialFilePath(dataDir, sourceId), ec);
}

namespace {

bool isTlsTransportError(const std::string& err) {
    const std::string lower = asciiLower(err);
    return lower.find("tls") != std::string::npos ||
           lower.find("ssl") != std::string::npos ||
           lower.find("cert") != std::string::npos ||
           lower.find("certificate") != std::string::npos ||
           lower.find("证书") != std::string::npos ||
           lower.find("12175") != std::string::npos ||
           lower.find("12037") != std::string::npos ||
           lower.find("12038") != std::string::npos ||
           lower.find("12044") != std::string::npos ||
           lower.find("12045") != std::string::npos ||
           lower.find("12057") != std::string::npos ||
           lower.find("12169") != std::string::npos;
}

bool isSsrfOrBlockedError(const std::string& err) {
    const std::string lower = asciiLower(err);
    return lower.find("ssrf") != std::string::npos ||
           lower.find("私有") != std::string::npos ||
           lower.find("回环") != std::string::npos ||
           lower.find("非公网") != std::string::npos ||
           lower.find("内网") != std::string::npos;
}

int64_t elapsedMs(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - start)
        .count();
}

} // namespace

CalendarSourceTestResult testCalendarSourceDryRun(
    const CalendarSource& source,
    const std::string& secret,
    int64_t nowSec,
    const DnsResolverFn& dnsResolver,
    const HttpRequestFn& httpTransport) {
    const auto totalStart = std::chrono::steady_clock::now();
    CalendarSourceTestResult result{};
    const int64_t effectiveNow = nowSec > 0 ? nowSec : unixNowSec();
    const int64_t windowStart = effectiveNow - kSecondsPerDay;
    const int64_t windowEnd = effectiveNow + 2 * kSecondsPerDay;

    // Stage 1: config / URL validation
    const auto cfgStart = std::chrono::steady_clock::now();
    if (source.kind == SourceKind::LocalFile) {
        std::string fileErr;
        if (!validateLocalIcsPath(source.url, &fileErr)) {
            const std::string detail = fileErr.empty() ? "本地 .ics 日历路径无效或不受支持" : fileErr;
            result.stages.push_back({"config", false, "config_invalid", detail, elapsedMs(cfgStart)});
            result.ok = false;
            result.stage = "config";
            result.code = "config_invalid";
            result.message = detail;
            result.remediation = "请确认选择的是本机磁盘上的 .ics 普通文件（禁止 UNC 网络路径与符号链接）。";
            result.totalLatencyMs = elapsedMs(totalStart);
            return result;
        }
        result.stages.push_back({"config", true, "ok", "本地 .ics 文件路径校验通过", elapsedMs(cfgStart)});

        const auto parseStart = std::chrono::steady_clock::now();
        std::string content;
        if (!readLocalIcsFileSecure(source.url, content, &fileErr)) {
            const std::string detail = fileErr.empty() ? "无法安全读取本地日历文件" : fileErr;
            result.stages.push_back({"parse", false, "file_error", detail, elapsedMs(parseStart)});
            result.ok = false;
            result.stage = "parse";
            result.code = "file_error";
            result.message = detail;
            result.remediation = "请检查文件是否存在、未被独占锁定，且大小未超过 4 MB 限制。";
            result.totalLatencyMs = elapsedMs(totalStart);
            return result;
        }
        std::string parseErr;
        auto events = parseIcsEvents(content, source.id.empty() ? "dry-run" : source.id,
                                     source.name.empty() ? "dry-run" : source.name,
                                     windowStart, windowEnd, &parseErr);
        if (!parseErr.empty()) {
            result.stages.push_back({"parse", false, "parse_error", parseErr, elapsedMs(parseStart)});
            result.ok = false;
            result.stage = "parse";
            result.code = "parse_error";
            result.message = parseErr;
            result.remediation = "请确认文件内容符合 RFC 5545 标准并包含 BEGIN:VCALENDAR 块。";
            result.totalLatencyMs = elapsedMs(totalStart);
            return result;
        }
        result.stages.push_back({"parse", true, "ok",
                                 "ICS 解析成功，当前窗口内发现 " + std::to_string(events.size()) + " 条日程",
                                 elapsedMs(parseStart)});
        result.ok = true;
        result.stage = "ok";
        result.code = "ok";
        result.eventCount = events.size();
        result.message = "本地日历源校验通过";
        result.totalLatencyMs = elapsedMs(totalStart);
        return result;
    }

    const std::string normalizedUrl = normalizeCalendarUrl(source.url);
    std::string urlErr;
    ParsedUrl parsedUrl{};
    if (!validateCalendarUrl(normalizedUrl, &urlErr) || !parseHttpsUrl(normalizedUrl, parsedUrl, &urlErr)) {
        const std::string detail = urlErr.empty() ? "日历 URL 无效或不符合安全策略" : urlErr;
        const bool isSsrf = isSsrfOrBlockedError(detail);
        const std::string code = isSsrf ? "ssrf_blocked" : "config_invalid";
        result.stages.push_back({"config", false, code, detail, elapsedMs(cfgStart)});
        result.ok = false;
        result.stage = "config";
        result.code = code;
        result.message = detail;
        result.remediation = isSsrf
            ? "出于 SSRF 安全防护，禁止访问本机回环、内网域名或私有 IP 地址，请改用公网 HTTPS 订阅链接。"
            : "请输入有效的公网 https:// 或 webcal:// 日历订阅地址，且不要在 URL 中嵌入明文账号密码。";
        result.totalLatencyMs = elapsedMs(totalStart);
        return result;
    }
    result.stages.push_back({"config", true, "ok", "HTTPS 日历地址与安全策略校验通过", elapsedMs(cfgStart)});

    // Stage 2: DNS resolution + public IP SSRF check
    const auto dnsStart = std::chrono::steady_clock::now();
    const DnsResolverFn resolver = dnsResolver ? dnsResolver : DnsResolverFn(systemDnsResolve);
    std::vector<std::string> resolvedIps;
    bool ipLiteralPublic = false;
    if (parseIpLiteral(parsedUrl.host, ipLiteralPublic)) {
        if (!ipLiteralPublic) {
            result.stages.push_back({"dns", false, "ssrf_blocked", "目标 IP 属于非公网地址，已拦截", elapsedMs(dnsStart)});
            result.ok = false;
            result.stage = "dns";
            result.code = "ssrf_blocked";
            result.message = "目标 IP 属于非公网地址，已拦截";
            result.remediation = "请确认日历服务器为公网可访问地址，禁止连接私有网络或回环地址。";
            result.totalLatencyMs = elapsedMs(totalStart);
            return result;
        }
        resolvedIps.push_back(parsedUrl.host);
    } else {
        std::string dnsErr;
        resolvedIps = resolver(parsedUrl.host, &dnsErr);
        if (resolvedIps.empty()) {
            const std::string detail = dnsErr.empty() ? "DNS 解析失败，无法解析目标域名" : dnsErr;
            result.stages.push_back({"dns", false, "dns_failed", detail, elapsedMs(dnsStart)});
            result.ok = false;
            result.stage = "dns";
            result.code = "dns_failed";
            result.message = detail;
            result.remediation = "请检查域名拼写、本机网络连接或 DNS 服务器设置。";
            result.totalLatencyMs = elapsedMs(totalStart);
            return result;
        }
        for (const auto& ip : resolvedIps) {
            if (!isPublicIpAddress(ip)) {
                const std::string detail = "目标域名解析到私有或回环 IP，已拦截（SSRF 防护）";
                result.stages.push_back({"dns", false, "ssrf_blocked", detail, elapsedMs(dnsStart)});
                result.ok = false;
                result.stage = "dns";
                result.code = "ssrf_blocked";
                result.message = detail;
                result.remediation = "目标域名指向内网或回环地址，出于安全策略已拒绝连接。";
                result.totalLatencyMs = elapsedMs(totalStart);
                return result;
            }
        }
    }
    result.stages.push_back({"dns", true, "ok",
                             "DNS 解析成功（" + std::to_string(resolvedIps.size()) + " 个公网地址）",
                             elapsedMs(dnsStart)});

    // Stage 3/4/5: TLS handshake -> HTTP response -> Auth verification
    const auto netStart = std::chrono::steady_clock::now();
    std::vector<std::pair<std::string, std::string>> headers;
    headers.emplace_back("Accept", source.kind == SourceKind::CalDav ? "application/xml, text/calendar" : "text/calendar, text/plain");
    if (!secret.empty()) {
        if (!source.username.empty()) {
            std::string rawBasic = source.username + ":" + secret;
            headers.emplace_back("Authorization", "Basic " + base64Encode(rawBasic));
            zeroString(rawBasic);
        } else {
            headers.emplace_back("Authorization", "Bearer " + secret);
        }
    }

    std::string method = "GET";
    std::string reqBody;
    if (source.kind == SourceKind::CalDav) {
        method = "REPORT";
        headers.emplace_back("Depth", "1");
        headers.emplace_back("Content-Type", "application/xml; charset=utf-8");
        reqBody = buildCalDavReportBody(windowStart, windowEnd);
    }

    // Reuse the verified DNS result for the first hop while preserving full SSRF checks on redirects.
    const std::string initialHostLower = asciiLower(parsedUrl.host);
    DnsResolverFn cachedResolver = [initialHostLower, resolvedIps, resolver](const std::string& host, std::string* errOut) -> std::vector<std::string> {
        if (asciiLower(host) == initialHostLower) {
            return resolvedIps;
        }
        return resolver(host, errOut);
    };

    HttpResponse resp = fetchCalendarUrlSecure(method, normalizedUrl, headers, reqBody, cachedResolver, httpTransport);
    for (auto& kv : headers) {
        if (asciiLower(kv.first) == "authorization") zeroString(kv.second);
    }
    const int64_t netMs = elapsedMs(netStart);
    result.httpStatus = resp.statusCode;

    if (!resp.error.empty()) {
        if (isTlsTransportError(resp.error)) {
            result.stages.push_back({"tls", false, "tls_error", resp.error, netMs});
            result.ok = false;
            result.stage = "tls";
            result.code = "tls_error";
            result.message = resp.error;
            result.remediation = "HTTPS 证书校验或 TLS 握手失败，请检查服务器证书链、系统时钟或代理拦截设置。";
        } else if (isSsrfOrBlockedError(resp.error)) {
            result.stages.push_back({"tls", true, "ok", "初始安全校验已通过", 0});
            result.stages.push_back({"http", false, "ssrf_blocked", resp.error, netMs});
            result.ok = false;
            result.stage = "http";
            result.code = "ssrf_blocked";
            result.message = resp.error;
            result.remediation = "重定向目标被 SSRF 安全策略拦截，请直接使用最终公网 HTTPS 地址。";
        } else {
            result.stages.push_back({"tls", true, "ok", "TLS 通道建立完成", 0});
            result.stages.push_back({"http", false, "http_error", resp.error, netMs});
            result.ok = false;
            result.stage = "http";
            result.code = "http_error";
            result.message = resp.error;
            result.remediation = "HTTP 请求失败或超时，请检查网络连接、防火墙放行规则及目标服务可用性。";
        }
        result.totalLatencyMs = elapsedMs(totalStart);
        return result;
    }

    result.stages.push_back({"tls", true, "ok", "TLS 握手与证书校验通过", 0});

    if (resp.statusCode == 401 || resp.statusCode == 403) {
        const std::string detail = "服务器拒绝认证（HTTP " + std::to_string(resp.statusCode) + "）";
        result.stages.push_back({"http", true, "ok", "已收到服务器响应（HTTP " + std::to_string(resp.statusCode) + "）", netMs});
        result.stages.push_back({"auth", false, "auth_failed", detail, 0});
        result.ok = false;
        result.stage = "auth";
        result.code = "auth_failed";
        result.message = detail;
        result.remediation = "认证失败，请核对用户名、应用专用密码或订阅链接中的访问令牌是否有效。";
        result.totalLatencyMs = elapsedMs(totalStart);
        return result;
    }

    if (resp.statusCode < 200 || resp.statusCode >= 300) {
        const std::string detail = "服务器返回异常状态码 HTTP " + std::to_string(resp.statusCode);
        result.stages.push_back({"http", false, "http_error", detail, netMs});
        result.ok = false;
        result.stage = "http";
        result.code = "http_error";
        result.message = detail;
        result.remediation = (resp.statusCode == 404)
            ? "目标日历资源不存在（HTTP 404），请检查订阅链接路径是否完整或已失效。"
            : "日历服务器返回非 2xx 响应，请稍后重试或确认服务端状态。";
        result.totalLatencyMs = elapsedMs(totalStart);
        return result;
    }

    result.stages.push_back({"http", true, "ok", "HTTP " + std::to_string(resp.statusCode) + " 响应正常", netMs});
    result.stages.push_back({"auth", true, "ok", "身份校验通过", 0});

    // Stage 6: ICS / CalDAV payload parsing
    const auto parseStart = std::chrono::steady_clock::now();
    std::vector<CalendarEvent> events;
    std::string parseErr;
    const std::string srcId = source.id.empty() ? "dry-run" : source.id;
    const std::string srcName = source.name.empty() ? "dry-run" : source.name;
    if (source.kind == SourceKind::CalDav) {
        auto blobs = extractCalDavCalendarData(resp.body);
        if (!blobs.empty()) {
            for (const auto& blob : blobs) {
                auto parsed = parseIcsEvents(blob, srcId, srcName, windowStart, windowEnd, nullptr);
                events.insert(events.end(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
            }
        } else if (resp.body.find("BEGIN:VCALENDAR") != std::string::npos) {
            events = parseIcsEvents(resp.body, srcId, srcName, windowStart, windowEnd, &parseErr);
        } else if (asciiLower(resp.body).find("multistatus") == std::string::npos) {
            parseErr = "CalDAV 响应不包含有效的 calendar-data 或 ICS 数据";
        }
    } else {
        events = parseIcsEvents(resp.body, srcId, srcName, windowStart, windowEnd, &parseErr);
    }

    if (!parseErr.empty()) {
        result.stages.push_back({"parse", false, "parse_error", parseErr, elapsedMs(parseStart)});
        result.ok = false;
        result.stage = "parse";
        result.code = "parse_error";
        result.message = parseErr;
        result.remediation = "返回内容不是有效的 RFC 5545 ICS 日历数据，请确认链接指向原始 .ics 订阅源而非网页登录页。";
        result.totalLatencyMs = elapsedMs(totalStart);
        return result;
    }

    result.stages.push_back({"parse", true, "ok",
                             "日历解析成功，当前窗口内发现 " + std::to_string(events.size()) + " 条日程",
                             elapsedMs(parseStart)});
    result.ok = true;
    result.stage = "ok";
    result.code = "ok";
    result.eventCount = events.size();
    result.message = "日历源连通性与解析干跑全部通过";
    result.totalLatencyMs = elapsedMs(totalStart);
    return result;
}

// ---------- CalendarSyncMonitor ----------

CalendarSyncMonitor::~CalendarSyncMonitor() {
    stop();
}

void CalendarSyncMonitor::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        pending_.store(false);
    }
    cancelGroup_.cancel();
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void CalendarSyncMonitor::setTransportForTesting(DnsResolverFn dnsResolver, HttpRequestFn httpTransport) {
    std::lock_guard lock(mutex_);
    customDns_ = std::move(dnsResolver);
    customHttp_ = std::move(httpTransport);
}

bool CalendarSyncMonitor::shouldPoll(const CalendarConfig& cfg, int64_t nowSec) const noexcept {
    if (!cfg.enabled) return false;
    int64_t due = nextPollSec_.load(std::memory_order_acquire);
    return due == 0 || nowSec >= due;
}

void CalendarSyncMonitor::triggerRefresh(
    const CalendarConfig& cfg,
    const std::vector<CalendarSource>& sources,
    const std::filesystem::path& dataDir,
    bool force) {
    CalendarConfig clamped = cfg;
    clamped.clamp();
    int64_t now = unixNowSec();

    std::lock_guard lock(mutex_);
    // stop() 已置 stopping_ 但尚未 join 完成时，worker 不会再消费任务；此时入队只会把
    // pending_ 永久卡在 true 且该次刷新被静默丢弃，直接拒绝即可。
    if (stopping_) {
        return;
    }
    if (!clamped.enabled || sources.empty()) {
        ++latestGen_;
        events_.clear();
        statuses_.clear();
        lastError_.clear();
        lastPollSec_ = 0;
        pending_.store(false);
        nextPollSec_.store(0, std::memory_order_release);
        stateRev_.fetch_add(1, std::memory_order_release);
        return;
    }
    if (!force && lastPollSec_ > 0 && (now - lastPollSec_) < static_cast<int64_t>(clamped.refreshMinutes) * 60) {
        nextPollSec_.store(lastPollSec_ + static_cast<int64_t>(clamped.refreshMinutes) * 60, std::memory_order_release);
        return;
    }
    lastPollSec_ = now;
    nextPollSec_.store(now + static_cast<int64_t>(clamped.refreshMinutes) * 60, std::memory_order_release);
    nextJob_.gen = ++latestGen_;
    nextJob_.cfg = clamped;
    nextJob_.sources = sources;
    nextJob_.dataDir = dataDir;
    pending_.store(true);
    stateRev_.fetch_add(1, std::memory_order_release);

    if (!worker_.joinable()) {
        stopping_ = false;
        worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
    }
    cv_.notify_one();
}

bool CalendarSyncMonitor::syncOnceForTesting(
    const CalendarConfig& cfg,
    const std::vector<CalendarSource>& sources,
    const std::filesystem::path& dataDir,
    int64_t nowSec) {
    Job job;
    {
        std::lock_guard lock(mutex_);
        job.gen = ++latestGen_;
        // 测试入口直接推进 latestGen_ 会使 worker 排队的任务失效；同步清掉 pending_，
        // 避免 worker 丢弃该任务后 UI 的“同步中”永久卡住。
        pending_.store(false);
    }
    job.cfg = cfg;
    job.cfg.clamp();
    job.sources = sources;
    job.dataDir = dataDir;
    executeJob(job, nowSec);
    std::lock_guard lock(mutex_);
    return lastError_.empty();
}

CalendarSyncSnapshot CalendarSyncMonitor::snapshot(const CalendarConfig& cfg, int64_t nowSec) const {
    CalendarConfig clamped = cfg;
    clamped.clamp();
    std::lock_guard lock(mutex_);
    CalendarSyncSnapshot snap;
    snap.pending = pending_.load();
    snap.lastSyncSec = lastSyncSec_;
    snap.lastError = lastError_;
    snap.statuses = statuses_;
    if (clamped.enabled) {
        snap.activeEvent = selectActiveCountdown(events_, nowSec, clamped.leadMinutes);
        snap.upcomingEvents = collectUpcomingEvents(events_, nowSec, kSecondsPerDay, 6);
    }
    return snap;
}

std::optional<CalendarCountdown> CalendarSyncMonitor::activeCountdown(const CalendarConfig& cfg, int64_t nowSec) const {
    CalendarConfig clamped = cfg;
    clamped.clamp();
    if (!clamped.enabled) return std::nullopt;
    std::lock_guard lock(mutex_);
    return selectActiveCountdown(events_, nowSec, clamped.leadMinutes);
}

std::vector<CalendarEvent> CalendarSyncMonitor::eventsSnapshot() const {
    std::lock_guard lock(mutex_);
    return events_;
}

void CalendarSyncMonitor::removeSource(const std::string& sourceId, const std::filesystem::path& dataDir) {
    removeCalendarCredentialDpapi(dataDir, sourceId);
    std::lock_guard lock(mutex_);
    ++latestGen_;
    pending_.store(false);
    // 移除源会连带取消在途/排队的整批刷新；清空退避让下一次周期轮询立即到期，
    // 消除剩余源最长一个刷新周期不更新的窗口。
    lastPollSec_ = 0;
    nextPollSec_.store(0, std::memory_order_release);
    std::erase_if(events_, [&](const CalendarEvent& ev) { return ev.sourceId == sourceId; });
    std::erase_if(statuses_, [&](const CalendarSourceStatus& st) { return st.id == sourceId; });
}

void CalendarSyncMonitor::executeJob(const Job& job, int64_t nowSec) {
    DnsResolverFn dnsFn;
    HttpRequestFn httpFn;
    {
        std::lock_guard lock(mutex_);
        if (stopping_ || job.gen != latestGen_) return;
        dnsFn = customDns_;
        httpFn = customHttp_;
    }

    if (!job.cfg.enabled || job.sources.empty()) {
        std::lock_guard lock(mutex_);
        if (job.gen != latestGen_) return;
        events_.clear();
        statuses_.clear();
        lastError_.clear();
        pending_.store(false);
        return;
    }

    // 拉取窗口：过去 24 小时 ~ 未来 48 小时（足够覆盖跨天进行中日程与次日提前提醒）
    const int64_t windowStart = nowSec - kSecondsPerDay;
    const int64_t windowEnd = nowSec + 2 * kSecondsPerDay;

    std::vector<CalendarEvent> allEvents;
    std::vector<CalendarSourceStatus> nextStatuses;
    std::string firstError;

    for (const auto& src : job.sources) {
        {
            std::lock_guard lock(mutex_);
            if (stopping_ || job.gen != latestGen_) return;
        }
        CalendarSourceStatus status;
        status.id = src.id;
        status.name = src.name;
        status.kind = src.kind;
        status.enabled = src.enabled;
        status.lastSyncSec = nowSec;

        if (!src.enabled) {
            status.ok = true;
            nextStatuses.push_back(std::move(status));
            continue;
        }

        // 本地 .ics 文件源：无需外网请求，严禁 UNC/符号链接/重解析点，直接安全读取并解析
        if (src.kind == SourceKind::LocalFile) {
            std::string fileErr;
            std::string content;
            if (!readLocalIcsFileSecure(src.url, content, &fileErr)) {
                status.ok = false;
                status.error = fileErr.empty() ? "无法安全读取本地日历文件" : fileErr;
                if (firstError.empty()) firstError = src.name + ": " + status.error;
                nextStatuses.push_back(std::move(status));
                continue;
            }
            std::string parseErr;
            auto srcEvents = parseIcsEvents(content, src.id, src.name, windowStart, windowEnd, &parseErr);
            if (!parseErr.empty()) {
                status.ok = false;
                status.error = parseErr;
                if (firstError.empty()) firstError = src.name + ": " + parseErr;
            } else {
                status.ok = true;
                status.eventCount = srcEvents.size();
                allEvents.insert(allEvents.end(), std::make_move_iterator(srcEvents.begin()), std::make_move_iterator(srcEvents.end()));
            }
            nextStatuses.push_back(std::move(status));
            continue;
        }

        std::string normalizedUrl = normalizeCalendarUrl(src.url);
        std::string urlErr;
        if (!validateCalendarUrl(normalizedUrl, &urlErr)) {
            status.ok = false;
            status.error = urlErr;
            if (firstError.empty()) firstError = src.name + ": " + urlErr;
            nextStatuses.push_back(std::move(status));
            continue;
        }

        std::vector<std::pair<std::string, std::string>> headers;
        headers.emplace_back("Accept", src.kind == SourceKind::CalDav ? "application/xml, text/calendar" : "text/calendar, text/plain");

        std::string credUser = src.username;
        std::string credSecret;
        if (loadCalendarCredentialDpapi(job.dataDir, src.id, credUser, credSecret) && !credSecret.empty()) {
            std::string user = credUser.empty() ? src.username : credUser;
            if (!user.empty()) {
                std::string rawBasic = user + ":" + credSecret;
                headers.emplace_back("Authorization", "Basic " + base64Encode(rawBasic));
                zeroString(rawBasic);
            } else {
                headers.emplace_back("Authorization", "Bearer " + credSecret);
            }
        }
        zeroString(credSecret);

        std::string method = "GET";
        std::string reqBody;
        if (src.kind == SourceKind::CalDav) {
            method = "REPORT";
            headers.emplace_back("Depth", "1");
            headers.emplace_back("Content-Type", "application/xml; charset=utf-8");
            reqBody = buildCalDavReportBody(windowStart, windowEnd);
        }

        HttpRequestFn activeHttpFn = httpFn;
#ifdef _WIN32
        if (!activeHttpFn) {
            activeHttpFn = [this](const std::string& reqMethod,
                                  const ParsedUrl& reqUrl,
                                  const std::string& /*pinnedIp*/,
                                  const std::vector<std::pair<std::string, std::string>>& reqHeaders,
                                  const std::string& reqPayload,
                                  size_t maxBytes) {
                return winHttpRequestImpl(reqMethod, reqUrl, reqHeaders, reqPayload, maxBytes, nullptr, &cancelGroup_);
            };
        }
#endif
        HttpResponse resp = fetchCalendarUrlSecure(method, normalizedUrl, headers, reqBody, dnsFn, activeHttpFn);
        for (auto& kv : headers) {
            if (asciiLower(kv.first) == "authorization") zeroString(kv.second);
        }
        if (!resp.ok()) {
            status.ok = false;
            status.error = !resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.statusCode));
            if (firstError.empty()) firstError = src.name + ": " + status.error;
            nextStatuses.push_back(std::move(status));
            continue;
        }

        std::vector<CalendarEvent> srcEvents;
        std::string parseErr;
        if (src.kind == SourceKind::CalDav) {
            auto blobs = extractCalDavCalendarData(resp.body);
            if (!blobs.empty()) {
                for (const auto& blob : blobs) {
                    auto parsed = parseIcsEvents(blob, src.id, src.name, windowStart, windowEnd, nullptr);
                    srcEvents.insert(srcEvents.end(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
                }
            } else if (resp.body.find("BEGIN:VCALENDAR") != std::string::npos) {
                srcEvents = parseIcsEvents(resp.body, src.id, src.name, windowStart, windowEnd, &parseErr);
            } else if (asciiLower(resp.body).find("multistatus") == std::string::npos) {
                parseErr = "CalDAV 响应不包含有效的 calendar-data 或 ICS 数据";
            }
        } else {
            srcEvents = parseIcsEvents(resp.body, src.id, src.name, windowStart, windowEnd, &parseErr);
        }

        if (!parseErr.empty()) {
            status.ok = false;
            status.error = parseErr;
            if (firstError.empty()) firstError = src.name + ": " + parseErr;
        } else {
            status.ok = true;
            status.eventCount = srcEvents.size();
            allEvents.insert(allEvents.end(), std::make_move_iterator(srcEvents.begin()), std::make_move_iterator(srcEvents.end()));
        }
        nextStatuses.push_back(std::move(status));
    }

    std::ranges::sort(allEvents, [](const CalendarEvent& a, const CalendarEvent& b) {
        if (a.startSec != b.startSec) return a.startSec < b.startSec;
        return a.endSec < b.endSec;
    });

    std::lock_guard lock(mutex_);
    if (stopping_ || job.gen != latestGen_) return;
    events_ = std::move(allEvents);
    statuses_ = std::move(nextStatuses);
    lastSyncSec_ = nowSec;
    lastError_ = firstError;
    pending_.store(false);
    stateRev_.fetch_add(1, std::memory_order_release);
}

void CalendarSyncMonitor::workerLoop(std::stop_token stopToken) {
    uint64_t processedGen = 0;
    while (!stopToken.stop_requested()) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [&]() {
                return stopping_ || stopToken.stop_requested() || nextJob_.gen != processedGen;
            });
            if (stopping_ || stopToken.stop_requested()) break;
            job = nextJob_;
            processedGen = job.gen;
            if (job.gen != latestGen_) continue;
        }
        executeJob(job, unixNowSec());
    }
}

} // namespace island::calendar
