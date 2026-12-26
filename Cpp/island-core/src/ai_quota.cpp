#include "ai_quota.h"
#include "ai_quota_catalog.h"
#include "utf8_util.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#undef GetObject
#include <bcrypt.h>
#include <wincrypt.h>
#include <winhttp.h>
#include "handles.h"
#include "calendar_winhttp_guard.h"
#include "codex_pipe_state_machine.h"
#include "pipe_security_win32.h"
#include <roapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>

namespace island {
namespace {

using namespace winrt::Windows::Data::Json;
constexpr size_t kMaxReadBytes = 2 * 1024 * 1024;
constexpr int64_t kFreshSeconds = 6 * 3600;

int64_t unixNowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::wstring envVar(const wchar_t* name) {
    wchar_t buf[32768]{};
    DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
    return (n > 0 && n < ARRAYSIZE(buf)) ? std::wstring(buf, n) : std::wstring{};
}

std::wstring utf8ToWide(std::string_view s) {
    return island::utf8::utf8ToWide(s);
}

std::string wideToUtf8(std::wstring_view w) {
    return island::utf8::wideToUtf8(w);
}

std::wstring formatPercentLeft(double left) {
    wchar_t buf[64]{};
    std::swprintf(buf, ARRAYSIZE(buf), L"剩余 %.1f%%", std::clamp(left, 0.0, 100.0));
    return buf;
}

std::wstring formatMoney(double amount, const std::wstring& currency) {
    wchar_t buf[64]{};
    if (currency == L"USD") std::swprintf(buf, ARRAYSIZE(buf), L"$%.2f", amount);
    else if (currency == L"CNY") std::swprintf(buf, ARRAYSIZE(buf), L"¥%.2f", amount);
    else std::swprintf(buf, ARRAYSIZE(buf), L"%.2f %ls", amount, currency.c_str());
    return buf;
}

std::optional<int64_t> parseStampSec(const IJsonValue& v) {
    if (!v) return std::nullopt;
    if (v.ValueType() == JsonValueType::Number) {
        double d = v.GetNumber();
        if (!std::isfinite(d) || d <= 0.0) return std::nullopt;
        int64_t n = static_cast<int64_t>(d);
        return (n >= 100000000000LL) ? (n / 1000) : n;
    }
    if (v.ValueType() == JsonValueType::String) {
        std::wstring s(v.GetString());
        if (s.size() >= 19 && s[4] == L'-' && s[7] == L'-' && (s[10] == L'T' || s[10] == L' ')) {
            std::tm tm{};
            int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
            if (swscanf_s(s.c_str(), L"%d-%d-%d%*c%d:%d:%d", &y, &mo, &d, &h, &mi, &sc) == 6) {
                tm.tm_year = y - 1900;
                tm.tm_mon = mo - 1;
                tm.tm_mday = d;
                tm.tm_hour = h;
                tm.tm_min = mi;
                tm.tm_sec = sc;
                time_t t = _mkgmtime(&tm);
                if (t > 0) return static_cast<int64_t>(t);
            }
        }
        try {
            int64_t n = std::stoll(s);
            if (n > 0) return (n >= 100000000000LL) ? (n / 1000) : n;
        } catch (...) {}
    }
    return std::nullopt;
}

std::optional<double> jsonNum(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return std::nullopt;
    auto v = obj.TryLookup(key);
    if (!v) return std::nullopt;
    if (v.ValueType() == JsonValueType::Number) {
        double d = v.GetNumber();
        return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
    }
    if (v.ValueType() == JsonValueType::String) {
        try {
            double d = std::stod(std::wstring(v.GetString()));
            return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
        } catch (...) {}
    }
    return std::nullopt;
}

std::wstring jsonStr(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return {};
    auto v = obj.TryLookup(key);
    return (v && v.ValueType() == JsonValueType::String) ? std::wstring(v.GetString()) : std::wstring{};
}

// ---------- 内存敏感数据清零工具 ----------

void secureZeroString(std::string& s) noexcept {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

void secureZeroWString(std::wstring& s) noexcept {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
        s.clear();
    }
}

struct WStringZeroGuard {
    std::wstring& target;
    ~WStringZeroGuard() noexcept { secureZeroWString(target); }
};

struct StringZeroGuard {
    std::string& target;
    ~StringZeroGuard() noexcept { secureZeroString(target); }
};

// ---------- WinHTTP 轻量请求：隔离本机守护进程与公网 SSRF 加固外部通道 ----------

std::vector<std::string> resolveHostIps(const std::string& host) {
    std::vector<std::string> ips;
    static const bool wsaReady = []() {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    if (!wsaReady) return ips;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        return ips;
    }
    std::set<std::string> seen;
    for (addrinfo* cur = res; cur != nullptr; cur = cur->ai_next) {
        char buf[INET6_ADDRSTRLEN]{};
        if (cur->ai_family == AF_INET) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(cur->ai_addr);
            if (inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf)) && seen.insert(buf).second) {
                ips.emplace_back(buf);
            }
        } else if (cur->ai_family == AF_INET6) {
            const auto* sa = reinterpret_cast<const sockaddr_in6*>(cur->ai_addr);
            if (inet_ntop(AF_INET6, &sa->sin6_addr, buf, sizeof(buf)) && seen.insert(buf).second) {
                ips.emplace_back(buf);
            }
        }
    }
    freeaddrinfo(res);
    return ips;
}

struct QuotaWinHttpCloseOp {
    bool operator()(HINTERNET h) const noexcept {
        return WinHttpCloseHandle(h) != FALSE;
    }
};

using QuotaWinHttpAsyncContext = calendar::AsyncRequestCoordinator<HINTERNET, QuotaWinHttpCloseOp>;

struct QuotaAsyncCloser {
    std::shared_ptr<QuotaWinHttpAsyncContext> ctx;
    ~QuotaAsyncCloser() noexcept {
        if (ctx) {
            ctx->requestClose();
            ctx->waitForHandleClosing();
        }
    }
};

void CALLBACK quotaWinHttpAsyncCallback(
    HINTERNET /*hInternet*/,
    DWORD_PTR dwContext,
    DWORD dwInternetStatus,
    LPVOID lpvStatusInformation,
    DWORD dwStatusInformationLength) {
    if (dwContext == 0) return;
    auto* holder = reinterpret_cast<std::shared_ptr<QuotaWinHttpAsyncContext>*>(dwContext);
    if (!holder || !(*holder)) return;
    std::shared_ptr<QuotaWinHttpAsyncContext> ctx = *holder;

    switch (dwInternetStatus) {
    case WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER: {
        if (!lpvStatusInformation || dwStatusInformationLength == 0) {
            ctx->onSsrfBlocked();
            return;
        }
        const std::wstring_view ipWide = calendar::extractConnectedServerIpWide(
            reinterpret_cast<const wchar_t*>(lpvStatusInformation),
            static_cast<size_t>(dwStatusInformationLength));
        const std::string ipUtf8 = wideToUtf8(ipWide);
        ctx->recordConnectedIp(ipUtf8);
        if (ipUtf8.empty() || !ai_quota::isPublicIpAddress(ipUtf8)) {
            ctx->onSsrfBlocked();
        }
        break;
    }
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        ctx->onStageComplete(calendar::AsyncWinHttpStage::SendComplete);
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        ctx->onStageComplete(calendar::AsyncWinHttpStage::HeadersAvailable);
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: {
        DWORD avail = 0;
        if (lpvStatusInformation && dwStatusInformationLength >= sizeof(DWORD)) {
            avail = *reinterpret_cast<const DWORD*>(lpvStatusInformation);
        }
        ctx->onStageComplete(calendar::AsyncWinHttpStage::DataAvailable, static_cast<uint32_t>(avail));
        break;
    }
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        ctx->onStageComplete(calendar::AsyncWinHttpStage::ReadComplete, static_cast<uint32_t>(dwStatusInformationLength));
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
        std::unique_ptr<std::shared_ptr<QuotaWinHttpAsyncContext>> ownedHolder(holder);
        ctx->onHandleClosing();
        break;
    }
    default:
        break;
    }
}

/// 外部 API / 中转站专用安全 HTTPS 请求：
/// 1. 强制 HTTPS + 禁用自动代理与重定向；
/// 2. 建连前预解析 DNS 拦截全部非公网 IP；
/// 3. 建连瞬间通过 WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER 二次核验对端 IP，阻断 DNS Rebinding；
/// 4. 绝不放宽 TLS 证书校验，请求结束后清零 Authorization 头内存。
std::optional<std::string> httpRequestExternalSecure(
    const std::wstring& url,
    const std::wstring& method,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& body,
    int timeoutMs = 2500,
    calendar::CancelGroup* cancelGroup = nullptr) {
    if (cancelGroup && cancelGroup->isCancelled()) return std::nullopt;
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return std::nullopt;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS || uc.dwHostNameLength == 0) return std::nullopt;

    const std::string hostUtf8 = wideToUtf8(std::wstring_view(host, uc.dwHostNameLength));
    if (hostUtf8.empty() || ai_quota::isBlockedRelayHostname(hostUtf8)) return std::nullopt;

    // 预解析 DNS 并验证所有返回 IP 均为公网 IP
    if (!ai_quota::isPublicIpAddress(hostUtf8)) {
        const auto resolvedIps = resolveHostIps(hostUtf8);
        if (!ai_quota::areAllResolvedIpsPublic(resolvedIps)) {
            return std::nullopt;
        }
    }

    UniqueWinHttp hSession(WinHttpOpen(
        L"DotIsle/5.6.4",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        WINHTTP_FLAG_ASYNC));
    if (!hSession) return std::nullopt;
    WinHttpSetTimeouts(hSession.get(), timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    UniqueWinHttp hConnect(WinHttpConnect(hSession.get(), host, uc.nPort, 0));
    if (!hConnect) return std::nullopt;

    HINTERNET rawReq = WinHttpOpenRequest(
        hConnect.get(),
        method.c_str(),
        path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);
    if (!rawReq) return std::nullopt;

    DWORD optDisableRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(rawReq, WINHTTP_OPTION_REDIRECT_POLICY, &optDisableRedirect, sizeof(optDisableRedirect))) {
        WinHttpCloseHandle(rawReq);
        return std::nullopt;
    }

    std::wstring headerBlock;
    WStringZeroGuard headerZeroer{headerBlock};
    for (const auto& [k, v] : headers) {
        if (k.find_first_of(L"\r\n") != std::wstring::npos || v.find_first_of(L"\r\n") != std::wstring::npos) {
            continue;
        }
        headerBlock += k;
        headerBlock += L": ";
        headerBlock += v;
        headerBlock += L"\r\n";
    }

    auto ctx = std::make_shared<QuotaWinHttpAsyncContext>(rawReq, QuotaWinHttpCloseOp{});
    auto* callbackHolder = new std::shared_ptr<QuotaWinHttpAsyncContext>(ctx);
    DWORD_PTR dwCtx = reinterpret_cast<DWORD_PTR>(callbackHolder);
    if (!WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &dwCtx, sizeof(dwCtx))) {
        delete callbackHolder;
        WinHttpCloseHandle(rawReq);
        return std::nullopt;
    }

    const DWORD cbFlags =
        WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
        WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER |
        WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;
    if (WinHttpSetStatusCallback(rawReq, quotaWinHttpAsyncCallback, cbFlags, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        DWORD_PTR zeroCtx = 0;
        WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &zeroCtx, sizeof(zeroCtx));
        delete callbackHolder;
        WinHttpCloseHandle(rawReq);
        return std::nullopt;
    }

    std::string resp;
    QuotaAsyncCloser closer{ctx};
    calendar::CancelGroup::ScopedRegistration cancelReg(cancelGroup, [weakCtx = std::weak_ptr<QuotaWinHttpAsyncContext>(ctx)] {
        if (auto c = weakCtx.lock()) {
            c->onCancelled();
        }
    });
    if (!cancelReg.registered()) return std::nullopt;

    LPVOID bodyPtr = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
    DWORD bodyLen = static_cast<DWORD>(body.size());
    ctx->prepareStage(calendar::AsyncWinHttpStage::SendComplete);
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
    if (!sendStarted) return std::nullopt;
    const auto sendRes = ctx->waitForStage();
    if (!sendRes.completed || sendRes.ssrfBlocked) return std::nullopt;

    ctx->prepareStage(calendar::AsyncWinHttpStage::HeadersAvailable);
    const bool recvStarted = ctx->withHandle([](HINTERNET h) {
        return WinHttpReceiveResponse(h, nullptr) != FALSE;
    });
    if (!recvStarted) return std::nullopt;
    const auto recvRes = ctx->waitForStage();
    if (!recvRes.completed || recvRes.ssrfBlocked) return std::nullopt;

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    const bool statusOk = ctx->withHandle([&](HINTERNET h) {
        return WinHttpQueryHeaders(
            h,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX) != FALSE;
    });
    if (!statusOk || statusCode < 200 || statusCode >= 300) return std::nullopt;

    for (;;) {
        ctx->prepareStage(calendar::AsyncWinHttpStage::DataAvailable);
        const bool availStarted = ctx->withHandle([](HINTERNET h) {
            return WinHttpQueryDataAvailable(h, nullptr) != FALSE;
        });
        if (!availStarted) return std::nullopt;
        const auto availRes = ctx->waitForStage();
        if (!availRes.completed || availRes.ssrfBlocked) return std::nullopt;
        if (availRes.value == 0) break;
        const DWORD toRead = std::min<DWORD>(availRes.value, static_cast<DWORD>(512 * 1024 - std::min<size_t>(resp.size(), 512 * 1024)));
        if (toRead == 0) break;

        const size_t cur = resp.size();
        resp.resize(cur + toRead);
        ctx->prepareStage(calendar::AsyncWinHttpStage::ReadComplete);
        const bool readStarted = ctx->withHandle([&](HINTERNET h) {
            return WinHttpReadData(h, resp.data() + cur, toRead, nullptr) != FALSE;
        });
        if (!readStarted) return std::nullopt;
        const auto readRes = ctx->waitForStage();
        if (!readRes.completed || readRes.ssrfBlocked) return std::nullopt;
        if (readRes.value == 0) {
            resp.resize(cur);
            break;
        }
        resp.resize(cur + readRes.value);
        if (resp.size() >= 512 * 1024) break;
    }
    return resp;
}

void CALLBACK localDaemonWinHttpAsyncCallback(
    HINTERNET /*hInternet*/,
    DWORD_PTR dwContext,
    DWORD dwInternetStatus,
    LPVOID lpvStatusInformation,
    DWORD dwStatusInformationLength) {
    if (dwContext == 0) return;
    auto* holder = reinterpret_cast<std::shared_ptr<QuotaWinHttpAsyncContext>*>(dwContext);
    if (!holder || !(*holder)) return;
    std::shared_ptr<QuotaWinHttpAsyncContext> ctx = *holder;

    switch (dwInternetStatus) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        ctx->onStageComplete(calendar::AsyncWinHttpStage::SendComplete);
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        ctx->onStageComplete(calendar::AsyncWinHttpStage::HeadersAvailable);
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: {
        DWORD avail = 0;
        if (lpvStatusInformation && dwStatusInformationLength >= sizeof(DWORD)) {
            avail = *reinterpret_cast<const DWORD*>(lpvStatusInformation);
        }
        ctx->onStageComplete(calendar::AsyncWinHttpStage::DataAvailable, static_cast<uint32_t>(avail));
        break;
    }
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        ctx->onStageComplete(calendar::AsyncWinHttpStage::ReadComplete, static_cast<uint32_t>(dwStatusInformationLength));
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
        std::unique_ptr<std::shared_ptr<QuotaWinHttpAsyncContext>> ownedHolder(holder);
        ctx->onHandleClosing();
        break;
    }
    default:
        break;
    }
}

/// 仅限本机 Antigravity 守护进程（127.0.0.1）使用的可取消异步本地 WinHTTP 请求。
std::optional<std::string> httpRequestLocalDaemon(
    const std::wstring& url,
    const std::wstring& method,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& body,
    bool ignoreSelfSigned = true,
    int timeoutMs = 1200,
    calendar::CancelGroup* cancelGroup = nullptr) {
    if (cancelGroup && cancelGroup->isCancelled()) return std::nullopt;
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return std::nullopt;
    if (std::wstring_view(host, uc.dwHostNameLength) != L"127.0.0.1") return std::nullopt;

    UniqueWinHttp hSession(WinHttpOpen(L"DotIsle/5.6.4", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!hSession) return std::nullopt;
    WinHttpSetTimeouts(hSession.get(), timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    UniqueWinHttp hConnect(WinHttpConnect(hSession.get(), host, uc.nPort, 0));
    if (!hConnect) return std::nullopt;

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET rawReq = WinHttpOpenRequest(hConnect.get(), method.c_str(), path, nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!rawReq) return std::nullopt;

    DWORD optDisableRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(rawReq, WINHTTP_OPTION_REDIRECT_POLICY, &optDisableRedirect, sizeof(optDisableRedirect));
    if (ignoreSelfSigned && uc.nScheme == INTERNET_SCHEME_HTTPS) {
        DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                         SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
        WinHttpSetOption(rawReq, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
    }

    std::wstring headerBlock;
    WStringZeroGuard headerZeroer{headerBlock};
    for (const auto& [k, v] : headers) {
        if (k.find_first_of(L"\r\n") != std::wstring::npos || v.find_first_of(L"\r\n") != std::wstring::npos) {
            continue;
        }
        headerBlock += k;
        headerBlock += L": ";
        headerBlock += v;
        headerBlock += L"\r\n";
    }

    auto ctx = std::make_shared<QuotaWinHttpAsyncContext>(rawReq, QuotaWinHttpCloseOp{});
    auto* callbackHolder = new std::shared_ptr<QuotaWinHttpAsyncContext>(ctx);
    DWORD_PTR dwCtx = reinterpret_cast<DWORD_PTR>(callbackHolder);
    if (!WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &dwCtx, sizeof(dwCtx))) {
        delete callbackHolder;
        WinHttpCloseHandle(rawReq);
        return std::nullopt;
    }

    const DWORD cbFlags = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;
    if (WinHttpSetStatusCallback(rawReq, localDaemonWinHttpAsyncCallback, cbFlags, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        DWORD_PTR zeroCtx = 0;
        WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &zeroCtx, sizeof(zeroCtx));
        delete callbackHolder;
        WinHttpCloseHandle(rawReq);
        return std::nullopt;
    }

    std::string resp;
    QuotaAsyncCloser closer{ctx};
    calendar::CancelGroup::ScopedRegistration cancelReg(cancelGroup, [weakCtx = std::weak_ptr<QuotaWinHttpAsyncContext>(ctx)] {
        if (auto c = weakCtx.lock()) {
            c->onCancelled();
        }
    });
    if (!cancelReg.registered()) return std::nullopt;

    LPVOID bodyPtr = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
    DWORD bodyLen = static_cast<DWORD>(body.size());
    ctx->prepareStage(calendar::AsyncWinHttpStage::SendComplete);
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
    if (!sendStarted || !ctx->waitForStage().completed) return std::nullopt;

    ctx->prepareStage(calendar::AsyncWinHttpStage::HeadersAvailable);
    const bool recvStarted = ctx->withHandle([](HINTERNET h) {
        return WinHttpReceiveResponse(h, nullptr) != FALSE;
    });
    if (!recvStarted || !ctx->waitForStage().completed) return std::nullopt;

    DWORD statusCode = 0, statusSize = sizeof(statusCode);
    const bool statusOk = ctx->withHandle([&](HINTERNET h) {
        return WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                   WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) != FALSE;
    });
    if (!statusOk || statusCode < 200 || statusCode >= 300) return std::nullopt;

    for (;;) {
        ctx->prepareStage(calendar::AsyncWinHttpStage::DataAvailable);
        const bool availStarted = ctx->withHandle([](HINTERNET h) {
            return WinHttpQueryDataAvailable(h, nullptr) != FALSE;
        });
        if (!availStarted) return std::nullopt;
        const auto availRes = ctx->waitForStage();
        if (!availRes.completed) return std::nullopt;
        if (availRes.value == 0) break;
        const DWORD toRead = std::min<DWORD>(availRes.value, static_cast<DWORD>(512 * 1024 - std::min<size_t>(resp.size(), 512 * 1024)));
        if (toRead == 0) break;

        const size_t cur = resp.size();
        resp.resize(cur + toRead);
        ctx->prepareStage(calendar::AsyncWinHttpStage::ReadComplete);
        const bool readStarted = ctx->withHandle([&](HINTERNET h) {
            return WinHttpReadData(h, resp.data() + cur, toRead, nullptr) != FALSE;
        });
        if (!readStarted) return std::nullopt;
        const auto readRes = ctx->waitForStage();
        if (!readRes.completed) return std::nullopt;
        if (readRes.value == 0) {
            resp.resize(cur);
            break;
        }
        resp.resize(cur + readRes.value);
        if (resp.size() >= 512 * 1024) break;
    }
    return resp;
}

// ---------- DPAPI 凭证解密（对照 ai_quota_sources.rs） ----------

struct DecryptedCred {
    std::wstring provider;
    std::wstring site;
    std::wstring token;
};

std::optional<DecryptedCred> readDpapiCredential(const std::filesystem::path& dataDir,
                                                 const std::wstring& id,
                                                 const std::wstring& expectedProvider,
                                                 const std::wstring& expectedSite) {
    std::filesystem::path p;
    if (!ai_quota::resolveSafeQuotaDpapiPath(dataDir, id, p)) return std::nullopt;
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(p, ec);
    if (ec || st.type() != std::filesystem::file_type::regular) return std::nullopt;
    auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz == 0 || sz > 48 * 1024) return std::nullopt;
    std::ifstream f(p, std::ios::binary);
    std::vector<uint8_t> enc(static_cast<size_t>(sz));
    if (!f.read(reinterpret_cast<char*>(enc.data()), static_cast<std::streamsize>(sz))) return std::nullopt;

    DATA_BLOB inBlob{static_cast<DWORD>(enc.size()), enc.data()};
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return std::nullopt;
    }
    std::string plain(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);

    JsonObject obj{nullptr};
    StringZeroGuard plainZeroer{plain};
    if (!JsonObject::TryParse(utf8ToWide(plain), obj) || !obj) return std::nullopt;
    DecryptedCred c{jsonStr(obj, L"provider"), jsonStr(obj, L"site"), jsonStr(obj, L"token")};
    if (c.provider != expectedProvider || c.site != expectedSite || c.token.empty()) {
        secureZeroWString(c.token);
        return std::nullopt;
    }
    return c;
}

/// 使用 Windows DPAPI 加密落盘凭据（绝不回退明文保存）。
bool writeDpapiCredential(const std::filesystem::path& dataDir,
                          const std::wstring& id,
                          const std::wstring& provider,
                          const std::wstring& site,
                          const std::wstring& token) {
    if (token.empty() || token.size() > 8192) return false;
    std::filesystem::path safePath;
    if (!ai_quota::resolveSafeQuotaDpapiPath(dataDir, id, safePath)) return false;

    std::error_code ec;
    std::filesystem::create_directories(safePath.parent_path(), ec);
    if (ec) return false;

    JsonObject obj;
    obj.SetNamedValue(L"provider", JsonValue::CreateStringValue(provider));
    obj.SetNamedValue(L"site", JsonValue::CreateStringValue(site));
    obj.SetNamedValue(L"token", JsonValue::CreateStringValue(token));
    std::string plain = wideToUtf8(std::wstring_view(obj.Stringify().c_str()));
    StringZeroGuard plainZeroer{plain};
    if (plain.empty()) return false;

    DATA_BLOB inBlob{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(plain.data())};
    DATA_BLOB outBlob{};
    if (!CryptProtectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }

    auto tmpPath = safePath;
    tmpPath += L".tmp";
    bool wrote = false;
    {
        std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
        if (f) {
            f.write(reinterpret_cast<const char*>(outBlob.pbData), static_cast<std::streamsize>(outBlob.cbData));
            f.flush();
            wrote = static_cast<bool>(f);
        }
    }
    LocalFree(outBlob.pbData);
    if (!wrote) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    ec.clear();
    std::filesystem::rename(tmpPath, safePath, ec);
    if (ec) {
        std::filesystem::remove(safePath, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, safePath, ec);
    }
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    return true;
}

// ---------- 1. Codex 本机日志 + app-server 读取 ----------

struct LocalReading {
    std::wstring id, provider, name, status, plan;
    double fiveHour = -1.0, weekly = -1.0;
    int64_t sampledAt = 0;
    struct M { std::wstring label, value; int64_t resetAt = 0; uint64_t window = 0; double remaining = -1.0; };
    std::vector<M> metrics;
};

std::optional<LocalReading> parseCodexLimits(const JsonObject& limits, int64_t at, int64_t nowSec) {
    if (!limits) return std::nullopt;
    auto lid = jsonStr(limits, L"limit_id");
    if (!lid.empty() && lid != L"codex") return std::nullopt;
    LocalReading r;
    r.id = L"codex-local";
    r.provider = L"codex";
    r.name = L"Codex";
    r.sampledAt = at;
    r.status = L"暂无额度记录";

    for (auto key : {L"primary", L"secondary"}) {
        auto wVal = limits.TryLookup(key);
        if (!wVal || wVal.ValueType() != JsonValueType::Object) continue;
        auto w = wVal.GetObject();
        auto used = jsonNum(w, L"used_percent");
        if (!used) used = jsonNum(w, L"usedPercent");
        auto mins = jsonNum(w, L"window_minutes");
        if (!mins) mins = jsonNum(w, L"windowDurationMins");
        int64_t resetAt = 0;
        if (auto rv = w.TryLookup(L"resets_at"); rv) {
            if (auto ts = parseStampSec(rv)) resetAt = *ts;
        } else if (auto rv2 = w.TryLookup(L"resetsAt"); rv2) {
            if (auto ts = parseStampSec(rv2)) resetAt = *ts;
        } else if (auto ra = jsonNum(w, L"reset_after_seconds"); ra && *ra >= 0 && *ra < 31536000) {
            resetAt = at + static_cast<int64_t>(*ra);
        }
        if (resetAt > 0 && resetAt <= nowSec) continue;
        if (used && mins && *mins > 0) {
            double left = 100.0 - std::clamp(*used, 0.0, 100.0);
            uint64_t wm = static_cast<uint64_t>(*mins);
            std::wstring label = (wm == 300) ? L"5 小时" : (wm == 10080 ? L"每周" : (std::to_wstring(wm) + L" 分钟"));
            r.metrics.push_back({label, formatPercentLeft(left), resetAt, wm, left});
            if (wm == 300 && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
            if (wm == 10080 && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
        }
    }
    if (!r.metrics.empty()) r.status = L"本机记录";
    return r;
}

std::optional<LocalReading> readCodexAppServer(std::stop_token stop, int64_t nowSec) {
    std::filesystem::path exe;
    auto localApp = envVar(L"LOCALAPPDATA");
    if (!localApp.empty()) {
        std::error_code ec;
        auto root = std::filesystem::path(localApp) / L"OpenAI" / L"Codex" / L"bin";
        std::filesystem::file_time_type bestTime{};
        if (std::filesystem::is_directory(root, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
                auto p = entry.path() / L"codex.exe";
                if (std::filesystem::is_regular_file(p, ec)) {
                    auto wt = std::filesystem::last_write_time(p, ec);
                    if (!ec && (exe.empty() || wt > bestTime)) { bestTime = wt; exe = p; }
                }
            }
        }
    }
    if (exe.empty()) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, L"codex.exe", nullptr, MAX_PATH, found, nullptr) > 0) exe = found;
    }
    if (exe.empty() || stop.stop_requested()) return std::nullopt;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    UniqueHandle inR, inW, outR, outW, readEvent, cancelEvent;
    if (!CreatePipe(inR.put(), inW.put(), &sa, 0)) return std::nullopt;
    SetHandleInformation(inW.get(), HANDLE_FLAG_INHERIT, 0);

    readEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    cancelEvent.reset(CreateEventW(nullptr, TRUE, stop.stop_requested() ? TRUE : FALSE, nullptr));
    if (!readEvent || !cancelEvent) return std::nullopt;

    // 使用 128-bit 加密安全随机后缀构造高熵命名管道名，杜绝同机低权限进程确定性抢注（fail-closed）。
    std::array<std::uint8_t, codex_pipe::kMinCodexPipeRandomBytes> rndBytes{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(
            nullptr, rndBytes.data(), static_cast<ULONG>(rndBytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        OutputDebugStringW(L"[DotIsle][Security] BCryptGenRandom 生成 Codex 管道随机后缀失败，中止创建\n");
        return std::nullopt;
    }
    const std::uint32_t selfPid = static_cast<std::uint32_t>(GetCurrentProcessId());
    const auto pipeNameOpt = codex_pipe::makeCodexPipeName(selfPid, rndBytes);
    if (!pipeNameOpt) {
        OutputDebugStringW(L"[DotIsle][Security] Codex 命名管道随机名熵值/格式校验失败，中止创建\n");
        return std::nullopt;
    }
    const std::wstring& pipeName = *pipeNameOpt;

    // 复用受保护当前用户 DACL（fail-closed，严禁降级为 nullptr 默认安全描述符），并阻断远端 SMB 与二次抢注。
    std::wstring sdErr;
    auto pipeSd = pipe_security::PipeSecurityDescriptor::createForCurrentUser(&sdErr);
    if (!pipeSd || !pipeSd->attributes()) {
        const std::wstring logMsg = L"[DotIsle][Security] Codex 命名管道安全描述符创建失败: " + sdErr + L"\n";
        OutputDebugStringW(logMsg.c_str());
        return std::nullopt;
    }

    // 使用重叠命名管道作为子进程 stdout，配合 WaitForMultipleObjects 彻底消除 PeekNamedPipe + Sleep(30) 忙等轮询。
    outR.reset(CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 65536, 0, pipeSd->attributes()));
    if (!outR) return std::nullopt;

    OVERLAPPED connectOv{};
    connectOv.hEvent = readEvent.get();
    bool connectPending = false;
    if (!ConnectNamedPipe(outR.get(), &connectOv)) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            connectPending = true;
        } else if (err != ERROR_PIPE_CONNECTED) {
            return std::nullopt;
        }
    }

    outW.reset(CreateFileW(
        pipeName.c_str(),
        GENERIC_WRITE,
        0,
        &sa,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!outW) {
        if (connectPending) {
            CancelIoEx(outR.get(), &connectOv);
            DWORD dummy = 0;
            GetOverlappedResult(outR.get(), &connectOv, &dummy, TRUE);
        }
        return std::nullopt;
    }
    if (connectPending) {
        DWORD dummy = 0;
        if (!GetOverlappedResult(outR.get(), &connectOv, &dummy, TRUE)) {
            return std::nullopt;
        }
    }

    // 连接后强制校验客户端 PID 与同用户/同会话/完整性身份，不匹配则立即断开并拒绝拉起子进程或读取响应。
    ULONG clientPid = 0;
    std::wstring verifyReason;
    const bool gotClientPid = GetNamedPipeClientProcessId(outR.get(), &clientPid) != FALSE;
    const bool sessionIdentityOk =
        gotClientPid && pipe_security::verifyConnectedPipeClient(outR.get(), &verifyReason);
    if (!gotClientPid ||
        !codex_pipe::isAuthorizedCodexPipePeer(
            static_cast<std::uint32_t>(clientPid), selfPid, 0, sessionIdentityOk)) {
        const std::wstring logMsg = L"[DotIsle][Security] 拒绝未授权的 Codex 命名管道客户端: " +
            (verifyReason.empty() ? L"客户端 PID 不匹配" : verifyReason) + L"\n";
        OutputDebugStringW(logMsg.c_str());
        DisconnectNamedPipe(outR.get());
        return std::nullopt;
    }
    ResetEvent(readEvent.get());

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inR.get();
    si.hStdOutput = outW.get();
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\" app-server --listen stdio://";
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    inR.reset();
    outW.reset();
    if (!ok) return std::nullopt;
    UniqueHandle proc(pi.hProcess);
    UniqueHandle thread(pi.hThread);
    thread.reset();

    // 子进程拉起后二次复核管道对端 PID（必须为移交继承句柄的本进程或刚拉起的 Codex 子进程），不匹配则立即断开并中止。
    ULONG postSpawnClientPid = 0;
    if (!GetNamedPipeClientProcessId(outR.get(), &postSpawnClientPid) ||
        !codex_pipe::isAuthorizedCodexPipePeer(
            static_cast<std::uint32_t>(postSpawnClientPid),
            selfPid,
            static_cast<std::uint32_t>(pi.dwProcessId),
            true)) {
        OutputDebugStringW(L"[DotIsle][Security] Codex 子进程启动后管道对端 PID 复核失败，立即断开并拒绝读取响应\n");
        DisconnectNamedPipe(outR.get());
        inW.reset();
        outR.reset();
        TerminateProcess(proc.get(), 0);
        WaitForSingleObject(proc.get(), 300);
        return std::nullopt;
    }

    // 取消回调声明在 cancelEvent 之后，确保析构先解绑回调再关闭事件句柄
    std::stop_callback stopCb(stop, [&] { SetEvent(cancelEvent.get()); });

    auto writeLine = [&](std::string_view s) {
        std::string buf(s);
        buf.push_back('\n');
        DWORD w = 0;
        return WriteFile(inW.get(), buf.data(), static_cast<DWORD>(buf.size()), &w, nullptr) && w == buf.size();
    };

    std::optional<LocalReading> result;
    codex_pipe::CodexPipeStateMachine sm;
    auto processAvailableLines = [&]() -> bool {
        while (auto line = sm.takeLine()) {
            JsonObject reply{nullptr};
            if (!JsonObject::TryParse(utf8ToWide(*line), reply) || !reply) continue;
            auto id = jsonNum(reply, L"id");
            if (id && static_cast<int>(*id) == 1) {
                if (!writeLine(R"({"method":"initialized"})") ||
                    !writeLine(R"({"id":2,"method":"account/rateLimits/read"})")) {
                    sm.markError();
                    return true;
                }
            } else if (id && static_cast<int>(*id) == 2) {
                auto resVal = reply.TryLookup(L"result");
                if (resVal && resVal.ValueType() == JsonValueType::Object) {
                    auto rlVal = resVal.GetObject().TryLookup(L"rateLimits");
                    if (rlVal && rlVal.ValueType() == JsonValueType::Object) {
                        result = parseCodexLimits(rlVal.GetObject(), nowSec, nowSec);
                    }
                }
                sm.markCompleted();
                return true;
            }
        }
        return false;
    };

    if (writeLine(R"({"id":1,"method":"initialize","params":{"clientInfo":{"name":"dotisle","version":"5.6.4"}}})")) {
        char chunk[4096];
        const ULONGLONG deadline = GetTickCount64() + codex_pipe::kDefaultCodexTimeoutMs;
        for (;;) {
            const DWORD remMs = codex_pipe::computeRemainingTimeoutMs(GetTickCount64(), deadline);
            if (sm.beginReadStep(stop.stop_requested(), remMs) != codex_pipe::PipeAction::IssueRead) {
                break;
            }

            ResetEvent(readEvent.get());
            OVERLAPPED ov{};
            ov.hEvent = readEvent.get();
            DWORD got = 0;
            if (ReadFile(outR.get(), chunk, sizeof(chunk), &got, &ov)) {
                const auto nextAct = sm.onReadCompleted(std::string_view(chunk, got), got == 0);
                if (processAvailableLines() || nextAct != codex_pipe::PipeAction::IssueRead) {
                    break;
                }
                continue;
            }

            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                sm.onReadPending();
                HANDLE waits[3] = {readEvent.get(), cancelEvent.get(), proc.get()};
                const DWORD w = WaitForMultipleObjects(3, waits, FALSE, remMs);
                codex_pipe::WaitEvent waitEv = codex_pipe::WaitEvent::WaitFailed;
                if (w == WAIT_OBJECT_0) {
                    waitEv = codex_pipe::WaitEvent::ReadSignaled;
                } else if (w == WAIT_OBJECT_0 + 1) {
                    waitEv = codex_pipe::WaitEvent::CancelSignaled;
                } else if (w == WAIT_OBJECT_0 + 2) {
                    waitEv = codex_pipe::WaitEvent::ProcessSignaled;
                } else if (w == WAIT_TIMEOUT) {
                    waitEv = codex_pipe::WaitEvent::Timeout;
                }

                const auto waitAct = sm.onWaitResult(waitEv);
                if (waitAct == codex_pipe::PipeAction::CompleteRead) {
                    DWORD asyncGot = 0;
                    const BOOL resOk = GetOverlappedResult(outR.get(), &ov, &asyncGot, FALSE);
                    const DWORD asyncErr = resOk ? ERROR_SUCCESS : GetLastError();
                    const bool eof = (!resOk && (asyncErr == ERROR_BROKEN_PIPE || asyncErr == ERROR_HANDLE_EOF)) ||
                        (resOk && asyncGot == 0);
                    if (!resOk && !eof) {
                        sm.markError();
                        break;
                    }
                    const auto nextAct = sm.onReadCompleted(
                        resOk ? std::string_view(chunk, asyncGot) : std::string_view{}, eof);
                    if (processAvailableLines() || nextAct != codex_pipe::PipeAction::IssueRead) {
                        break;
                    }
                } else {
                    CancelIoEx(outR.get(), &ov);
                    DWORD drained = 0;
                    const BOOL drainOk = GetOverlappedResult(outR.get(), &ov, &drained, TRUE);
                    sm.onPendingCancelled(
                        (drainOk && drained > 0) ? std::string_view(chunk, drained) : std::string_view{});
                    if (waitEv == codex_pipe::WaitEvent::ProcessSignaled) {
                        processAvailableLines();
                    }
                    break;
                }
            } else if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) {
                sm.onReadCompleted({}, true);
                processAvailableLines();
                break;
            } else {
                sm.markError();
                break;
            }
        }
    }

    inW.reset();
    outR.reset();
    if (WaitForSingleObject(proc.get(), stop.stop_requested() ? 50 : 150) == WAIT_TIMEOUT) {
        TerminateProcess(proc.get(), 0);
        WaitForSingleObject(proc.get(), 300);
    }
    return result;
}

LocalReading sampleCodex(std::stop_token stop, int64_t nowSec) {
    std::filesystem::path home = envVar(L"CODEX_HOME");
    if (home.empty()) {
        auto up = envVar(L"USERPROFILE");
        if (!up.empty()) home = std::filesystem::path(up) / L".codex";
    }
    std::optional<LocalReading> best;
    if (!home.empty()) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        std::error_code ec;
        for (int dayOffset = -2; dayOffset <= 1; ++dayOffset) {
            time_t t = static_cast<time_t>(nowSec + dayOffset * 86400);
            std::tm lt{};
            localtime_s(&lt, &t);
            wchar_t sub[64]{};
            std::swprintf(sub, ARRAYSIZE(sub), L"%04d\\%02d\\%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
            auto dir = home / L"sessions" / sub;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            int cnt = 0;
            for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                if (++cnt > 1024) break;
                auto fn = e.path().filename().wstring();
                if (fn.starts_with(L"rollout-") && fn.ends_with(L".jsonl") && e.is_regular_file(ec)) {
                    auto wt = e.last_write_time(ec);
                    if (!ec) files.emplace_back(wt, e.path());
                }
            }
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < files.size() && i < 24 && !stop.stop_requested(); ++i) {
            std::ifstream f(files[i].second, std::ios::binary | std::ios::ate);
            if (!f) continue;
            auto sz = f.tellg();
            if (sz <= 0) continue;
            uint64_t start = (static_cast<uint64_t>(sz) > kMaxReadBytes) ? (static_cast<uint64_t>(sz) - kMaxReadBytes) : 0;
            size_t toRead = static_cast<size_t>(static_cast<uint64_t>(sz) - start);
            f.seekg(static_cast<std::streamoff>(start));
            std::string buf(toRead, '\0');
            if (!f.read(buf.data(), static_cast<std::streamsize>(toRead))) continue;
            size_t pos = (start != 0) ? (buf.find('\n') + 1) : 0;
            while (pos < buf.size() && pos != std::string::npos) {
                auto nl = buf.find('\n', pos);
                std::string_view line = (nl == std::string::npos) ? std::string_view(buf).substr(pos) : std::string_view(buf).substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? buf.size() : nl + 1;
                if (line.find("rate_limits") == std::string_view::npos) continue;
                JsonObject ev{nullptr};
                if (!JsonObject::TryParse(utf8ToWide(line), ev) || !ev) continue;
                if (jsonStr(ev, L"type") != L"event_msg") continue;
                auto pVal = ev.TryLookup(L"payload");
                if (!pVal || pVal.ValueType() != JsonValueType::Object) continue;
                auto p = pVal.GetObject();
                if (jsonStr(p, L"type") != L"token_count") continue;
                auto ts = parseStampSec(ev.TryLookup(L"timestamp"));
                if (!ts || *ts < nowSec - kFreshSeconds || *ts > nowSec + 300) continue;
                auto rlVal = p.TryLookup(L"rate_limits");
                if (!rlVal || rlVal.ValueType() != JsonValueType::Object) continue;
                if (auto rec = parseCodexLimits(rlVal.GetObject(), *ts, nowSec)) {
                    if (!best || rec->sampledAt > best->sampledAt) best = std::move(*rec);
                }
            }
        }
    }
    if (!best || best->metrics.empty()) {
        if (auto rpc = readCodexAppServer(stop, nowSec); rpc && !rpc->metrics.empty()) {
            best = std::move(*rpc);
        }
    }
    if (best) return *best;
    return LocalReading{L"codex-local", L"codex", L"Codex", L"暂无额度记录", L"", -1.0, -1.0, nowSec, {}};
}

// ---------- 2. Claude 本机历史读取 ----------

LocalReading sampleClaude(int64_t nowSec) {
    std::vector<std::filesystem::path> dirs;
    if (auto ap = envVar(L"APPDATA"); !ap.empty()) dirs.push_back(std::filesystem::path(ap) / L"Claude");
    if (auto lp = envVar(L"LOCALAPPDATA"); !lp.empty()) {
        std::error_code ec;
        auto cd = std::filesystem::path(lp) / L"Claude-Data";
        if (std::filesystem::is_directory(cd, ec)) {
            for (const auto& e : std::filesystem::directory_iterator(cd, ec)) {
                if (e.is_directory(ec) && std::filesystem::is_regular_file(e.path() / L"config.json", ec)) dirs.push_back(e.path());
            }
        }
        auto pkgs = std::filesystem::path(lp) / L"Packages";
        if (std::filesystem::is_directory(pkgs, ec)) {
            for (const auto& e : std::filesystem::directory_iterator(pkgs, ec)) {
                auto fn = e.path().filename().wstring();
                if (fn.starts_with(L"Claude_") || fn.starts_with(L"AnthropicPBC.Claude_")) {
                    dirs.push_back(e.path() / L"LocalCache" / L"Roaming" / L"Claude");
                }
            }
        }
    }
    std::optional<LocalReading> best;
    std::error_code ec;
    for (const auto& dir : dirs) {
        auto p = dir / L"plan-usage-history.json";
        if (!std::filesystem::is_regular_file(p, ec)) continue;
        auto sz = std::filesystem::file_size(p, ec);
        if (ec || sz == 0 || sz > kMaxReadBytes) continue;
        std::ifstream f(p, std::ios::binary);
        std::string raw(static_cast<size_t>(sz), '\0');
        if (!f.read(raw.data(), static_cast<std::streamsize>(sz))) continue;
        JsonObject doc{nullptr};
        if (!JsonObject::TryParse(utf8ToWide(raw), doc) || !doc) continue;
        auto arrVal = doc.TryLookup(L"samples");
        if (!arrVal || arrVal.ValueType() != JsonValueType::Array) continue;
        for (const auto& itemVal : arrVal.GetArray()) {
            if (itemVal.ValueType() != JsonValueType::Object) continue;
            auto item = itemVal.GetObject();
            auto at = parseStampSec(item.TryLookup(L"t"));
            if (!at || nowSec - *at > 1800 || *at > nowSec + 300) continue;
            auto uVal = item.TryLookup(L"u");
            if (!uVal || uVal.ValueType() != JsonValueType::Object) continue;
            auto u = uVal.GetObject();
            auto fh = jsonNum(u, L"fh");
            auto sd = jsonNum(u, L"sd");
            if (!fh && !sd) continue;
            LocalReading r{L"claude-local", L"claude", L"Claude", L"本机记录", L"", -1.0, -1.0, *at, {}};
            if (fh) {
                double left = 100.0 - std::clamp(*fh, 0.0, 100.0);
                r.fiveHour = left;
                r.metrics.push_back({L"5 小时", formatPercentLeft(left), 0, 300, left});
            }
            if (sd) {
                double left = 100.0 - std::clamp(*sd, 0.0, 100.0);
                r.weekly = left;
                r.metrics.push_back({L"每周", formatPercentLeft(left), 0, 10080, left});
            }
            if (!best || r.sampledAt > best->sampledAt) best = std::move(r);
        }
    }
    if (best) return *best;
    return LocalReading{L"claude-local", L"claude", L"Claude", L"暂无额度记录", L"", -1.0, -1.0, nowSec, {}};
}

// ---------- 3. Antigravity 本机守护进程 + agy CLI 额度读取 ----------

bool isProcessAlive(DWORD pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

bool parseAntigravityJson(const JsonObject& root, LocalReading& r) {
    // 优先解析新版 groups / buckets 结构（对应 ai_quota_antigravity.rs）
    JsonArray groupsArr{nullptr};
    if (auto rv = root.TryLookup(L"response"); rv && rv.ValueType() == JsonValueType::Object) {
        if (auto gv = rv.GetObject().TryLookup(L"groups"); gv && gv.ValueType() == JsonValueType::Array) groupsArr = gv.GetArray();
    }
    if (!groupsArr) {
        if (auto gv = root.TryLookup(L"groups"); gv && gv.ValueType() == JsonValueType::Array) groupsArr = gv.GetArray();
    }
    if (!groupsArr) {
        if (auto cv = root.TryLookup(L"command"); cv && cv.ValueType() == JsonValueType::Object) {
            if (auto dv = cv.GetObject().TryLookup(L"data"); dv && dv.ValueType() == JsonValueType::Object) {
                if (auto gv = dv.GetObject().TryLookup(L"groups"); gv && gv.ValueType() == JsonValueType::Array) groupsArr = gv.GetArray();
            }
        }
    }
    if (groupsArr) {
        for (const auto& gv : groupsArr) {
            if (gv.ValueType() != JsonValueType::Object) continue;
            auto grp = gv.GetObject();
            auto gName = jsonStr(grp, L"displayName");
            if (gName.empty()) gName = jsonStr(grp, L"name");
            auto bv = grp.TryLookup(L"buckets");
            if (!bv || bv.ValueType() != JsonValueType::Array) continue;
            for (const auto& itemV : bv.GetArray()) {
                if (itemV.ValueType() != JsonValueType::Object) continue;
                auto bk = itemV.GetObject();
                if (bk.GetNamedBoolean(L"disabled", false)) continue;
                auto frac = jsonNum(bk, L"remainingFraction");
                if (!frac) frac = jsonNum(bk, L"remaining_fraction");
                if (!frac || *frac < 0.0 || *frac > 1.0) continue;
                double left = (*frac) * 100.0;
                auto bid = jsonStr(bk, L"bucketId");
                if (bid.empty()) bid = jsonStr(bk, L"id");
                auto win = jsonStr(bk, L"window");
                uint64_t wm = 0;
                std::wstring period = jsonStr(bk, L"displayName");
                if (win == L"5h" || bid.ends_with(L"-5h")) { period = L"5 小时"; wm = 300; }
                else if (win == L"weekly" || win == L"7d" || bid.ends_with(L"-weekly")) { period = L"每周"; wm = 10080; }
                else if (win == L"daily" || win == L"1d" || bid.ends_with(L"-daily")) { period = L"每日"; wm = 1440; }
                if (period.empty()) period = bid.empty() ? L"额度" : bid;
                std::wstring label = gName.empty() ? period : (gName + L" · " + period);
                int64_t reset = 0;
                if (auto ts = parseStampSec(bk.TryLookup(L"resetTime"))) reset = *ts;
                else if (auto ts2 = parseStampSec(bk.TryLookup(L"reset_time"))) reset = *ts2;
                r.metrics.push_back({label, formatPercentLeft(left), reset, wm, left});
                if (wm == 300 && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
                if (wm == 10080 && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
            }
        }
    }
    if (r.metrics.empty()) {
        auto usVal = root.TryLookup(L"userStatus");
        if (usVal && usVal.ValueType() == JsonValueType::Object) {
            auto cmVal = usVal.GetObject().TryLookup(L"cascadeModelConfigData");
            if (cmVal && cmVal.ValueType() == JsonValueType::Object) {
                auto arrVal = cmVal.GetObject().TryLookup(L"clientModelConfigs");
                if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
                    for (const auto& mv : arrVal.GetArray()) {
                        if (mv.ValueType() != JsonValueType::Object) continue;
                        auto m = mv.GetObject();
                        auto label = jsonStr(m, L"label");
                        auto qiVal = m.TryLookup(L"quotaInfo");
                        if (label.empty() || !qiVal || qiVal.ValueType() != JsonValueType::Object) continue;
                        auto frac = jsonNum(qiVal.GetObject(), L"remainingFraction");
                        if (!frac || *frac < 0.0 || *frac > 1.0) continue;
                        double left = (*frac) * 100.0;
                        int64_t reset = 0;
                        if (auto ts = parseStampSec(qiVal.GetObject().TryLookup(L"resetTime"))) reset = *ts;
                        r.metrics.push_back({label, formatPercentLeft(left), reset, 0, left});
                        if (r.fiveHour < 0.0 || left < r.fiveHour) r.fiveHour = left;
                    }
                }
            }
        }
    }
    return !r.metrics.empty();
}

std::optional<LocalReading> readAntigravityCli(int64_t nowSec) {
    std::filesystem::path exe;
    if (auto lp = envVar(L"LOCALAPPDATA"); !lp.empty()) {
        auto cand = std::filesystem::path(lp) / L"agy" / L"bin" / L"agy.exe";
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec)) exe = cand;
    }
    if (exe.empty()) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, L"agy.exe", nullptr, MAX_PATH, found, nullptr) > 0) exe = found;
    }
    if (exe.empty()) return std::nullopt;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    UniqueHandle outR, outW;
    if (!CreatePipe(outR.put(), outW.put(), &sa, 0)) return std::nullopt;
    SetHandleInformation(outR.get(), HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = outW.get();
    si.hStdError = outW.get();
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\" usage --json";
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    outW.reset();
    if (!ok) return std::nullopt;
    UniqueHandle proc(pi.hProcess);
    UniqueHandle thread(pi.hThread);
    thread.reset();

    std::string out;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        DWORD avail = 0;
        if (!PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail == 0) {
            if (WaitForSingleObject(proc.get(), 40) == WAIT_OBJECT_0) {
                while (PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    char chunk[4096]; DWORD got = 0;
                    if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
                    out.append(chunk, got);
                }
                break;
            }
            continue;
        }
        char chunk[4096]; DWORD got = 0;
        if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
        out.append(chunk, got);
        if (out.size() > 512 * 1024) break;
    }
    outR.reset();
    if (WaitForSingleObject(proc.get(), 100) != WAIT_OBJECT_0) TerminateProcess(proc.get(), 0);

    auto start = out.find('{');
    if (start == std::string::npos) return std::nullopt;
    JsonObject root{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(out.substr(start)), root) || !root) return std::nullopt;
    LocalReading r{L"antigravity-local", L"antigravity", L"Antigravity", L"已连接", L"Antigravity CLI", -1.0, -1.0, nowSec, {}};
    if (parseAntigravityJson(root, r)) return r;
    return std::nullopt;
}

LocalReading sampleAntigravity(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    LocalReading blank{L"antigravity-local", L"antigravity", L"Antigravity", L"等待 Antigravity 启动", L"", -1.0, -1.0, nowSec, {}};
    if (cancelGroup && cancelGroup->isCancelled()) return blank;
    auto up = envVar(L"USERPROFILE");
    if (!up.empty()) {
        std::error_code ec;
        auto daemonDir = std::filesystem::path(up) / L".gemini" / L"antigravity" / L"daemon";
        if (std::filesystem::is_directory(daemonDir, ec)) {
            // 按最后修改时间从新到旧排序，避免几十个历史残留 hub_*.json 拖慢连接
            std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
            for (const auto& entry : std::filesystem::directory_iterator(daemonDir, ec)) {
                if (!entry.is_regular_file(ec) || entry.path().extension() != L".json") continue;
                auto wt = entry.last_write_time(ec);
                if (!ec) files.emplace_back(wt, entry.path());
            }
            std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

            int probed = 0;
            for (const auto& [wt, path] : files) {
                if (probed >= 5) break;
                auto sz = std::filesystem::file_size(path, ec);
                if (ec || sz == 0 || sz > 64 * 1024) continue;
                std::ifstream f(path, std::ios::binary);
                std::string raw(static_cast<size_t>(sz), '\0');
                if (!f.read(raw.data(), static_cast<std::streamsize>(sz))) continue;
                JsonObject d{nullptr};
                if (!JsonObject::TryParse(utf8ToWide(raw), d) || !d) continue;
                // 若文件包含 pid 字段，直接跳过已退出的历史残留进程
                if (auto pid = jsonNum(d, L"pid"); pid && *pid > 0 && !isProcessAlive(static_cast<DWORD>(*pid))) {
                    continue;
                }
                auto token = jsonStr(d, L"csrfToken");
                auto httpPort = jsonNum(d, L"httpPort");
                auto httpsPort = jsonNum(d, L"httpsPort");
                if (token.empty() || (!httpPort && !httpsPort)) continue;
                ++probed;

                std::vector<std::wstring> urls;
                if (httpsPort && *httpsPort > 0) {
                    urls.push_back(L"https://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpsPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/GetUserStatus");
                }
                if (httpPort && *httpPort > 0) {
                    urls.push_back(L"http://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/GetUserStatus");
                }
                for (const auto& u : urls) {
                    if (cancelGroup && cancelGroup->isCancelled()) return blank;
                    auto resp = httpRequestLocalDaemon(u, L"POST", {
                        {L"Content-Type", L"application/json"},
                        {L"Connect-Protocol-Version", L"1"},
                        {L"X-Codeium-Csrf-Token", token}
                    }, "{}", true, 1200, cancelGroup);
                    if (!resp) continue;
                    JsonObject root{nullptr};
                    if (!JsonObject::TryParse(utf8ToWide(*resp), root) || !root) continue;
                    LocalReading r{L"antigravity-local", L"antigravity", L"Antigravity", L"已连接", L"本机守护进程", -1.0, -1.0, nowSec, {}};
                    if (parseAntigravityJson(root, r)) return r;
                }
            }
        }
    }
    // 守护进程未返回时自动回退 agy.exe usage --json CLI
    if (auto cli = readAntigravityCli(nowSec)) return *cli;
    return blank;
}

LocalReading sampleCursor(int64_t nowSec) {
    LocalReading r{L"cursor-local", L"cursor", L"Cursor", L"未检测到 Cursor", L"", -1.0, -1.0, nowSec, {}};
    auto ap = envVar(L"APPDATA");
    if (ap.empty()) return r;
    std::error_code ec;
    auto db = std::filesystem::path(ap) / L"Cursor" / L"User" / L"globalStorage" / L"state.vscdb";
    if (std::filesystem::is_regular_file(db, ec)) {
        r.status = L"已检测到本机 Cursor";
        r.plan = L"本机已安装";
    }
    return r;
}

// ---------- 4. 外部 API Key / 中转站采样 ----------

LocalReading sampleExternalProfile(const std::wstring& id, const std::wstring& provider,
                                   const std::wstring& site, const std::wstring& name,
                                   const std::wstring& legacyPlaintextToken,
                                   const std::filesystem::path& dataDir, int64_t nowSec,
                                   calendar::CancelGroup* cancelGroup) {
    const auto* info = ai_quota::findProvider(provider);
    std::wstring displayName = !name.empty() ? name : (info ? std::wstring(info->name) : provider);
    LocalReading r{id, provider, displayName, L"等待检测", L"", -1.0, -1.0, nowSec, {}};

    if (!info || info->supportsLocalToggle || !info->samplerImplemented) {
        const auto pre = ai_quota::decideExternalSample(provider, false);
        r.status = pre.status;
        return r;
    }

    // 纵深防御：中转站来源在任何凭据读取或网络发包前必须通过严格 HTTPS + SSRF URL 校验
    std::wstring validatedRelayBase;
    const bool isRelay = (std::wstring_view(info->mode) == L"relay");
    if (isRelay) {
        const auto urlRes = ai_quota::validateRelayUrl(site);
        if (!urlRes.ok) {
            r.status = L"中转站地址不安全，已拦截";
            return r;
        }
        validatedRelayBase = utf8ToWide(urlRes.parsed.normalizedBase);
    }

    auto cred = info->requiresDpapi ? readDpapiCredential(dataDir, id, provider, site) : std::optional<DecryptedCred>{};
    if (info->requiresDpapi && !cred && !legacyPlaintextToken.empty()) {
        // 遇到旧明文配置：仅在 ID/URL 全部合法且能写入 DPAPI 时平滑迁移，否则安全拒绝，绝不回退明文使用
        const bool idValid = ai_quota::isValidQuotaSourceId(id);
        const auto legacyAction = ai_quota::decideLegacyPlaintextCredentialAction(
            false, true, idValid, !dataDir.empty());
        if (legacyAction.action == ai_quota::LegacyCredentialAction::MigrateToDpapi &&
            writeDpapiCredential(dataDir, id, provider, site, legacyPlaintextToken)) {
            cred = readDpapiCredential(dataDir, id, provider, site);
        }
        if (!cred) {
            r.status = L"检测到不安全的明文凭据，已拒绝使用，请重新配置";
            return r;
        }
    }

    const auto decision = ai_quota::decideExternalSample(provider, cred.has_value());
    if (decision.action != ai_quota::ExternalSampleAction::RunSampler || !cred) {
        r.status = decision.status;
        return r;
    }

    WStringZeroGuard tokenZeroer{cred->token};
    std::wstring bearer = L"Bearer " + cred->token;
    WStringZeroGuard bearerZeroer{bearer};

    if (provider == L"deepseek") {
        auto resp = httpRequestExternalSecure(L"https://api.deepseek.com/user/balance", L"GET", {{L"Authorization", bearer}}, "", 2500, cancelGroup);
        if (!resp) { r.status = L"请求失败"; return r; }
        JsonObject doc{nullptr};
        if (JsonObject::TryParse(utf8ToWide(*resp), doc) && doc) {
            auto arrVal = doc.TryLookup(L"balance_infos");
            if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
                for (const auto& iv : arrVal.GetArray()) {
                    if (iv.ValueType() != JsonValueType::Object) continue;
                    auto obj = iv.GetObject();
                    auto cur = jsonStr(obj, L"currency");
                    if (auto v = jsonNum(obj, L"total_balance")) r.metrics.push_back({L"账户余额", formatMoney(*v, cur), 0, 0, -1.0});
                    if (auto v = jsonNum(obj, L"granted_balance")) r.metrics.push_back({L"赠送余额", formatMoney(*v, cur), 0, 0, -1.0});
                    if (auto v = jsonNum(obj, L"topped_up_balance")) r.metrics.push_back({L"充值余额", formatMoney(*v, cur), 0, 0, -1.0});
                }
            }
        }
        r.status = r.metrics.empty() ? L"余额暂不可用" : L"已连接";
        return r;
    }

    if (provider == L"openrouter") {
        auto resp = httpRequestExternalSecure(L"https://openrouter.ai/api/v1/credits", L"GET", {{L"Authorization", bearer}}, "", 2500, cancelGroup);
        if (resp) {
            JsonObject doc{nullptr};
            if (JsonObject::TryParse(utf8ToWide(*resp), doc) && doc) {
                auto dv = doc.TryLookup(L"data");
                if (dv && dv.ValueType() == JsonValueType::Object) {
                    auto total = jsonNum(dv.GetObject(), L"total_credits");
                    auto usage = jsonNum(dv.GetObject(), L"total_usage");
                    if (total && usage) {
                        r.metrics.push_back({L"账户余额", formatMoney(std::max(0.0, *total - *usage), L"USD"), 0, 0, -1.0});
                    }
                }
            }
        }
        r.status = r.metrics.empty() ? L"请求失败" : L"已连接";
        return r;
    }

    if (provider == L"kimi-platform") {
        auto resp = httpRequestExternalSecure(L"https://api.moonshot.cn/v1/users/me/balance", L"GET", {{L"Authorization", bearer}}, "", 2500, cancelGroup);
        if (resp) {
            JsonObject doc{nullptr};
            if (JsonObject::TryParse(utf8ToWide(*resp), doc) && doc) {
                auto dv = doc.TryLookup(L"data");
                if (dv && dv.ValueType() == JsonValueType::Object) {
                    if (auto v = jsonNum(dv.GetObject(), L"available_balance")) r.metrics.push_back({L"账户余额", formatMoney(*v, L"CNY"), 0, 0, -1.0});
                    if (auto v = jsonNum(dv.GetObject(), L"voucher_balance")) r.metrics.push_back({L"赠送余额", formatMoney(*v, L"CNY"), 0, 0, -1.0});
                }
            }
        }
        r.status = r.metrics.empty() ? L"请求失败" : L"已连接";
        return r;
    }

    if (provider == L"newapi" || provider == L"sub2api") {
        auto sub = httpRequestExternalSecure(validatedRelayBase + L"/v1/dashboard/billing/subscription", L"GET", {{L"Authorization", bearer}}, "", 2500, cancelGroup);
        auto usg = httpRequestExternalSecure(validatedRelayBase + L"/v1/dashboard/billing/usage", L"GET", {{L"Authorization", bearer}}, "", 2500, cancelGroup);
        if (sub && usg) {
            JsonObject sd{nullptr}, ud{nullptr};
            if (JsonObject::TryParse(utf8ToWide(*sub), sd) && JsonObject::TryParse(utf8ToWide(*usg), ud)) {
                auto limit = jsonNum(sd, L"hard_limit_usd");
                auto usedCents = jsonNum(ud, L"total_usage");
                if (limit && usedCents) {
                    double left = std::max(0.0, *limit - (*usedCents / 100.0));
                    r.metrics.push_back({L"密钥余额", formatMoney(left, L"USD"), 0, 0, -1.0});
                }
            }
        }
        r.status = r.metrics.empty() ? L"余额暂不可用" : L"已连接";
        return r;
    }

    r.status = L"待原生转译";
    return r;
}

} // namespace

AiQuotaMonitor::~AiQuotaMonitor() {
    stop();
}

void AiQuotaMonitor::stop() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    cancelGroup.cancel();
    cv.notify_all();
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
}

AiQuotaMonitor::Array AiQuotaMonitor::catalog() {
    Array arr;
    for (const auto& item : ai_quota::kRegistry) {
        Object row;
        row.SetNamedValue(L"id", JsonValue::CreateStringValue(item.id));
        row.SetNamedValue(L"name", JsonValue::CreateStringValue(item.name));
        row.SetNamedValue(L"mode", JsonValue::CreateStringValue(item.mode));
        if (item.suggestedAgent) row.SetNamedValue(L"suggestedAgent", JsonValue::CreateStringValue(item.suggestedAgent));
        row.SetNamedValue(L"authKind", JsonValue::CreateStringValue(item.authKind));
        row.SetNamedValue(L"requiresDpapi", JsonValue::CreateBooleanValue(item.requiresDpapi));
        row.SetNamedValue(L"supportsLocalToggle", JsonValue::CreateBooleanValue(item.supportsLocalToggle));
        row.SetNamedValue(L"localSettingKey", JsonValue::CreateStringValue(item.localSettingKey));
        row.SetNamedValue(L"samplerImplemented", JsonValue::CreateBooleanValue(item.samplerImplemented));
        arr.Append(row);
    }
    return arr;
}

bool AiQuotaMonitor::validateProfile(const Object& profile, std::wstring* errorOut) {
    if (!profile) {
        if (errorOut) *errorOut = L"参数为空";
        return false;
    }
    bool hasPlaintextCred = false;
    for (const auto& kv : profile) {
        if (ai_quota::isForbiddenPlaintextCredentialKey(std::wstring_view(kv.Key().c_str()))) {
            const auto val = kv.Value();
            if (val && val.ValueType() != JsonValueType::Null) {
                if (val.ValueType() != JsonValueType::String || !val.GetString().empty()) {
                    hasPlaintextCred = true;
                    break;
                }
            }
        }
    }
    ai_quota::ProfileInput input{
        jsonStr(profile, L"id"),
        jsonStr(profile, L"provider"),
        jsonStr(profile, L"site"),
        jsonStr(profile, L"name"),
        hasPlaintextCred,
    };
    const auto res = ai_quota::validateProfileInput(input);
    if (!res.ok && errorOut) {
        *errorOut = res.error;
    }
    return res.ok;
}

AiQuotaMonitor::Object AiQuotaMonitor::readingToJson(const Reading& r) {
    Object obj;
    obj.SetNamedValue(L"id", JsonValue::CreateStringValue(r.id));
    obj.SetNamedValue(L"provider", JsonValue::CreateStringValue(r.provider));
    obj.SetNamedValue(L"name", JsonValue::CreateStringValue(r.name));
    obj.SetNamedValue(L"status", JsonValue::CreateStringValue(r.status));
    obj.SetNamedValue(L"plan", JsonValue::CreateStringValue(r.plan));
    if (r.fiveHour >= 0.0) obj.SetNamedValue(L"fiveHour", JsonValue::CreateNumberValue(r.fiveHour));
    if (r.weekly >= 0.0) obj.SetNamedValue(L"weekly", JsonValue::CreateNumberValue(r.weekly));
    obj.SetNamedValue(L"sampledAt", JsonValue::CreateNumberValue(static_cast<double>(r.sampledAt)));
    Array ms;
    for (const auto& m : r.metrics) {
        Object mo;
        mo.SetNamedValue(L"label", JsonValue::CreateStringValue(m.label));
        mo.SetNamedValue(L"value", JsonValue::CreateStringValue(m.value));
        if (m.resetAt > 0) mo.SetNamedValue(L"resetAt", JsonValue::CreateNumberValue(static_cast<double>(m.resetAt)));
        if (m.window > 0) mo.SetNamedValue(L"window", JsonValue::CreateNumberValue(static_cast<double>(m.window)));
        if (m.remaining >= 0.0) mo.SetNamedValue(L"remaining", JsonValue::CreateNumberValue(m.remaining));
        ms.Append(mo);
    }
    obj.SetNamedValue(L"metrics", ms);
    return obj;
}

void AiQuotaMonitor::removeSource(const std::wstring& id, const std::filesystem::path& dataDir) {
    if (!ai_quota::isValidQuotaSourceId(id)) {
        return;
    }
    {
        std::lock_guard lock(mutex);
        std::erase_if(readings, [&](const Reading& r) { return r.id == id; });
    }
    (void)ai_quota::removeQuotaDpapiFileSafe(dataDir, id);
    stateRev.fetch_add(1, std::memory_order_release);
}

void AiQuotaMonitor::triggerRefresh(const Object& settingsObj, const Array& profilesArr,
                                    const std::filesystem::path& dataDir, bool force) {
    bool enabled = settingsObj && settingsObj.GetNamedBoolean(L"enabled", false);
    if (!enabled) {
        std::lock_guard lock(mutex);
        readings.clear();
        nextJob.enabled = false;
        pending.store(false, std::memory_order_release);
        stateRev.fetch_add(1, std::memory_order_release);
        return;
    }
    int64_t nowSec = unixNowSec();
    if (!force && (pending.load(std::memory_order_acquire) || (nowSec - lastPollSec < 60))) return;

    Job job;
    job.enabled = true;
    job.codex = settingsObj.GetNamedBoolean(L"codex", false);
    job.claude = settingsObj.GetNamedBoolean(L"claude", false);
    job.antigravity = settingsObj.GetNamedBoolean(L"antigravity", false);
    job.cursor = settingsObj.GetNamedBoolean(L"cursor", false);
    job.dataDir = dataDir;
    if (profilesArr) {
        for (const auto& item : profilesArr) {
            if (item.ValueType() != JsonValueType::Object) continue;
            auto o = item.GetObject();
            std::wstring legacyTok;
            for (const auto& kv : o) {
                if (ai_quota::isForbiddenPlaintextCredentialKey(std::wstring_view(kv.Key().c_str())) &&
                    kv.Value() && kv.Value().ValueType() == JsonValueType::String) {
                    auto cand = std::wstring(kv.Value().GetString());
                    if (!cand.empty()) {
                        legacyTok = std::move(cand);
                        break;
                    }
                }
            }
            job.profiles.push_back(ProfileJob{
                jsonStr(o, L"id"),
                jsonStr(o, L"provider"),
                jsonStr(o, L"site"),
                jsonStr(o, L"name"),
                std::move(legacyTok),
            });
        }
    }

    // 绝不在 IPC 管道线程里 join() 后台线程，改用常驻线程 + 条件变量瞬时唤醒
    {
        std::lock_guard lock(mutex);
        lastPollSec = nowSec;
        job.gen = ++latestGen;
        nextJob = std::move(job);
        pending.store(true, std::memory_order_release);
        stateRev.fetch_add(1, std::memory_order_release);
        if (!worker.joinable()) {
            stopping = false;
            worker = std::jthread([this](std::stop_token st) { workerLoop(st); });
        }
    }
    cv.notify_one();
}

void AiQuotaMonitor::workerLoop(std::stop_token stop) {
    const HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
    uint64_t doneGen = 0;
    while (!stop.stop_requested()) {
        Job job;
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return stopping || stop.stop_requested() || nextJob.gen != doneGen; });
            if (stopping || stop.stop_requested()) break;
            job = nextJob;
            doneGen = job.gen;
        }
        std::vector<Reading> fresh;
        if (job.enabled && !stop.stop_requested()) {
            int64_t nowSec = unixNowSec();
            auto convert = [](const LocalReading& lr) {
                Reading r{lr.id, lr.provider, lr.name, lr.status, lr.plan, lr.fiveHour, lr.weekly, lr.sampledAt, {}};
                for (const auto& m : lr.metrics) r.metrics.push_back({m.label, m.value, m.resetAt, m.window, m.remaining});
                return r;
            };
            if (job.codex && !stop.stop_requested()) fresh.push_back(convert(sampleCodex(stop, nowSec)));
            if (job.claude && !stop.stop_requested()) fresh.push_back(convert(sampleClaude(nowSec)));
            if (job.antigravity && !stop.stop_requested()) fresh.push_back(convert(sampleAntigravity(nowSec, &cancelGroup)));
            if (job.cursor && !stop.stop_requested()) fresh.push_back(convert(sampleCursor(nowSec)));
            for (auto& pj : job.profiles) {
                if (stop.stop_requested()) {
                    secureZeroWString(pj.legacyPlaintextToken);
                    continue;
                }
                fresh.push_back(convert(sampleExternalProfile(
                    pj.id, pj.provider, pj.site, pj.name, pj.legacyPlaintextToken, job.dataDir, nowSec, &cancelGroup)));
                secureZeroWString(pj.legacyPlaintextToken);
            }
        }
        {
            std::lock_guard lock(mutex);
            if (job.gen == latestGen) {
                const bool configured = job.enabled &&
                    (job.codex || job.claude || job.antigravity || job.cursor || !job.profiles.empty());
                lastConfigured = configured;
                // 提取首个有效读数并更新连续失败计数（PRD §3.3）
                PrimarySummary picked{};
                picked.configured = configured;
                int64_t nowSec = unixNowSec();
                for (const auto& r : fresh) {
                    double pct = r.fiveHour >= 0.0 ? r.fiveHour : r.weekly;
                    if (pct < 0.0) {
                        for (const auto& m : r.metrics) {
                            if (m.remaining >= 0.0) { pct = m.remaining; break; }
                        }
                    }
                    if (pct >= 0.0) {
                        picked.available = true;
                        picked.provider = r.provider;
                        picked.name = r.name.empty() ? r.provider : r.name;
                        picked.remainingPct = static_cast<int>(std::clamp(std::lround(pct), 0l, 100l));
                        for (const auto& m : r.metrics) {
                            if (m.resetAt > nowSec) {
                                int64_t diff = m.resetAt - nowSec;
                                int64_t hours = diff / 3600;
                                int64_t mins = (diff % 3600) / 60;
                                picked.resetLabel = hours > 0
                                    ? (std::to_wstring(hours) + L"h " + std::to_wstring(mins) + L"m 后重置")
                                    : (std::to_wstring(std::max<int64_t>(1, mins)) + L"m 后重置");
                                break;
                            }
                        }
                        break;
                    }
                }
                if (!configured) {
                    consecutiveFailures = 0;
                    lastValidSummary = {};
                } else if (picked.available) {
                    consecutiveFailures = 0;
                    picked.consecutiveFailures = 0;
                    lastValidSummary = picked;
                } else {
                    consecutiveFailures = std::min(consecutiveFailures + 1, 999);
                    lastValidSummary.consecutiveFailures = consecutiveFailures;
                }
                readings = std::move(fresh);
                pending.store(false, std::memory_order_release);
                stateRev.fetch_add(1, std::memory_order_release);
            }
        }
    }
    if (SUCCEEDED(hr)) RoUninitialize();
}

AiQuotaMonitor::Object AiQuotaMonitor::snapshot(const Object& settingsObj, const Array& profilesArr,
                                                const std::filesystem::path& dataDir) {
    // 归一化 settings 缺省字段
    Object s;
    s.SetNamedValue(L"enabled", JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"enabled", false)));
    s.SetNamedValue(L"codex", JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"codex", false)));
    s.SetNamedValue(L"claude", JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"claude", false)));
    s.SetNamedValue(L"antigravity", JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"antigravity", false)));
    s.SetNamedValue(L"cursor", JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"cursor", false)));
    s.SetNamedValue(L"codexQuestions", JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"codexQuestions", false)));
    s.SetNamedValue(L"fiveHour", JsonValue::CreateNumberValue(settingsObj ? settingsObj.GetNamedNumber(L"fiveHour", 20) : 20));
    s.SetNamedValue(L"weekly", JsonValue::CreateNumberValue(settingsObj ? settingsObj.GetNamedNumber(L"weekly", 10) : 10));
    auto cur = settingsObj ? jsonStr(settingsObj, L"relayCurrency") : L"";
    if (cur != L"USD" && cur != L"CNY" && cur != L"POINTS") cur = L"USD";
    s.SetNamedValue(L"relayCurrency", JsonValue::CreateStringValue(cur));

    // 若已启用且距离上次刷新 >= 60s，后台静默触发周期刷新
    if (s.GetNamedBoolean(L"enabled", false)) {
        triggerRefresh(s, profilesArr, dataDir, false);
    }

    Object out;
    out.SetNamedValue(L"settings", s);
    Array rArr;
    {
        std::lock_guard lock(mutex);
        for (const auto& r : readings) rArr.Append(readingToJson(r));
    }
    const bool isPending = pending.load(std::memory_order_acquire);
    out.SetNamedValue(L"readings", rArr);
    out.SetNamedValue(L"pending", JsonValue::CreateBooleanValue(isPending));
    out.SetNamedValue(L"status", JsonValue::CreateStringValue(!s.GetNamedBoolean(L"enabled", false) ? L"未启用" : (isPending ? L"正在读取…" : L"就绪")));
    out.SetNamedValue(L"nativeSources", JsonValue::CreateBooleanValue(true));
    if (!cachedCatalog) cachedCatalog = catalog();
    out.SetNamedValue(L"catalog", cachedCatalog);
    // 剥离任何残留明文凭据字段，严禁通过 IPC 快照回传明文密钥
    Array safeProfiles;
    if (profilesArr) {
        for (const auto& item : profilesArr) {
            if (item.ValueType() != JsonValueType::Object) continue;
            Object sanitized;
            for (const auto& kv : item.GetObject()) {
                if (ai_quota::isForbiddenPlaintextCredentialKey(std::wstring_view(kv.Key().c_str()))) {
                    continue;
                }
                sanitized.SetNamedValue(kv.Key(), kv.Value());
            }
            safeProfiles.Append(sanitized);
        }
    }
    out.SetNamedValue(L"profiles", safeProfiles);
    return out;
}

AiQuotaMonitor::PrimarySummary AiQuotaMonitor::primarySummary(int failureTolerance) const {
    std::lock_guard lock(mutex);
    PrimarySummary out = lastValidSummary;
    out.configured = lastConfigured;
    out.consecutiveFailures = consecutiveFailures;
    int tol = std::clamp(failureTolerance, 1, 10);
    // 连续失败未达容错上限时沿用最近一次有效快照；达到上限或未配置则判定不可用
    out.available = lastConfigured && lastValidSummary.available && (consecutiveFailures < tol);
    return out;
}

} // namespace island
