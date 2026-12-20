#include "calendar_fetch_win32.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include "utf8_util.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace island::calendar_sync {
namespace {

#ifdef _WIN32
std::wstring utf8ToWideLocal(std::string_view s) {
    return ::island::utf8ToWide(s);
}

std::string resolveEnvPlaceholder(std::string_view ref) {
    if (ref.size() >= 4 && ref.starts_with("${") && ref.ends_with("}")) {
        const std::string varName(ref.substr(2, ref.size() - 3));
        const std::wstring wName = utf8ToWideLocal(varName);
        if (wName.empty()) return {};
        wchar_t buf[512]{};
        const DWORD len = GetEnvironmentVariableW(wName.c_str(), buf, static_cast<DWORD>(std::size(buf)));
        if (len > 0 && len < std::size(buf)) {
            return ::island::wideToUtf8(std::wstring_view(buf, len));
        }
    }
    return {};
}

std::string base64Encode(std::string_view in) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= in.size()) {
        const uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                           (static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8) |
                           static_cast<uint32_t>(static_cast<unsigned char>(in[i + 2]));
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
        i += 3;
    }
    const size_t rem = in.size() - i;
    if (rem == 1) {
        const uint32_t v = static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16;
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                           (static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

struct WinHttpHandle {
    HINTERNET h = nullptr;
    ~WinHttpHandle() {
        if (h) WinHttpCloseHandle(h);
    }
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
};

bool isSafeHeaderValue(std::string_view value) noexcept {
    if (value.empty() || value.size() > 512) return false;
    for (unsigned char c : value) {
        if (c == '\r' || c == '\n' || c == '\0') return false;
    }
    return true;
}

std::string queryWinHttpHeaderUtf8(HINTERNET request, DWORD queryFlag) {
    DWORD byteLen = 0;
    if (!WinHttpQueryHeaders(request, queryFlag, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &byteLen,
                             WINHTTP_NO_HEADER_INDEX)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
    }
    if (byteLen < sizeof(wchar_t) || byteLen > 8192) return {};
    std::wstring buf(byteLen / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, queryFlag, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &byteLen,
                             WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    size_t wcharCount = byteLen / sizeof(wchar_t);
    while (wcharCount > 0 && buf[wcharCount - 1] == L'\0') {
        --wcharCount;
    }
    buf.resize(wcharCount);
    return ::island::wideToUtf8(buf);
}
#endif

} // namespace

WinHttpCalendarFetchAdapter::~WinHttpCalendarFetchAdapter() {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(sessionMutex_);
    if (session_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(session_));
        session_ = nullptr;
    }
#endif
}

void* WinHttpCalendarFetchAdapter::ensureSession() {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(sessionMutex_);
    if (!session_) {
        HINTERNET h = WinHttpOpen(L"DotIsle-CalendarSync/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (h) {
            WinHttpSetTimeouts(h, 5000, 8000, 8000, 12000);
            session_ = h;
        }
    }
    return session_;
#else
    return nullptr;
#endif
}

FetchResult WinHttpCalendarFetchAdapter::fetch(const CalendarSource& source, size_t maxBytes) {
    return fetch(source, maxBytes, FetchCacheValidators{});
}

FetchResult WinHttpCalendarFetchAdapter::fetch(const CalendarSource& source, size_t maxBytes,
                                               const FetchCacheValidators& validators) {
    if (source.type == SourceType::LocalIcsFile) {
        LocalFileCalendarFetchAdapter localAdapter;
        return localAdapter.fetch(source, maxBytes);
    }

    FetchResult res;
    if (!isValidSourceUrl(source.type, source.url)) {
        res.error = "非法的日历订阅 URL（仅允许公网 HTTP/HTTPS，CalDAV 须使用 HTTPS）";
        return res;
    }
    const bool hasCredentials = !source.username.empty() || !source.credentialRef.empty();
    if (hasCredentials) {
        bool isHttpsPrefix =
            source.url.size() > 8 && (source.url[0] == 'h' || source.url[0] == 'H') &&
            (source.url[1] == 't' || source.url[1] == 'T') && (source.url[2] == 't' || source.url[2] == 'T') &&
            (source.url[3] == 'p' || source.url[3] == 'P') && (source.url[4] == 's' || source.url[4] == 'S') &&
            source.url[5] == ':' && source.url[6] == '/' && source.url[7] == '/';
        if (!isHttpsPrefix) {
            res.error = "携带认证凭据的日历订阅仅允许使用 HTTPS";
            return res;
        }
    }

#ifndef _WIN32
    (void)validators;
    res.error = "非 Windows 平台不支持 WinHTTP 远程抓取";
    return res;
#else
    const size_t limit = std::min(maxBytes, kMaxFetchResponseBytes);
    HINTERNET session = static_cast<HINTERNET>(ensureSession());
    if (!session) {
        res.error = "初始化 WinHTTP 会话失败";
        return res;
    }

    constexpr int kMaxRedirects = 5;
    std::string currentUrl = source.url;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        const std::wstring wUrl = utf8ToWideLocal(currentUrl);
        URL_COMPONENTSW uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256]{};
        wchar_t pathBuf[2048]{};
        uc.lpszHostName = hostBuf;
        uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

        if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
            res.error = "无法解析日历订阅 URL";
            return res;
        }
        if (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) {
            res.error = "日历订阅仅支持 HTTP/HTTPS 协议";
            return res;
        }
        if ((source.type == SourceType::CalDav || hasCredentials) && uc.nScheme != INTERNET_SCHEME_HTTPS) {
            res.error = "CalDAV 或携带认证凭据的日历订阅仅允许使用 HTTPS";
            return res;
        }

        WinHttpHandle connect(WinHttpConnect(session, hostBuf, uc.nPort, 0));
        if (!connect.h) {
            res.error = "无法连接到日历服务器";
            return res;
        }

        const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        const wchar_t* pathStr = (uc.dwUrlPathLength > 0) ? pathBuf : L"/";
        WinHttpHandle request(WinHttpOpenRequest(connect.h, L"GET", pathStr, nullptr, WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!request.h) {
            res.error = "创建日历 HTTP 请求失败";
            return res;
        }

        bool hasAuthHeader = false;
        std::wstring headers = L"Accept: text/calendar, text/plain, */*\r\n";
        if (uc.nScheme == INTERNET_SCHEME_HTTPS && source.type == SourceType::CalDav && !source.username.empty() &&
            !source.credentialRef.empty()) {
            const std::string secret = resolveEnvPlaceholder(source.credentialRef);
            if (!secret.empty()) {
                const std::string token = base64Encode(source.username + ":" + secret);
                headers += L"Authorization: Basic " + utf8ToWideLocal(token) + L"\r\n";
                hasAuthHeader = true;
            }
        }
        if (isSafeHeaderValue(validators.etag)) {
            headers += L"If-None-Match: " + utf8ToWideLocal(validators.etag) + L"\r\n";
        }
        if (isSafeHeaderValue(validators.lastModified)) {
            headers += L"If-Modified-Since: " + utf8ToWideLocal(validators.lastModified) + L"\r\n";
        }

        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy))) {
            res.error = "配置日历请求重定向策略失败";
            return res;
        }

        if (!WinHttpSendRequest(request.h, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_NO_REQUEST_DATA,
                                0, 0, 0) ||
            !WinHttpReceiveResponse(request.h, nullptr)) {
            res.error = "日历订阅请求失败或超时";
            return res;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            res.error = "读取日历 HTTP 状态码失败";
            return res;
        }

        if (statusCode == 304) {
            res.ok = true;
            res.notModified = true;
            res.etag = queryWinHttpHeaderUtf8(request.h, WINHTTP_QUERY_ETAG);
            if (res.etag.empty()) res.etag = validators.etag;
            res.lastModified = queryWinHttpHeaderUtf8(request.h, WINHTTP_QUERY_LAST_MODIFIED);
            if (res.lastModified.empty()) res.lastModified = validators.lastModified;
            return res;
        }

        if (!hasAuthHeader &&
            (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308)) {
            if (hop == kMaxRedirects) {
                res.error = "日历订阅重定向次数过多";
                return res;
            }
            const std::string location = queryWinHttpHeaderUtf8(request.h, WINHTTP_QUERY_LOCATION);
            const auto nextUrl = resolveAndValidateRedirectUrl(source.type, currentUrl, location);
            if (!nextUrl) {
                res.error = "日历订阅重定向目标非法或被拦截";
                return res;
            }
            currentUrl = *nextUrl;
            continue;
        }

        if (statusCode < 200 || statusCode >= 300) {
            res.error = "日历服务器返回 HTTP " + std::to_string(statusCode);
            return res;
        }

        res.etag = queryWinHttpHeaderUtf8(request.h, WINHTTP_QUERY_ETAG);
        res.lastModified = queryWinHttpHeaderUtf8(request.h, WINHTTP_QUERY_LAST_MODIFIED);

        std::string body;
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request.h, &available) && available > 0) {
            if (body.size() + available > limit) {
                res.error = "日历响应体积超过 4 MiB 上限";
                return res;
            }
            const size_t prevSize = body.size();
            body.resize(prevSize + available);
            DWORD downloaded = 0;
            if (!WinHttpReadData(request.h, body.data() + prevSize, available, &downloaded)) {
                res.error = "读取日历响应数据失败";
                return res;
            }
            body.resize(prevSize + downloaded);
            if (downloaded == 0) break;
        }

        res.ok = true;
        res.body = std::move(body);
        return res;
    }

    res.error = "日历订阅重定向次数过多";
    return res;
#endif
}

} // namespace island::calendar_sync
