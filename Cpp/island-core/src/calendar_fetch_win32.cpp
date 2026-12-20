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
#include "handles.h"
#include "utf8_util.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace island::calendar_sync {
namespace {

#ifdef _WIN32
std::wstring utf8ToWideLocal(std::string_view s) {
    return ::island::utf8ToWide(s);
}

struct ScopedZeroString {
    std::string value;
    ScopedZeroString() = default;
    explicit ScopedZeroString(std::string s) : value(std::move(s)) {}
    ~ScopedZeroString() {
        if (!value.empty()) {
            SecureZeroMemory(value.data(), value.size());
            value.clear();
        }
    }
    ScopedZeroString(const ScopedZeroString&) = delete;
    ScopedZeroString& operator=(const ScopedZeroString&) = delete;
};

struct ScopedZeroWString {
    std::wstring value;
    ScopedZeroWString() = default;
    explicit ScopedZeroWString(std::wstring s) : value(std::move(s)) {}
    ~ScopedZeroWString() {
        if (!value.empty()) {
            SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t));
            value.clear();
        }
    }
    ScopedZeroWString(const ScopedZeroWString&) = delete;
    ScopedZeroWString& operator=(const ScopedZeroWString&) = delete;
};

std::string resolveEnvPlaceholder(std::string_view ref) {
    if (ref.size() >= 4 && ref.starts_with("${") && ref.ends_with("}")) {
        const std::string varName(ref.substr(2, ref.size() - 3));
        const std::wstring wName = utf8ToWideLocal(varName);
        if (wName.empty()) return {};
        wchar_t buf[512]{};
        const DWORD len = GetEnvironmentVariableW(wName.c_str(), buf, static_cast<DWORD>(std::size(buf)));
        std::string result;
        if (len > 0 && len < std::size(buf)) {
            result = ::island::wideToUtf8(std::wstring_view(buf, len));
        }
        SecureZeroMemory(buf, sizeof(buf));
        return result;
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

bool isSafeHeaderValue(std::string_view value) noexcept {
    if (value.empty() || value.size() > 1024) return false;
    for (unsigned char c : value) {
        if (c == '\r' || c == '\n' || c == '\0' || (c < 0x20 && c != '\t') || c == 0x7F) return false;
    }
    return true;
}

bool isSafeBasicUsername(std::string_view username) noexcept {
    if (username.empty() || username.size() > 256) return false;
    for (unsigned char c : username) {
        if (c == ':' || c == '\r' || c == '\n' || c == '\0' || c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

bool isSafeCredentialSecret(std::string_view secret) noexcept {
    if (secret.empty() || secret.size() > 512) return false;
    for (unsigned char c : secret) {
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

#ifdef _WIN32
class ScopedActiveWinHttpHandle {
public:
    ScopedActiveWinHttpHandle(WinHttpCalendarFetchAdapter& owner, HINTERNET h) noexcept : owner_(&owner), handle_(h) {
        if (handle_) {
            owner_->registerHandleSlot(&handle_);
        }
    }

    ~ScopedActiveWinHttpHandle() { reset(); }

    ScopedActiveWinHttpHandle(const ScopedActiveWinHttpHandle&) = delete;
    ScopedActiveWinHttpHandle& operator=(const ScopedActiveWinHttpHandle&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return handle_ != nullptr; }
    [[nodiscard]] HINTERNET get() const noexcept { return handle_; }

    void abort() noexcept {
        if (owner_) owner_->closeHandleSlot(&handle_);
    }

    void reset() noexcept {
        if (owner_) {
            owner_->unregisterAndCloseHandleSlot(&handle_);
            owner_ = nullptr;
        }
    }

private:
    WinHttpCalendarFetchAdapter* owner_ = nullptr;
    HINTERNET handle_ = nullptr;
};
#endif

WinHttpCalendarFetchAdapter::~WinHttpCalendarFetchAdapter() {
    cancelActiveRequests();
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(sessionMutex_);
    if (session_) {
        WinHttpCloseHandle(static_cast<HINTERNET>(session_));
        session_ = nullptr;
    }
#endif
}

void WinHttpCalendarFetchAdapter::registerHandleSlot(void* slot) {
    std::lock_guard<std::mutex> lock(activeHandlesMutex_);
    activeHandleSlots_.push_back(slot);
}

void WinHttpCalendarFetchAdapter::closeHandleSlot(void* slot) {
#ifdef _WIN32
    HINTERNET toClose = nullptr;
    {
        std::lock_guard<std::mutex> lock(activeHandlesMutex_);
        if (slot) {
            auto* hp = static_cast<HINTERNET*>(slot);
            toClose = *hp;
            *hp = nullptr;
        }
    }
    if (toClose) {
        WinHttpCloseHandle(toClose);
    }
#else
    (void)slot;
#endif
}

void WinHttpCalendarFetchAdapter::unregisterAndCloseHandleSlot(void* slot) {
#ifdef _WIN32
    HINTERNET toClose = nullptr;
    {
        std::lock_guard<std::mutex> lock(activeHandlesMutex_);
        auto it = std::find(activeHandleSlots_.begin(), activeHandleSlots_.end(), slot);
        if (it != activeHandleSlots_.end()) {
            activeHandleSlots_.erase(it);
        }
        if (slot) {
            auto* hp = static_cast<HINTERNET*>(slot);
            toClose = *hp;
            *hp = nullptr;
        }
    }
    if (toClose) {
        WinHttpCloseHandle(toClose);
    }
#else
    (void)slot;
#endif
}

void WinHttpCalendarFetchAdapter::cancelActiveRequests() {
#ifdef _WIN32
    std::vector<HINTERNET> toClose;
    {
        std::lock_guard<std::mutex> lock(activeHandlesMutex_);
        toClose.reserve(activeHandleSlots_.size());
        for (void* slot : activeHandleSlots_) {
            if (!slot) continue;
            auto* hp = static_cast<HINTERNET*>(slot);
            if (*hp) {
                toClose.push_back(*hp);
                *hp = nullptr;
            }
        }
    }
    for (HINTERNET h : toClose) {
        WinHttpCloseHandle(h);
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
    return fetch(source, maxBytes, FetchCacheValidators{}, std::stop_token{});
}

FetchResult WinHttpCalendarFetchAdapter::fetch(const CalendarSource& source, size_t maxBytes,
                                               const FetchCacheValidators& validators) {
    return fetch(source, maxBytes, validators, std::stop_token{});
}

FetchResult WinHttpCalendarFetchAdapter::fetch(const CalendarSource& source, size_t maxBytes,
                                               const FetchCacheValidators& validators, std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        FetchResult cancelled;
        cancelled.error = "日历同步已取消";
        return cancelled;
    }

    if (source.type == SourceType::LocalIcsFile) {
        LocalFileCalendarFetchAdapter localAdapter;
        return localAdapter.fetch(source, maxBytes);
    }

    FetchResult res;
    if (!isValidSourceUrl(source.type, source.url)) {
        res.error = "非法的日历订阅 URL（仅允许公网 HTTPS）";
        return res;
    }

#ifndef _WIN32
    (void)validators;
    res.error = "非 Windows 平台不支持 WinHTTP 远程抓取";
    return res;
#else
    const bool hasCredentials = !source.username.empty() || !source.credentialRef.empty();
    const size_t limit = std::min(maxBytes, kMaxFetchResponseBytes);
    HINTERNET session = static_cast<HINTERNET>(ensureSession());
    if (!session) {
        res.error = "初始化 WinHTTP 会话失败";
        return res;
    }

    constexpr int kMaxRedirects = 5;
    std::string currentUrl = source.url;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        if (stopToken.stop_requested()) {
            res.error = "日历同步已取消";
            return res;
        }
        if (!isValidSourceUrl(source.type, currentUrl)) {
            res.error = "非法的日历订阅 URL（仅允许公网 HTTPS）";
            return res;
        }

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
        if (uc.nScheme != INTERNET_SCHEME_HTTPS) {
            res.error = "日历订阅仅允许使用 HTTPS 协议";
            return res;
        }

        ScopedActiveWinHttpHandle connect(*this, WinHttpConnect(session, hostBuf, uc.nPort, 0));
        if (!connect) {
            res.error = "无法连接到日历服务器";
            return res;
        }

        const wchar_t* pathStr = (uc.dwUrlPathLength > 0) ? pathBuf : L"/";
        ScopedActiveWinHttpHandle request(*this, WinHttpOpenRequest(connect.get(), L"GET", pathStr, nullptr,
                                                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                                    WINHTTP_FLAG_SECURE));
        if (!request) {
            res.error = "创建日历 HTTP 请求失败";
            return res;
        }

        std::stop_callback stopCb(stopToken, [&]() noexcept {
            request.abort();
            connect.abort();
        });
        if (stopToken.stop_requested()) {
            res.error = "日历同步已取消";
            return res;
        }

        bool hasAuthHeader = false;
        ScopedZeroWString headers(L"Accept: text/calendar, application/xml, text/xml, text/plain, */*\r\n");
        if (source.type == SourceType::CalDav && !source.username.empty() && !source.credentialRef.empty()) {
            if (!isSafeBasicUsername(source.username)) {
                res.error = "日历认证用户名包含非法控制字符";
                return res;
            }
            ScopedZeroString secret(resolveEnvPlaceholder(source.credentialRef));
            if (!secret.value.empty()) {
                if (!isSafeCredentialSecret(secret.value)) {
                    res.error = "日历认证凭据包含非法控制字符";
                    return res;
                }
                ScopedZeroString userPass;
                userPass.value.reserve(source.username.size() + 1 + secret.value.size());
                userPass.value.append(source.username);
                userPass.value.push_back(':');
                userPass.value.append(secret.value);
                ScopedZeroString token(base64Encode(userPass.value));
                if (!isSafeHeaderValue(token.value)) {
                    res.error = "构造日历认证请求头失败";
                    return res;
                }
                ScopedZeroWString wToken(utf8ToWideLocal(token.value));
                headers.value += L"Authorization: Basic ";
                headers.value += wToken.value;
                headers.value += L"\r\n";
                hasAuthHeader = true;
            }
        }
        if (isSafeHeaderValue(validators.etag)) {
            headers.value += L"If-None-Match: " + utf8ToWideLocal(validators.etag) + L"\r\n";
        }
        if (isSafeHeaderValue(validators.lastModified)) {
            headers.value += L"If-Modified-Since: " + utf8ToWideLocal(validators.lastModified) + L"\r\n";
        }

        DWORD disableRedirects = WINHTTP_DISABLE_REDIRECTS;
        if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disableRedirects,
                              sizeof(disableRedirects))) {
            res.error = "配置日历请求禁用自动重定向失败";
            return res;
        }
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy))) {
            res.error = "配置日历请求重定向策略失败";
            return res;
        }

        const bool sendOk =
            WinHttpSendRequest(request.get(), headers.value.c_str(), static_cast<DWORD>(headers.value.size()),
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request.get(), nullptr);
        if (!headers.value.empty()) {
            SecureZeroMemory(headers.value.data(), headers.value.size() * sizeof(wchar_t));
            headers.value.clear();
        }
        if (!sendOk) {
            res.error = stopToken.stop_requested() ? "日历同步已取消" : "日历订阅请求失败或超时";
            return res;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            res.error = "读取日历 HTTP 状态码失败";
            return res;
        }

        if (statusCode == 304) {
            res.ok = true;
            res.notModified = true;
            res.etag = queryWinHttpHeaderUtf8(request.get(), WINHTTP_QUERY_ETAG);
            if (res.etag.empty()) res.etag = validators.etag;
            res.lastModified = queryWinHttpHeaderUtf8(request.get(), WINHTTP_QUERY_LAST_MODIFIED);
            if (res.lastModified.empty()) res.lastModified = validators.lastModified;
            return res;
        }

        if (!hasCredentials && !hasAuthHeader &&
            (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308)) {
            if (hop == kMaxRedirects) {
                res.error = "日历订阅重定向次数过多";
                return res;
            }
            const std::string location = queryWinHttpHeaderUtf8(request.get(), WINHTTP_QUERY_LOCATION);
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

        res.etag = queryWinHttpHeaderUtf8(request.get(), WINHTTP_QUERY_ETAG);
        res.lastModified = queryWinHttpHeaderUtf8(request.get(), WINHTTP_QUERY_LAST_MODIFIED);

        std::string body;
        for (;;) {
            if (stopToken.stop_requested()) {
                res.error = "日历同步已取消";
                return res;
            }
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request.get(), &available)) {
                res.error = stopToken.stop_requested() ? "日历同步已取消" : "查询日历响应数据失败";
                return res;
            }
            if (available == 0) break;
            if (available > limit || body.size() > limit - available) {
                res.error = "日历响应体积超过 4 MiB 上限";
                return res;
            }
            const size_t prevSize = body.size();
            body.resize(prevSize + available);
            DWORD downloaded = 0;
            if (!WinHttpReadData(request.get(), body.data() + prevSize, available, &downloaded)) {
                res.error = stopToken.stop_requested() ? "日历同步已取消" : "读取日历响应数据失败";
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

FetchResult WinHttpCalendarFetchAdapter::fetchLoopbackForCancelTest(std::string_view url, std::stop_token stopToken) {
    FetchResult res;
    if (!url.starts_with("http://127.0.0.1:")) {
        res.error = "loopback test URL must start with http://127.0.0.1:";
        return res;
    }
    if (stopToken.stop_requested()) {
        res.error = "日历同步已取消";
        return res;
    }
#ifndef _WIN32
    res.error = "非 Windows 平台不支持 WinHTTP 远程抓取";
    return res;
#else
    HINTERNET session = static_cast<HINTERNET>(ensureSession());
    if (!session) {
        res.error = "初始化 WinHTTP 会话失败";
        return res;
    }
    const std::wstring wUrl = utf8ToWideLocal(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTP) {
        res.error = "invalid loopback test URL";
        return res;
    }
    ScopedActiveWinHttpHandle connect(*this, WinHttpConnect(session, hostBuf, uc.nPort, 0));
    if (!connect) {
        res.error = "WinHttpConnect failed";
        return res;
    }
    const wchar_t* pathStr = (uc.dwUrlPathLength > 0) ? pathBuf : L"/";
    ScopedActiveWinHttpHandle request(*this, WinHttpOpenRequest(connect.get(), L"GET", pathStr, nullptr,
                                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!request) {
        res.error = "WinHttpOpenRequest failed";
        return res;
    }
    std::stop_callback stopCb(stopToken, [&]() noexcept {
        request.abort();
        connect.abort();
    });
    if (stopToken.stop_requested()) {
        res.error = "日历同步已取消";
        return res;
    }
    const bool ok =
        WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request.get(), nullptr);
    if (!ok) {
        res.error = stopToken.stop_requested() ? "日历同步已取消" : "WinHTTP request aborted or timed out";
        return res;
    }
    res.ok = true;
    return res;
#endif
}

} // namespace island::calendar_sync
