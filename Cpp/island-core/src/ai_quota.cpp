#include "ai_quota.h"
#include "ai_quota_catalog.h"
#include "ai_quota_parse.h"
#include "dotisle_version.h"
#include "utf8_util.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#undef GetObject
#include <wincrypt.h>
#include <bcrypt.h>
#include <winhttp.h>
#include "handles.h"
#include "calendar_winhttp_guard.h"
#include "codex_pipe_state_machine.h"
#include "pipe_security_win32.h"
#include <roapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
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
    return utf8ToWide(ai_quota_parse::formatMoneyUtf8(amount, wideToUtf8(currency)));
}

std::optional<int64_t> parseStampSec(const IJsonValue& v) {
    if (!v) return std::nullopt;
    try {
        if (v.ValueType() == JsonValueType::Number) {
            return ai_quota_parse::parseQuotaTimestampSecFromNumber(v.GetNumber());
        }
        if (v.ValueType() == JsonValueType::String) {
            return ai_quota_parse::parseQuotaTimestampSecFromString(wideToUtf8(std::wstring(v.GetString())));
        }
    } catch (...) {
    }
    return std::nullopt;
}

std::optional<double> jsonNum(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return std::nullopt;
    try {
        auto v = obj.TryLookup(key);
        if (!v) return std::nullopt;
        if (v.ValueType() == JsonValueType::Number) {
            double d = v.GetNumber();
            return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
        }
        if (v.ValueType() == JsonValueType::String) {
            double d = std::stod(std::wstring(v.GetString()));
            return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
        }
    } catch (...) {
    }
    return std::nullopt;
}

double jsonNumOr(const JsonObject& obj, std::wstring_view key, double fallback) {
    return jsonNum(obj, key).value_or(fallback);
}

bool jsonBool(const JsonObject& obj, std::wstring_view key, bool fallback = false) {
    if (!obj) return fallback;
    try {
        auto v = obj.TryLookup(key);
        if (!v) return fallback;
        if (v.ValueType() == JsonValueType::Boolean) {
            return v.GetBoolean();
        }
    } catch (...) {
    }
    return fallback;
}

std::wstring jsonStr(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return {};
    try {
        auto v = obj.TryLookup(key);
        return (v && v.ValueType() == JsonValueType::String) ? std::wstring(v.GetString()) : std::wstring{};
    } catch (...) {
        return {};
    }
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
        L"DotIsle/" DOTISLE_VERSION_WSTR,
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

    UniqueWinHttp hSession(WinHttpOpen(L"DotIsle/" DOTISLE_VERSION_WSTR, WINHTTP_ACCESS_TYPE_NO_PROXY,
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

/// 共享只读读取任意本地文件（允许其他进程同时读写与删除，解决 Cursor 运行中锁定 state.vscdb / -wal 问题）。
std::optional<std::string> readFileSharedBytes(const std::filesystem::path& path, size_t maxBytes) {
    UniqueHandle h(CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!h) return std::nullopt;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h.get(), &sz) || sz.QuadPart <= 0 || static_cast<uint64_t>(sz.QuadPart) > maxBytes) {
        return std::nullopt;
    }
    std::string data(static_cast<size_t>(sz.QuadPart), '\0');
    size_t offset = 0;
    while (offset < data.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - offset, 1024 * 1024));
        DWORD got = 0;
        if (!ReadFile(h.get(), data.data() + offset, chunk, &got, nullptr)) return std::nullopt;
        if (got == 0) break;
        offset += got;
    }
    data.resize(offset);
    return data.empty() ? std::nullopt : std::optional<std::string>(std::move(data));
}

bool isOfficialQuotaHost(std::wstring_view host) {
    static constexpr std::wstring_view kAllowed[] = {
        L"cursor.com",
        L"api2.cursor.sh",
        L"api.anthropic.com",
        L"api.deepseek.com",
        L"openrouter.ai",
        L"api.moonshot.cn",
    };
    for (const auto allowed : kAllowed) {
        if (_wcsicmp(std::wstring(host).c_str(), std::wstring(allowed).c_str()) == 0) return true;
    }
    return false;
}

/// 官方固定域名白名单 HTTPS 请求：支持系统代理（适配代理网络环境），严格校验证书并禁用重定向。
std::optional<std::string> httpRequestOfficialHttps(
    const std::wstring& url,
    const std::wstring& method,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    const std::string& body,
    int timeoutMs = 6000,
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
    if (!isOfficialQuotaHost(std::wstring_view(host, uc.dwHostNameLength))) return std::nullopt;

    auto sendOnce = [&](DWORD accessType) -> std::optional<std::string> {
        UniqueWinHttp hSession(WinHttpOpen(
            L"DotIsle/" DOTISLE_VERSION_WSTR,
            accessType,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            WINHTTP_FLAG_ASYNC));
        if (!hSession) return std::nullopt;
        WinHttpSetTimeouts(hSession.get(), timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        UniqueWinHttp hConnect(WinHttpConnect(hSession.get(), host, uc.nPort, 0));
        if (!hConnect) return std::nullopt;

        HINTERNET rawReq = WinHttpOpenRequest(
            hConnect.get(), method.c_str(), path, nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!rawReq) return std::nullopt;

        DWORD optDisableRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(rawReq, WINHTTP_OPTION_REDIRECT_POLICY, &optDisableRedirect, sizeof(optDisableRedirect));

        std::wstring headerBlock;
        WStringZeroGuard headerZeroer{headerBlock};
        for (const auto& [k, v] : headers) {
            if (k.find_first_of(L"\r\n") != std::wstring::npos || v.find_first_of(L"\r\n") != std::wstring::npos) continue;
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
            if (auto c = weakCtx.lock()) c->onCancelled();
        });
        if (!cancelReg.registered()) return std::nullopt;

        LPVOID bodyPtr = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
        DWORD bodyLen = static_cast<DWORD>(body.size());
        ctx->prepareStage(calendar::AsyncWinHttpStage::SendComplete);
        if (!ctx->withHandle([&](HINTERNET h) {
                return WinHttpSendRequest(
                    h,
                    headerBlock.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerBlock.c_str(),
                    headerBlock.empty() ? 0 : static_cast<DWORD>(headerBlock.size()),
                    bodyPtr, bodyLen, bodyLen, dwCtx) != FALSE;
            }) || !ctx->waitForStage().completed) {
            return std::nullopt;
        }

        ctx->prepareStage(calendar::AsyncWinHttpStage::HeadersAvailable);
        if (!ctx->withHandle([](HINTERNET h) { return WinHttpReceiveResponse(h, nullptr) != FALSE; }) ||
            !ctx->waitForStage().completed) {
            return std::nullopt;
        }

        DWORD statusCode = 0, statusSize = sizeof(statusCode);
        const bool statusOk = ctx->withHandle([&](HINTERNET h) {
            return WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                       WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) != FALSE;
        });
        if (!statusOk || statusCode < 200 || statusCode >= 300) return std::nullopt;

        for (;;) {
            ctx->prepareStage(calendar::AsyncWinHttpStage::DataAvailable);
            if (!ctx->withHandle([](HINTERNET h) { return WinHttpQueryDataAvailable(h, nullptr) != FALSE; })) return std::nullopt;
            const auto availRes = ctx->waitForStage();
            if (!availRes.completed) return std::nullopt;
            if (availRes.value == 0) break;
            const DWORD toRead = std::min<DWORD>(availRes.value, static_cast<DWORD>(512 * 1024 - std::min<size_t>(resp.size(), 512 * 1024)));
            if (toRead == 0) break;

            const size_t cur = resp.size();
            resp.resize(cur + toRead);
            ctx->prepareStage(calendar::AsyncWinHttpStage::ReadComplete);
            if (!ctx->withHandle([&](HINTERNET h) { return WinHttpReadData(h, resp.data() + cur, toRead, nullptr) != FALSE; })) return std::nullopt;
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
    };

    if (auto proxied = sendOnce(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY)) return proxied;
    if (cancelGroup && cancelGroup->isCancelled()) return std::nullopt;
    return sendOnce(WINHTTP_ACCESS_TYPE_NO_PROXY);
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

std::optional<LocalReading> parseCodexLimits(const JsonObject& limits, int64_t at, int64_t nowSec,
                                             const std::wstring& groupPrefix = {}) {
    if (!limits) return std::nullopt;
    auto lid = jsonStr(limits, L"limit_id");
    if (lid.empty()) lid = jsonStr(limits, L"limitId");
    if (groupPrefix.empty() && !lid.empty() && lid != L"codex") return std::nullopt;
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
        } else if (auto ri = jsonNum(w, L"resets_in_seconds"); ri && *ri >= 0 && *ri < 31536000) {
            resetAt = at + static_cast<int64_t>(*ri);
        }
        if (resetAt > 0 && resetAt <= nowSec) continue;
        if (used && mins && *mins > 0) {
            double left = 100.0 - std::clamp(*used, 0.0, 100.0);
            uint64_t wm = static_cast<uint64_t>(*mins);
            std::wstring period = (wm == 300) ? L"5 小时"
                                : (wm == 10080 ? L"每周"
                                : ((wm % 1440 == 0) ? (std::to_wstring(wm / 1440) + L" 天")
                                : (std::to_wstring(wm) + L" 分钟")));
            std::wstring label = groupPrefix.empty() ? period : (groupPrefix + L" · " + period);
            r.metrics.push_back({label, formatPercentLeft(left), resetAt, wm, left});
            if (wm == 300 && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
            if (wm == 10080 && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
        }
    }
    if (!r.metrics.empty()) r.status = L"可获取";
    return r;
}

std::optional<LocalReading> parseCodexRateLimitResult(const JsonObject& resObj, int64_t nowSec) {
    if (!resObj) return std::nullopt;
    LocalReading merged{L"codex-local", L"codex", L"Codex", L"暂无额度记录", L"本地 App Server", -1.0, -1.0, nowSec, {}};
    if (auto byId = resObj.TryLookup(L"rateLimitsByLimitId"); byId && byId.ValueType() == JsonValueType::Object) {
        for (const auto& kv : byId.GetObject()) {
            if (!kv.Value() || kv.Value().ValueType() != JsonValueType::Object) continue;
            auto bucketObj = kv.Value().GetObject();
            auto gName = jsonStr(bucketObj, L"limitName");
            if (gName.empty()) gName = std::wstring(kv.Key().c_str());
            if (auto sub = parseCodexLimits(bucketObj, nowSec, nowSec, gName == L"codex" ? L"" : gName)) {
                for (auto& m : sub->metrics) merged.metrics.push_back(std::move(m));
                if (sub->fiveHour >= 0.0 && (merged.fiveHour < 0.0 || sub->fiveHour < merged.fiveHour)) merged.fiveHour = sub->fiveHour;
                if (sub->weekly >= 0.0 && (merged.weekly < 0.0 || sub->weekly < merged.weekly)) merged.weekly = sub->weekly;
            }
        }
    }
    if (merged.metrics.empty()) {
        if (auto rlVal = resObj.TryLookup(L"rateLimits"); rlVal && rlVal.ValueType() == JsonValueType::Object) {
            if (auto sub = parseCodexLimits(rlVal.GetObject(), nowSec, nowSec)) {
                merged = std::move(*sub);
                merged.plan = L"本地 App Server";
            }
        }
    }
    if (merged.metrics.empty()) return std::nullopt;
    merged.status = L"可获取";
    return merged;
}

std::filesystem::path findLocalCliExecutable(std::wstring_view toolName, bool allowCmd = false) {
    std::error_code ec;
    if (toolName == L"agy") {
        if (auto custom = envVar(L"ANTIGRAVITY_CLI_PATH"); !custom.empty()) {
            std::filesystem::path p(custom);
            if (p.is_absolute() && std::filesystem::is_regular_file(p, ec)) return p;
        }
    }
    std::vector<std::filesystem::path> dirs;
    if (auto lp = envVar(L"LOCALAPPDATA"); !lp.empty()) {
        std::filesystem::path l(lp);
        if (toolName == L"agy") dirs.push_back(l / L"agy" / L"bin");
        if (toolName == L"codex") {
            // 优先按修改时间倒序查找 %LOCALAPPDATA%\OpenAI\Codex\bin\<版本目录>\codex.exe（与本机 codex.cmd 一致）
            auto root = l / L"OpenAI" / L"Codex" / L"bin";
            if (std::filesystem::is_directory(root, ec)) {
                std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> vers;
                for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
                    if (entry.is_directory(ec)) {
                        auto wt = entry.last_write_time(ec);
                        if (!ec) vers.emplace_back(wt, entry.path());
                    }
                }
                std::sort(vers.begin(), vers.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
                for (const auto& [wt, p] : vers) dirs.push_back(p);
            }
            dirs.push_back(l / L"Programs" / L"OpenAI" / L"Codex" / L"bin");
        }
        if (toolName == L"cursor") dirs.push_back(l / L"Programs" / L"cursor" / L"resources" / L"app" / L"bin");
        if (toolName == L"trae") {
            dirs.push_back(l / L"Programs" / L"Trae" / L"bin");
            dirs.push_back(l / L"Programs" / L"Trae CN" / L"bin");
        }
        if (toolName == L"qoder") dirs.push_back(l / L"Programs" / L"Qoder" / L"bin");
        dirs.push_back(l / L"Microsoft" / L"WindowsApps");
        dirs.push_back(l / L"Microsoft" / L"WinGet" / L"Links");
    }
    if (auto up = envVar(L"USERPROFILE"); !up.empty()) {
        std::filesystem::path u(up);
        dirs.push_back(u / L".local" / L"bin");
        if (toolName == L"agy") dirs.push_back(u / L".antigravity" / L"bin");
        if (toolName == L"qoder") dirs.push_back(u / L".qoder" / L"entry");
        if (toolName == L"codebuddy") dirs.push_back(u / L".local" / L"codebuddy");
        dirs.push_back(u / L".npm-global");
    }
    if (auto ap = envVar(L"APPDATA"); !ap.empty()) {
        dirs.push_back(std::filesystem::path(ap) / L"npm");
    }
    // 先在已知目录与 PATH 优先找原生 .exe
    for (const auto& d : dirs) {
        auto exe = d / (std::wstring(toolName) + L".exe");
        if (std::filesystem::is_regular_file(exe, ec)) return exe;
    }
    wchar_t found[MAX_PATH]{};
    const std::wstring exeName = std::wstring(toolName) + L".exe";
    if (SearchPathW(nullptr, exeName.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::filesystem::path(found);
    }
    // 仅在工具安装检测时回退查找 .cmd 包装启动器（绝不用于直接执行子进程）
    if (allowCmd) {
        for (const auto& d : dirs) {
            auto cmd = d / (std::wstring(toolName) + L".cmd");
            if (std::filesystem::is_regular_file(cmd, ec)) return cmd;
        }
        const std::wstring cmdName = std::wstring(toolName) + L".cmd";
        if (SearchPathW(nullptr, cmdName.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) {
            return std::filesystem::path(found);
        }
    }
    return {};
}

std::optional<LocalReading> readCodexAppServer(std::stop_token stop, int64_t nowSec) {
    std::filesystem::path exe = findLocalCliExecutable(L"codex");
    if (exe.empty() || stop.stop_requested()) return std::nullopt;

    static std::atomic<std::uint64_t> codexPipeSeq{0};
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    UniqueHandle inR, inW, outR, outW, readEvent, cancelEvent;
    if (!CreatePipe(inR.put(), inW.put(), &sa, 0)) return std::nullopt;
    SetHandleInformation(inW.get(), HANDLE_FLAG_INHERIT, 0);

    readEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    cancelEvent.reset(CreateEventW(nullptr, TRUE, stop.stop_requested() ? TRUE : FALSE, nullptr));
    if (!readEvent || !cancelEvent) return std::nullopt;

    // 使用重叠命名管道作为子进程 stdout，配合 WaitForMultipleObjects 彻底消除 PeekNamedPipe + Sleep(30) 忙等轮询；
    // 同时强制附加当前用户专属 DACL 与 PIPE_REJECT_REMOTE_CLIENTS，失败时 fail-closed 不回退默认 DACL。
    auto pipeSec = island::pipe_security::PipeSecurityDescriptor::createForCurrentUser();
    if (!pipeSec) return std::nullopt;
    const std::wstring pipeName = codex_pipe::makeCodexPipeName(
        static_cast<std::uint32_t>(GetCurrentProcessId()),
        codexPipeSeq.fetch_add(1, std::memory_order_relaxed) + 1);
    outR.reset(CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 65536, 0, pipeSec->attributes()));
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
    ResetEvent(readEvent.get());

    UniqueHandle nulErr(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inR.get();
    si.hStdOutput = outW.get();
    si.hStdError = nulErr ? nulErr.get() : outW.get();
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\" app-server --stdio";
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    inR.reset();
    outW.reset();
    nulErr.reset();
    if (!ok) return std::nullopt;
    UniqueHandle proc(pi.hProcess);
    UniqueHandle thread(pi.hThread);
    thread.reset();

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
                if (!writeLine(R"({"method":"initialized","params":{}})") ||
                    !writeLine(R"({"id":2,"method":"account/rateLimits/read","params":null})")) {
                    sm.markError();
                    return true;
                }
            } else if (id && static_cast<int>(*id) == 2) {
                auto resVal = reply.TryLookup(L"result");
                if (resVal && resVal.ValueType() == JsonValueType::Object) {
                    result = parseCodexRateLimitResult(resVal.GetObject(), nowSec);
                }
                sm.markCompleted();
                return true;
            }
        }
        return false;
    };

    if (writeLine(R"({"id":1,"method":"initialize","params":{"clientInfo":{"name":"dotisle","version":")" DOTISLE_VERSION_STR R"("},"capabilities":{}}})")) {
        char chunk[4096];
        const ULONGLONG deadline = GetTickCount64() + std::max<DWORD>(codex_pipe::kDefaultCodexTimeoutMs, 12000);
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
    // 优先尝试本地 Codex App Server 拿到权威实时额度窗口，失败时回退最近 7 天 rollout 会话日志
    if (auto rpc = readCodexAppServer(stop, nowSec); rpc && !rpc->metrics.empty()) {
        return *rpc;
    }
    std::filesystem::path home = envVar(L"CODEX_HOME");
    if (home.empty()) {
        auto up = envVar(L"USERPROFILE");
        if (!up.empty()) home = std::filesystem::path(up) / L".codex";
    }
    std::optional<LocalReading> best;
    if (!home.empty()) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        std::error_code ec;
        for (int dayOffset = -7; dayOffset <= 1; ++dayOffset) {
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
                if (!ts || *ts > nowSec + 300) continue;
                auto rlVal = p.TryLookup(L"rate_limits");
                if (!rlVal || rlVal.ValueType() != JsonValueType::Object) continue;
                if (auto rec = parseCodexLimits(rlVal.GetObject(), *ts, nowSec)) {
                    if (!rec->metrics.empty()) {
                        rec->plan = L"本机会话日志";
                        if (!best || rec->sampledAt > best->sampledAt) best = std::move(*rec);
                    }
                }
            }
        }
    }
    if (best) return *best;
    return LocalReading{L"codex-local", L"codex", L"Codex", L"暂无未过期的额度记录", L"", -1.0, -1.0, nowSec, {}};
}

// ---------- 2. Claude Code OAuth 实时用量 + 本机历史读取 ----------

std::optional<LocalReading> sampleClaudeOAuth(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    auto up = envVar(L"USERPROFILE");
    if (up.empty()) return std::nullopt;
    auto raw = readFileSharedBytes(std::filesystem::path(up) / L".claude" / L".credentials.json", 256 * 1024);
    if (!raw) return std::nullopt;
    StringZeroGuard rawGuard{*raw};
    JsonObject doc{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(*raw), doc) || !doc) return std::nullopt;
    auto oauthVal = doc.TryLookup(L"claudeAiOauth");
    if (!oauthVal || oauthVal.ValueType() != JsonValueType::Object) return std::nullopt;
    auto oauth = oauthVal.GetObject();
    if (auto exp = parseStampSec(oauth.TryLookup(L"expiresAt")); exp && *exp <= nowSec + 30) {
        return std::nullopt;
    }
    std::wstring token = jsonStr(oauth, L"accessToken");
    WStringZeroGuard tokGuard{token};
    if (token.empty()) return std::nullopt;

    std::wstring bearer = L"Bearer " + token;
    WStringZeroGuard bearerGuard{bearer};
    auto resp = httpRequestOfficialHttps(
        L"https://api.anthropic.com/api/oauth/usage",
        L"GET",
        {{L"Authorization", bearer}, {L"anthropic-beta", L"oauth-2025-04-20"}},
        "", 6000, cancelGroup);
    if (!resp) return std::nullopt;
    JsonObject usage{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(*resp), usage) || !usage) return std::nullopt;

    LocalReading r{L"claude-local", L"claude", L"Claude", L"可获取", L"Claude OAuth", -1.0, -1.0, nowSec, {}};
    auto addWin = [&](const wchar_t* key, const wchar_t* label, uint64_t mins, double& target) {
        auto wv = usage.TryLookup(key);
        if (!wv || wv.ValueType() != JsonValueType::Object) return;
        auto w = wv.GetObject();
        auto util = jsonNum(w, L"utilization");
        if (!util) return;
        const double left = 100.0 - std::clamp(*util, 0.0, 100.0);
        int64_t resetAt = 0;
        if (auto ts = parseStampSec(w.TryLookup(L"resets_at"))) resetAt = *ts;
        target = left;
        r.metrics.push_back({label, formatPercentLeft(left), resetAt, mins, left});
    };
    addWin(L"five_hour", L"5 小时", 300, r.fiveHour);
    addWin(L"seven_day", L"每周", 10080, r.weekly);
    return r.metrics.empty() ? std::nullopt : std::optional<LocalReading>(std::move(r));
}

LocalReading sampleClaude(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    if (auto oauth = sampleClaudeOAuth(nowSec, cancelGroup)) return *oauth;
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
    if (!root) return false;
    try {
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
        ai_quota::AntigravitySummaryAccumulator summaryAcc{};
        for (const auto& gv : groupsArr) {
            if (!gv || gv.ValueType() != JsonValueType::Object) continue;
            auto grp = gv.GetObject();
            auto gName = jsonStr(grp, L"displayName");
            if (gName.empty()) gName = jsonStr(grp, L"name");
            auto bv = grp.TryLookup(L"buckets");
            if (!bv || bv.ValueType() != JsonValueType::Array) continue;
            for (const auto& itemV : bv.GetArray()) {
                if (!itemV || itemV.ValueType() != JsonValueType::Object) continue;
                auto bk = itemV.GetObject();
                if (jsonBool(bk, L"disabled", false)) continue;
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
                // Antigravity 周额度仅关心 Gemini 分组，忽略 Claude / GPT 模型池；5h 亦优先统计 Gemini
                summaryAcc.observe(gName, bid, wm, left);
            }
        }
        r.fiveHour = summaryAcc.resolvedFiveHour();
        r.weekly = summaryAcc.resolvedWeekly();
    }
    if (r.metrics.empty()) {
        auto usVal = root.TryLookup(L"userStatus");
        if (usVal && usVal.ValueType() == JsonValueType::Object) {
            auto cmVal = usVal.GetObject().TryLookup(L"cascadeModelConfigData");
            if (cmVal && cmVal.ValueType() == JsonValueType::Object) {
                auto arrVal = cmVal.GetObject().TryLookup(L"clientModelConfigs");
                if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
                    double geminiMin = -1.0;
                    double fallbackMin = -1.0;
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
                        if (ai_quota::isAntigravityGeminiBucket(label, L"")) {
                            if (geminiMin < 0.0 || left < geminiMin) geminiMin = left;
                        } else if (!ai_quota::isAntigravityClaudeOrGptBucket(label, L"")) {
                            if (fallbackMin < 0.0 || left < fallbackMin) fallbackMin = left;
                        }
                    }
                    r.fiveHour = geminiMin >= 0.0 ? geminiMin : fallbackMin;
                }
            }
        }
    }
    return !r.metrics.empty();
    } catch (...) {
        return !r.metrics.empty();
    }
}

std::optional<LocalReading> readAntigravityCli(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    std::filesystem::path exe = findLocalCliExecutable(L"agy", false);
    if (exe.empty()) return std::nullopt;

    // 在独立空临时目录执行官方只读命令 `agy.exe -p /usage --output-format json`，零对话轮次、零 token 消耗
    std::error_code ec;
    auto tmpDir = std::filesystem::temp_directory_path(ec);
    if (ec || tmpDir.empty()) tmpDir = std::filesystem::path(envVar(L"TEMP"));
    auto workDir = tmpDir / (L"dotisle-agy-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(workDir, ec);
    struct DirCleanup {
        std::filesystem::path p;
        ~DirCleanup() { std::error_code e; if (!p.empty()) std::filesystem::remove_all(p, e); }
    } cleanup{workDir};

    // 构建严格按名称字典升序排列的 Unicode 环境变量块（Windows CreateProcessW CREATE_UNICODE_ENVIRONMENT 强制要求）
    std::vector<std::pair<std::wstring, std::wstring>> envEntries;
    if (LPWCH rawEnv = GetEnvironmentStringsW()) {
        const wchar_t* cur = rawEnv;
        while (*cur) {
            std::wstring entry(cur);
            cur += entry.size() + 1;
            auto eq = entry.find(L'=');
            if (eq == std::wstring::npos || eq == 0) continue;
            std::wstring key = entry.substr(0, eq);
            std::wstring keyUpper = key;
            for (auto& ch : keyUpper) ch = static_cast<wchar_t>(towupper(ch));
            if (keyUpper == L"OPENAI_API_KEY" || keyUpper == L"ANTHROPIC_API_KEY" ||
                keyUpper == L"GOOGLE_API_KEY" || keyUpper == L"GEMINI_API_KEY" ||
                keyUpper == L"AGY_CLI_DISABLE_AUTO_UPDATE" || keyUpper == L"CI" || keyUpper == L"BROWSER") {
                continue;
            }
            envEntries.emplace_back(std::move(key), std::move(entry));
        }
        FreeEnvironmentStringsW(rawEnv);
    }
    envEntries.emplace_back(L"AGY_CLI_DISABLE_AUTO_UPDATE", L"AGY_CLI_DISABLE_AUTO_UPDATE=true");
    envEntries.emplace_back(L"CI", L"CI=true");
    if (auto sr = envVar(L"SystemRoot"); !sr.empty()) {
        envEntries.emplace_back(L"BROWSER", L"BROWSER=" + sr + L"\\System32\\where.exe");
    }
    std::sort(envEntries.begin(), envEntries.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0;
    });
    std::wstring envBlock;
    for (const auto& [k, entry] : envEntries) {
        envBlock.append(entry);
        envBlock.push_back(L'\0');
    }
    envBlock.push_back(L'\0');

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    UniqueHandle outR, outW;
    if (!CreatePipe(outR.put(), outW.put(), &sa, 0)) return std::nullopt;
    SetHandleInformation(outR.get(), HANDLE_FLAG_INHERIT, 0);
    // GUI 子系统主程序无有效 stdin；必须将 stdin 与 stderr 重定向到 NUL，防止 stderr 日志污染 stdout JSON
    UniqueHandle nulIn(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    UniqueHandle nulErr(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nulIn ? nulIn.get() : nullptr;
    si.hStdOutput = outW.get();
    si.hStdError = nulErr ? nulErr.get() : outW.get();
    // 创建 Job Object（JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE），确保超时/取消或句柄释放时清理整棵子进程树
    UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &jeli, sizeof(jeli))) {
            job.reset();
        }
    }

    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\" -p /usage --output-format json";
    const DWORD createFlags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | (job ? CREATE_SUSPENDED : 0u);
    BOOL ok = CreateProcessW(
        exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
        createFlags,
        envBlock.data(), workDir.c_str(), &si, &pi);
    outW.reset();
    nulIn.reset();
    nulErr.reset();
    if (!ok) return std::nullopt;
    UniqueHandle proc(pi.hProcess);
    UniqueHandle thread(pi.hThread);
    if (job) {
        if (!AssignProcessToJobObject(job.get(), proc.get())) {
            job.reset();
        }
        ResumeThread(thread.get());
    }
    thread.reset();

    auto terminateChildTree = [&]() noexcept {
        if (job) {
            TerminateJobObject(job.get(), 1);
        }
        if (proc) {
            TerminateProcess(proc.get(), 1);
            WaitForSingleObject(proc.get(), 2000);
        }
    };

    std::string out;
    bool exitedNormally = false;
    bool cancelled = false;
    bool outputCapped = false;
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (GetTickCount64() < deadline) {
        if (cancelGroup && cancelGroup->isCancelled()) {
            cancelled = true;
            break;
        }
        DWORD avail = 0;
        if (!PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr)) {
            if (WaitForSingleObject(proc.get(), 0) == WAIT_OBJECT_0) exitedNormally = true;
            break;
        }
        if (avail == 0) {
            if (WaitForSingleObject(proc.get(), 50) == WAIT_OBJECT_0) {
                while (PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    char chunk[4096]; DWORD got = 0;
                    if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
                    out.append(chunk, got);
                    if (out.size() > 1024 * 1024) {
                        outputCapped = true;
                        break;
                    }
                }
                exitedNormally = true;
                break;
            }
            continue;
        }
        char chunk[4096]; DWORD got = 0;
        if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
        out.append(chunk, got);
        if (out.size() > 1024 * 1024) {
            outputCapped = true;
            break;
        }
    }
    outR.reset();
    if (!exitedNormally || cancelled || outputCapped) {
        if (WaitForSingleObject(proc.get(), 150) != WAIT_OBJECT_0) {
            terminateChildTree();
        }
    } else if (WaitForSingleObject(proc.get(), 150) != WAIT_OBJECT_0) {
        terminateChildTree();
    }
    job.reset();
    proc.reset();
    if (cancelled || (!exitedNormally && out.empty())) return std::nullopt;
    if (!exitedNormally) return std::nullopt;

    const auto start = out.find('{');
    const auto end = out.rfind('}');
    if (start == std::string::npos || end == std::string::npos || end <= start) return std::nullopt;
    JsonObject root{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(out.substr(start, end - start + 1)), root) || !root) return std::nullopt;
    if (auto status = jsonStr(root, L"status"); !status.empty() && status != L"SUCCESS") return std::nullopt;
    LocalReading r{L"antigravity-local", L"antigravity", L"Antigravity", L"可获取", L"agy CLI", -1.0, -1.0, nowSec, {}};
    if (parseAntigravityJson(root, r)) return r;
    return std::nullopt;
}

LocalReading sampleAntigravity(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    LocalReading blank{L"antigravity-local", L"antigravity", L"Antigravity", L"未找到 agy CLI 或未登录", L"", -1.0, -1.0, nowSec, {}};
    if (cancelGroup && cancelGroup->isCancelled()) return blank;
    // 优先执行权威只读 `agy -p /usage --output-format json`，直接获取全部模型分组（5 小时 & 每周）与精确重置时间
    if (auto cli = readAntigravityCli(nowSec, cancelGroup)) return *cli;
    auto up = envVar(L"USERPROFILE");
    if (!up.empty()) {
        std::error_code ec;
        auto daemonDir = std::filesystem::path(up) / L".gemini" / L"antigravity" / L"daemon";
        if (std::filesystem::is_directory(daemonDir, ec)) {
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
                if (auto pid = jsonNum(d, L"pid"); pid && *pid > 0 && !isProcessAlive(static_cast<DWORD>(*pid))) {
                    continue;
                }
                auto token = jsonStr(d, L"csrfToken");
                auto httpPort = jsonNum(d, L"httpPort");
                auto httpsPort = jsonNum(d, L"httpsPort");
                if (token.empty() || (!httpPort && !httpsPort)) continue;
                ++probed;

                std::vector<std::wstring> urls;
                if (httpPort && *httpPort > 0) {
                    urls.push_back(L"http://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/RetrieveUserQuotaSummary");
                    urls.push_back(L"http://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/GetUserStatus");
                }
                if (httpsPort && *httpsPort > 0) {
                    urls.push_back(L"https://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpsPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/RetrieveUserQuotaSummary");
                    urls.push_back(L"https://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpsPort)) +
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
                    LocalReading r{L"antigravity-local", L"antigravity", L"Antigravity", L"可获取", L"本机守护进程", -1.0, -1.0, nowSec, {}};
                    if (parseAntigravityJson(root, r)) return r;
                }
            }
        }
    }
    return blank;
}

std::optional<std::vector<uint8_t>> base64DecodeBytes(std::string_view input, bool urlSafe = false) {
    std::string norm(input);
    if (urlSafe) {
        for (char& ch : norm) {
            if (ch == '-') ch = '+';
            else if (ch == '_') ch = '/';
        }
        while (norm.size() % 4 != 0) norm.push_back('=');
    }
    DWORD outLen = 0;
    if (!CryptStringToBinaryA(norm.c_str(), static_cast<DWORD>(norm.size()), CRYPT_STRING_BASE64, nullptr, &outLen, nullptr, nullptr) || outLen == 0) {
        return std::nullopt;
    }
    std::vector<uint8_t> out(outLen);
    if (!CryptStringToBinaryA(norm.c_str(), static_cast<DWORD>(norm.size()), CRYPT_STRING_BASE64, out.data(), &outLen, nullptr, nullptr)) {
        return std::nullopt;
    }
    out.resize(outLen);
    return out;
}

std::optional<std::string> decryptCursorSafeStorage(const std::filesystem::path& cursorRoot, std::string_view encodedB64) {
    auto cipherBlob = base64DecodeBytes(encodedB64);
    if (!cipherBlob || cipherBlob->size() < 32 || cipherBlob->at(0) != 'v' || cipherBlob->at(1) != '1' || cipherBlob->at(2) != '0') {
        return std::nullopt;
    }
    auto rawOpt = readFileSharedBytes(cursorRoot / L"Local State", 4 * 1024 * 1024);
    if (!rawOpt) return std::nullopt;
    JsonObject stateObj{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(*rawOpt), stateObj) || !stateObj) return std::nullopt;
    auto osCrypt = stateObj.TryLookup(L"os_crypt");
    if (!osCrypt || osCrypt.ValueType() != JsonValueType::Object) return std::nullopt;
    auto encKeyW = jsonStr(osCrypt.GetObject(), L"encrypted_key");
    if (encKeyW.empty()) return std::nullopt;
    auto wrapped = base64DecodeBytes(wideToUtf8(encKeyW));
    if (!wrapped || wrapped->size() <= 5 || std::memcmp(wrapped->data(), "DPAPI", 5) != 0) return std::nullopt;

    DATA_BLOB inBlob{static_cast<DWORD>(wrapped->size() - 5), wrapped->data() + 5};
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return std::nullopt;
    }
    std::vector<uint8_t> aesKey(outBlob.pbData, outBlob.pbData + outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    if (aesKey.size() != 32) return std::nullopt;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    struct CngGuard {
        BCRYPT_ALG_HANDLE& a; BCRYPT_KEY_HANDLE& k; std::vector<uint8_t>& key;
        ~CngGuard() {
            if (k) BCryptDestroyKey(k);
            if (a) BCryptCloseAlgorithmProvider(a, 0);
            if (!key.empty()) SecureZeroMemory(key.data(), key.size());
        }
    } guard{hAlg, hKey, aesKey};

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return std::nullopt;
    if (BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
                          reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                          sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0) return std::nullopt;
    if (BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, aesKey.data(), static_cast<ULONG>(aesKey.size()), 0) != 0) {
        return std::nullopt;
    }

    const size_t cipherLen = cipherBlob->size() - 3 - 12 - 16;
    std::string plain(cipherLen, '\0');
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO authInfo;
    BCRYPT_INIT_AUTH_MODE_INFO(authInfo);
    authInfo.pbNonce = cipherBlob->data() + 3;
    authInfo.cbNonce = 12;
    authInfo.pbTag = cipherBlob->data() + cipherBlob->size() - 16;
    authInfo.cbTag = 16;
    ULONG outBytes = 0;
    if (BCryptDecrypt(hKey, cipherBlob->data() + 15, static_cast<ULONG>(cipherLen), &authInfo,
                      nullptr, 0, reinterpret_cast<PUCHAR>(plain.data()), static_cast<ULONG>(plain.size()), &outBytes, 0) != 0) {
        return std::nullopt;
    }
    plain.resize(outBytes);
    return plain;
}

/// 共享只读扫描 Cursor SQLite 文件（优先扫描 -wal 追加日志，再扫描主库 state.vscdb，零文件锁冲突）
std::optional<std::string> extractCursorAccessTokenFromFile(const std::filesystem::path& filePath) {
    auto bufOpt = readFileSharedBytes(filePath, 64 * 1024 * 1024);
    if (!bufOpt) return std::nullopt;
    const std::string& buf = *bufOpt;
    constexpr std::string_view kKey = "cursorAuth/accessToken";
    constexpr std::string_view kSafePrefix = "cursor-safe-storage:v1:";
    constexpr std::string_view kJwtPrefix = "eyJ";

    // 记录同一文件中所有有效命中，返回最后写入的那一条（WAL 追加日志中越靠后越新）
    std::optional<std::string> latest;
    size_t pos = 0;
    while ((pos = buf.find(kKey, pos)) != std::string::npos) {
        size_t scan = pos + kKey.size();
        const size_t limit = std::min(buf.size(), scan + 32);
        while (scan < limit) {
            const bool isSafe = (scan + kSafePrefix.size() <= buf.size()) &&
                                (buf.compare(scan, kSafePrefix.size(), kSafePrefix) == 0);
            const bool isJwt = !isSafe && (scan + kJwtPrefix.size() <= buf.size()) &&
                               (buf.compare(scan, kJwtPrefix.size(), kJwtPrefix) == 0);
            if (isSafe || isJwt) {
                size_t end = scan;
                while (end < buf.size() && end - scan < 4096) {
                    unsigned char ch = static_cast<unsigned char>(buf[end]);
                    if (std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_' || ch == '+' || ch == '/' || ch == '=' || ch == ':') {
                        ++end;
                    } else {
                        break;
                    }
                }
                if (end - scan >= 32) {
                    latest = buf.substr(scan, end - scan);
                    break;
                }
            }
            ++scan;
        }
        pos += kKey.size();
    }
    return latest;
}

std::optional<std::string> extractCursorAccessToken(const std::filesystem::path& dbPath) {
    auto walPath = dbPath;
    walPath += L"-wal";
    if (auto walTok = extractCursorAccessTokenFromFile(walPath)) return walTok;
    return extractCursorAccessTokenFromFile(dbPath);
}

LocalReading sampleCursor(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    LocalReading r{L"cursor-local", L"cursor", L"Cursor", L"未检测到 Cursor", L"", -1.0, -1.0, nowSec, {}};
    auto ap = envVar(L"APPDATA");
    if (ap.empty()) return r;
    std::error_code ec;
    auto cursorRoot = std::filesystem::path(ap) / L"Cursor";
    auto db = cursorRoot / L"User" / L"globalStorage" / L"state.vscdb";
    if (!std::filesystem::is_regular_file(db, ec)) return r;

    r.status = L"未读取到本机会话";
    r.plan = L"已找到工具";
    auto rawTok = extractCursorAccessToken(db);
    if (!rawTok) return r;
    std::string token = *rawTok;
    StringZeroGuard tokGuard{token};
    if (token.starts_with("cursor-safe-storage:v1:")) {
        auto dec = decryptCursorSafeStorage(cursorRoot, std::string_view(token).substr(23));
        if (!dec) {
            r.status = L"会话解密失败";
            return r;
        }
        token = std::move(*dec);
    }
    const auto dot1 = token.find('.');
    const auto dot2 = dot1 != std::string::npos ? token.find('.', dot1 + 1) : std::string::npos;
    if (dot1 == std::string::npos || dot2 == std::string::npos) {
        r.status = L"会话格式暂不支持";
        return r;
    }
    auto claimsBytes = base64DecodeBytes(std::string_view(token).substr(dot1 + 1, dot2 - dot1 - 1), true);
    if (!claimsBytes) return r;
    JsonObject claims{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(std::string_view(reinterpret_cast<const char*>(claimsBytes->data()), claimsBytes->size())), claims) || !claims) {
        return r;
    }
    if (auto exp = jsonNum(claims, L"exp"); exp && static_cast<int64_t>(*exp) <= nowSec + 60) {
        r.status = L"本机会话已过期";
        return r;
    }
    auto sub = jsonStr(claims, L"sub");
    if (auto pipe = sub.rfind(L'|'); pipe != std::wstring::npos) sub = sub.substr(pipe + 1);
    if (sub.empty()) return r;

    // 优先请求 Cursor 客户端官方实时接口 api2.cursor.sh/aiserver.v1.DashboardService/GetCurrentPeriodUsage
    // （网页旧接口 cursor.com/api/usage-summary 在新版订阅中可能返回 0% 的旧周期占位数据）
    std::wstring bearer = L"Bearer " + utf8ToWide(token);
    WStringZeroGuard bearerGuard{bearer};
    auto api2Resp = httpRequestOfficialHttps(
        L"https://api2.cursor.sh/aiserver.v1.DashboardService/GetCurrentPeriodUsage",
        L"POST",
        {
            {L"Authorization", bearer},
            {L"Content-Type", L"application/json"},
            {L"Connect-Protocol-Version", L"1"},
        },
        "{}", 8000, cancelGroup);
    if (api2Resp) {
        JsonObject doc{nullptr};
        if (JsonObject::TryParse(utf8ToWide(*api2Resp), doc) && doc) {
            int64_t resetAt = 0;
            if (auto ts = parseStampSec(doc.TryLookup(L"billingCycleEnd"))) resetAt = *ts;
            auto puVal = doc.TryLookup(L"planUsage");
            if (puVal && puVal.ValueType() == JsonValueType::Object && jsonBool(doc, L"enabled", true)) {
                auto pu = puVal.GetObject();
                r.plan = L"Cursor Pro";
                auto addPct = [&](const wchar_t* key, const wchar_t* label) {
                    if (auto used = jsonNum(pu, key); used && *used >= 0.0) {
                        const double left = std::clamp(100.0 - *used, 0.0, 100.0);
                        r.metrics.push_back({label, formatPercentLeft(left), resetAt, 43200, left});
                        if (r.weekly < 0.0) r.weekly = left;
                        if (r.fiveHour < 0.0) r.fiveHour = left;
                    }
                };
                addPct(L"totalPercentUsed", L"套餐总额度");
                addPct(L"autoPercentUsed", L"Auto");
                addPct(L"apiPercentUsed", L"API 模型");
                if (!r.metrics.empty()) {
                    r.status = L"可获取";
                    return r;
                }
            }
        }
    }

    // 回退网页版 usage-summary 接口
    std::wstring cookie = L"WorkosCursorSessionToken=" + sub + L"%3A%3A" + utf8ToWide(token);
    WStringZeroGuard cookieGuard{cookie};
    auto summaryResp = httpRequestOfficialHttps(
        L"https://cursor.com/api/usage-summary", L"GET", {{L"Cookie", cookie}}, "", 8000, cancelGroup);
    if (!summaryResp) {
        r.status = L"查询超时或网络受限";
        return r;
    }
    JsonObject summary{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(*summaryResp), summary) || !summary) return r;
    auto ind = summary.TryLookup(L"individualUsage");
    if (!ind || ind.ValueType() != JsonValueType::Object) return r;
    auto planVal = ind.GetObject().TryLookup(L"plan");
    if (!planVal || planVal.ValueType() != JsonValueType::Object) return r;
    auto planObj = planVal.GetObject();
    if (!jsonBool(planObj, L"enabled", false)) {
        r.status = L"无可用订阅套餐";
        return r;
    }

    int64_t resetAt = 0;
    if (auto ts = parseStampSec(summary.TryLookup(L"billingCycleEnd"))) resetAt = *ts;
    auto membership = jsonStr(summary, L"membershipType");
    r.plan = membership.empty() ? L"Pro" : membership;
    for (const auto& [fieldKey, label] : std::array<std::pair<const wchar_t*, const wchar_t*>, 3>{{
             {L"totalPercentUsed", L"套餐总额度"},
             {L"autoPercentUsed", L"Auto"},
             {L"apiPercentUsed", L"API 模型"},
         }}) {
        if (auto used = jsonNum(planObj, fieldKey); used && *used >= 0.0) {
            const double left = std::clamp(100.0 - *used, 0.0, 100.0);
            r.metrics.push_back({label, formatPercentLeft(left), resetAt, 43200, left});
            if (r.weekly < 0.0) r.weekly = left;
            if (r.fiveHour < 0.0) r.fiveHour = left;
        }
    }
    if (!r.metrics.empty()) r.status = L"可获取";
    return r;
}

// ---------- 3b. Google Gemini CLI 本机 OAuth 实时配额读取 ----------

LocalReading sampleGemini(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    LocalReading r{L"gemini-local", L"gemini", L"Gemini CLI", L"等待检测", L"", -1.0, -1.0, nowSec, {}};
    auto up = envVar(L"USERPROFILE");
    if (up.empty()) {
        r.status = L"未找到用户目录";
        return r;
    }
    auto raw = readFileSharedBytes(std::filesystem::path(up) / L".gemini" / L"oauth_creds.json", 256 * 1024);
    if (!raw) {
        r.status = L"未登录 Gemini CLI";
        return r;
    }
    StringZeroGuard rawGuard{*raw};
    JsonObject doc{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(*raw), doc) || !doc) {
        r.status = L"本机凭据格式异常";
        return r;
    }
    if (auto exp = parseStampSec(doc.TryLookup(L"expiry_date")); exp && *exp <= nowSec + 30) {
        r.status = L"本机 OAuth 凭据已过期，请重新登录 Gemini CLI";
        return r;
    }
    std::wstring token = jsonStr(doc, L"access_token");
    WStringZeroGuard tokGuard{token};
    if (token.empty()) {
        r.status = L"未找到 Gemini OAuth 令牌";
        return r;
    }
    std::wstring bearer = L"Bearer " + token;
    WStringZeroGuard bearerGuard{bearer};
    auto resp = httpRequestOfficialHttps(
        L"https://cloudcode-pa.googleapis.com/v1internal:retrieveUserQuota",
        L"POST",
        {{L"Authorization", bearer}, {L"Content-Type", L"application/json"}},
        "{}", 5000, cancelGroup);
    if (!resp) {
        r.status = L"请求失败";
        return r;
    }
    auto parsed = ai_quota_parse::parseGeminiQuotaJson(*resp, nowSec);
    if (!parsed || parsed->metrics.empty()) {
        r.status = L"配额暂不可用";
        return r;
    }
    r.status = L"可获取";
    r.plan = L"Gemini OAuth";
    r.fiveHour = parsed->fiveHour;
    r.weekly = parsed->weekly;
    for (const auto& m : parsed->metrics) {
        r.metrics.push_back({utf8ToWide(m.label), utf8ToWide(m.value), m.resetAt, m.window, m.remaining});
    }
    return r;
}

// ---------- 3c. GitHub Copilot 本机 OAuth 配额读取 ----------

LocalReading sampleCopilot(int64_t nowSec, calendar::CancelGroup* cancelGroup) {
    LocalReading r{L"copilot-local", L"copilot", L"GitHub Copilot", L"等待检测", L"", -1.0, -1.0, nowSec, {}};
    std::wstring token;
    WStringZeroGuard tokGuard{token};
    auto extractTokenFromFile = [&](const std::filesystem::path& p) -> bool {
        auto raw = readFileSharedBytes(p, 256 * 1024);
        if (!raw) return false;
        StringZeroGuard rawGuard{*raw};
        JsonObject doc{nullptr};
        if (!JsonObject::TryParse(utf8ToWide(*raw), doc) || !doc) return false;
        for (const auto& kv : doc) {
            if (!kv.Value() || kv.Value().ValueType() != JsonValueType::Object) continue;
            auto candidate = jsonStr(kv.Value().GetObject(), L"oauth_token");
            if (!candidate.empty()) {
                token = std::move(candidate);
                return true;
            }
        }
        return false;
    };
    const auto localApp = envVar(L"LOCALAPPDATA");
    const auto userProf = envVar(L"USERPROFILE");
    bool found = false;
    if (!localApp.empty()) {
        const auto dir = std::filesystem::path(localApp) / L"github-copilot";
        found = extractTokenFromFile(dir / L"apps.json") || extractTokenFromFile(dir / L"hosts.json");
    }
    if (!found && !userProf.empty()) {
        const auto dir = std::filesystem::path(userProf) / L".config" / L"github-copilot";
        found = extractTokenFromFile(dir / L"apps.json") || extractTokenFromFile(dir / L"hosts.json");
    }
    if (!found || token.empty()) {
        r.status = L"未检测到 Copilot 本机登录态";
        return r;
    }
    std::wstring auth = L"token " + token;
    WStringZeroGuard authGuard{auth};
    auto resp = httpRequestOfficialHttps(
        L"https://api.github.com/copilot_internal/user",
        L"GET",
        {{L"Authorization", auth}, {L"Accept", L"application/json"}},
        "", 5000, cancelGroup);
    if (!resp) {
        r.status = L"请求失败";
        return r;
    }
    auto parsed = ai_quota_parse::parseCopilotQuotaJson(*resp, nowSec);
    if (!parsed || parsed->metrics.empty()) {
        r.status = L"配额暂不可用";
        return r;
    }
    r.status = L"可获取";
    r.plan = L"Copilot";
    r.fiveHour = parsed->fiveHour;
    r.weekly = parsed->weekly;
    for (const auto& m : parsed->metrics) {
        r.metrics.push_back({utf8ToWide(m.label), utf8ToWide(m.value), m.resetAt, m.window, m.remaining});
    }
    return r;
}

// ---------- 3d. 本机环回聚合服务桥接（作为 Hook 主动拉取补充，兼容标准 /v1/limits 与数组窗口协议） ----------

constexpr const wchar_t* kDefaultLocalBridgeUrl = L"http://127.0.0.1:6736/v1/limits";

std::vector<LocalReading> sampleLocalBridge(const std::wstring& customUrl, int64_t nowSec,
                                            calendar::CancelGroup* cancelGroup) {
    std::vector<LocalReading> out;
    const std::wstring targetRaw = customUrl.empty() ? std::wstring(kDefaultLocalBridgeUrl) : customUrl;
    const auto urlRes = ai_quota_parse::validateLoopbackBridgeUrl(wideToUtf8(targetRaw));
    if (!urlRes.ok) {
        out.push_back(LocalReading{L"local-bridge", L"local-bridge", L"本机聚合服务",
                                   L"仅允许本机环回地址（127.0.0.1 / localhost）", L"", -1.0, -1.0, nowSec, {}});
        return out;
    }
    auto resp = httpRequestLocalDaemon(
        utf8ToWide(urlRes.normalizedUrl), L"GET", {{L"Accept", L"application/json"}}, "", false, 1800, cancelGroup);
    if (!resp) {
        out.push_back(LocalReading{L"local-bridge", L"local-bridge", L"本机聚合服务",
                                   L"未检测到本机聚合端口（默认 127.0.0.1:6736）", L"", -1.0, -1.0, nowSec, {}});
        return out;
    }
    auto parsed = ai_quota_parse::parseLocalBridgeLimitsJson(*resp, nowSec);
    if (parsed.empty()) {
        out.push_back(LocalReading{L"local-bridge", L"local-bridge", L"本机聚合服务",
                                   L"已连接，暂未返回有效配额数据", L"", -1.0, -1.0, nowSec, {}});
        return out;
    }
    for (const auto& br : parsed) {
        LocalReading lr{
            utf8ToWide(br.id),
            utf8ToWide(br.provider),
            utf8ToWide(br.name),
            L"已连接（桥接）",
            utf8ToWide(br.plan),
            br.fiveHour,
            br.weekly,
            nowSec,
            {},
        };
        for (const auto& m : br.metrics) {
            lr.metrics.push_back({utf8ToWide(m.label), utf8ToWide(m.value), m.resetAt, m.window, m.remaining});
        }
        out.push_back(std::move(lr));
    }
    return out;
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

    if (provider == L"glm-cn" || provider == L"glm-global") {
        const std::wstring endpoint = (provider == L"glm-global")
            ? L"https://api.z.ai/api/monitor/usage/quota/limit"
            : L"https://open.bigmodel.cn/api/monitor/usage/quota/limit";
        auto resp = httpRequestExternalSecure(endpoint, L"GET", {{L"Authorization", bearer}}, "", 3500, cancelGroup);
        if (resp) {
            if (auto parsed = ai_quota_parse::parseGlmQuotaJson(*resp, nowSec); parsed && !parsed->metrics.empty()) {
                r.fiveHour = parsed->fiveHour;
                r.weekly = parsed->weekly;
                for (const auto& m : parsed->metrics) {
                    r.metrics.push_back({utf8ToWide(m.label), utf8ToWide(m.value), m.resetAt, m.window, m.remaining});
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
        for (auto& pj : nextJob.profiles) {
            secureZeroWString(pj.legacyPlaintextToken);
        }
        nextJob.profiles.clear();
    }
    cancelGroup.cancel();
    cv.notify_all();
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
}

size_t AiQuotaMonitor::ingestBridgePayload(std::string_view rawJson, int64_t nowSec) {
    auto parsed = ai_quota_parse::parseLocalBridgeLimitsJson(rawJson, nowSec);
    if (parsed.empty()) return 0;

    std::lock_guard lock(mutex);
    constexpr int64_t kPushTtlSec = 900; // 15 分钟自动过期
    std::erase_if(pushedReadings, [&](const Reading& r) { return nowSec - r.sampledAt > kPushTtlSec; });

    for (const auto& br : parsed) {
        Reading r{
            utf8ToWide(br.id),
            utf8ToWide(br.provider),
            utf8ToWide(br.name),
            L"已连接（推送）",
            utf8ToWide(br.plan),
            br.fiveHour,
            br.weekly,
            nowSec,
            {},
        };
        for (const auto& m : br.metrics) {
            r.metrics.push_back({utf8ToWide(m.label), utf8ToWide(m.value), m.resetAt, m.window, m.remaining});
            if (m.remaining >= 0.0) {
                history.push_back(HistoryPoint{nowSec, r.provider, utf8ToWide(m.label), m.remaining, m.resetAt});
            }
        }
        std::erase_if(pushedReadings, [&](const Reading& cur) { return cur.id == r.id; });
        pushedReadings.push_back(std::move(r));
    }
    if (pushedReadings.size() > 24) {
        pushedReadings.erase(pushedReadings.begin(), pushedReadings.begin() + static_cast<ptrdiff_t>(pushedReadings.size() - 24));
    }
    if (history.size() > 240) {
        history.erase(history.begin(), history.begin() + static_cast<ptrdiff_t>(history.size() - 240));
    }
    if (!lastValidSummary.available) {
        for (const auto& r : pushedReadings) {
            double pct = r.fiveHour >= 0.0 ? r.fiveHour : r.weekly;
            if (pct >= 0.0) {
                lastConfigured = true;
                consecutiveFailures = 0;
                lastValidSummary.configured = true;
                lastValidSummary.available = true;
                lastValidSummary.provider = r.provider;
                lastValidSummary.name = r.name.empty() ? r.provider : r.name;
                lastValidSummary.remainingPct = static_cast<int>(std::clamp(std::lround(pct), 0l, 100l));
                break;
            }
        }
    }
    stateRev.fetch_add(1, std::memory_order_release);
    return parsed.size();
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
    auto clearJobSecrets = [](Job& target) noexcept {
        for (auto& pj : target.profiles) {
            secureZeroWString(pj.legacyPlaintextToken);
        }
        target.profiles.clear();
    };
    bool enabled = jsonBool(settingsObj, L"enabled", false);
    if (!enabled) {
        std::lock_guard lock(mutex);
        readings.clear();
        clearJobSecrets(nextJob);
        nextJob.enabled = false;
        pending.store(false, std::memory_order_release);
        stateRev.fetch_add(1, std::memory_order_release);
        return;
    }
    int64_t nowSec = unixNowSec();
    {
        std::lock_guard lock(mutex);
        if (!force && (pending.load(std::memory_order_acquire) || (nowSec - lastPollSec < 60))) return;
    }

    Job job;
    job.enabled = true;
    job.codex = jsonBool(settingsObj, L"codex", false);
    job.claude = jsonBool(settingsObj, L"claude", false);
    job.antigravity = jsonBool(settingsObj, L"antigravity", false);
    job.cursor = jsonBool(settingsObj, L"cursor", false);
    job.gemini = jsonBool(settingsObj, L"gemini", false);
    job.copilot = jsonBool(settingsObj, L"copilot", false);
    job.localBridge = jsonBool(settingsObj, L"localBridge", false);
    job.localBridgeUrl = jsonStr(settingsObj, L"localBridgeUrl");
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
        if (!force && (pending.load(std::memory_order_acquire) || (nowSec - lastPollSec < 60))) {
            clearJobSecrets(job);
            return;
        }
        clearJobSecrets(nextJob);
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
            if (stopping || stop.stop_requested()) {
                for (auto& pj : nextJob.profiles) {
                    secureZeroWString(pj.legacyPlaintextToken);
                }
                nextJob.profiles.clear();
                break;
            }
            const uint64_t takenGen = nextJob.gen;
            job = std::move(nextJob);
            nextJob.profiles.clear();
            nextJob.gen = takenGen;
            doneGen = takenGen;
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
            if (job.claude && !stop.stop_requested()) fresh.push_back(convert(sampleClaude(nowSec, &cancelGroup)));
            if (job.antigravity && !stop.stop_requested()) fresh.push_back(convert(sampleAntigravity(nowSec, &cancelGroup)));
            if (job.cursor && !stop.stop_requested()) fresh.push_back(convert(sampleCursor(nowSec, &cancelGroup)));
            if (job.gemini && !stop.stop_requested()) fresh.push_back(convert(sampleGemini(nowSec, &cancelGroup)));
            if (job.copilot && !stop.stop_requested()) fresh.push_back(convert(sampleCopilot(nowSec, &cancelGroup)));
            for (auto& pj : job.profiles) {
                if (stop.stop_requested()) {
                    secureZeroWString(pj.legacyPlaintextToken);
                    continue;
                }
                fresh.push_back(convert(sampleExternalProfile(
                    pj.id, pj.provider, pj.site, pj.name, pj.legacyPlaintextToken, job.dataDir, nowSec, &cancelGroup)));
                secureZeroWString(pj.legacyPlaintextToken);
            }
            if (job.localBridge && !stop.stop_requested()) {
                std::set<std::wstring> nativeProviders;
                for (const auto& existing : fresh) {
                    if (!existing.metrics.empty()) nativeProviders.insert(existing.provider);
                }
                for (const auto& br : sampleLocalBridge(job.localBridgeUrl, nowSec, &cancelGroup)) {
                    if (br.provider != L"local-bridge" && nativeProviders.contains(br.provider)) {
                        continue;
                    }
                    fresh.push_back(convert(br));
                }
            }
        }
        for (auto& pj : job.profiles) {
            secureZeroWString(pj.legacyPlaintextToken);
        }
        {
            std::lock_guard lock(mutex);
            if (job.gen == latestGen) {
                const bool configured = job.enabled &&
                    (job.codex || job.claude || job.antigravity || job.cursor ||
                     job.gemini || job.copilot || job.localBridge ||
                     !job.profiles.empty() || !pushedReadings.empty());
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
                // 记录真实历史采样点（供控制中心时间轴轨道绘制真实余量曲线）
                for (const auto& r : fresh) {
                    for (const auto& m : r.metrics) {
                        if (m.remaining >= 0.0) {
                            history.push_back(HistoryPoint{nowSec, r.provider, m.label, m.remaining, m.resetAt});
                        }
                    }
                }
                if (history.size() > 240) {
                    history.erase(history.begin(), history.begin() + static_cast<ptrdiff_t>(history.size() - 240));
                }
                readings = std::move(fresh);
                pending.store(false, std::memory_order_release);
                stateRev.fetch_add(1, std::memory_order_release);
            }
        }
    }
    if (SUCCEEDED(hr)) RoUninitialize();
}

AiQuotaMonitor::Object AiQuotaMonitor::detectLocalToolsJson() {
    Object out;
    std::error_code ec;
    const auto localApp = envVar(L"LOCALAPPDATA").empty() ? std::filesystem::path{} : std::filesystem::path(envVar(L"LOCALAPPDATA"));
    auto hasAnyFile = [&](std::initializer_list<std::filesystem::path> paths) {
        for (const auto& p : paths) {
            if (!p.empty() && std::filesystem::is_regular_file(p, ec)) return true;
        }
        return false;
    };
    auto put = [&](const wchar_t* id, const std::filesystem::path& p, bool existsOverride = false) {
        Object info;
        const bool found = existsOverride || !p.empty();
        info.SetNamedValue(L"installed", JsonValue::CreateBooleanValue(found));
        if (!p.empty()) info.SetNamedValue(L"path", JsonValue::CreateStringValue(p.wstring()));
        out.SetNamedValue(id, info);
    };
    put(L"antigravity", findLocalCliExecutable(L"agy", false),
        !localApp.empty() && hasAnyFile({localApp / L"Programs" / L"antigravity" / L"Antigravity.exe",
                                         localApp / L"Programs" / L"Antigravity" / L"Antigravity.exe"}));
    put(L"codex", findLocalCliExecutable(L"codex", true));
    const auto cursorDb = envVar(L"APPDATA").empty()
                              ? std::filesystem::path{}
                              : (std::filesystem::path(envVar(L"APPDATA")) / L"Cursor" / L"User" / L"globalStorage" / L"state.vscdb");
    put(L"cursor", findLocalCliExecutable(L"cursor", true),
        (!cursorDb.empty() && std::filesystem::is_regular_file(cursorDb, ec)) ||
        (!localApp.empty() && hasAnyFile({localApp / L"Programs" / L"cursor" / L"Cursor.exe",
                                          localApp / L"Programs" / L"Cursor" / L"Cursor.exe"})));
    const auto claudeDir = envVar(L"USERPROFILE").empty() ? std::filesystem::path{} : (std::filesystem::path(envVar(L"USERPROFILE")) / L".claude");
    put(L"claude", findLocalCliExecutable(L"claude", true), !claudeDir.empty() && std::filesystem::is_directory(claudeDir, ec));
    const auto userProf = envVar(L"USERPROFILE").empty() ? std::filesystem::path{} : std::filesystem::path(envVar(L"USERPROFILE"));
    put(L"gemini", findLocalCliExecutable(L"gemini", true),
        !userProf.empty() && hasAnyFile({userProf / L".gemini" / L"oauth_creds.json"}));
    put(L"copilot", std::filesystem::path{},
        (!localApp.empty() && hasAnyFile({localApp / L"github-copilot" / L"apps.json", localApp / L"github-copilot" / L"hosts.json"})) ||
        (!userProf.empty() && hasAnyFile({userProf / L".config" / L"github-copilot" / L"apps.json", userProf / L".config" / L"github-copilot" / L"hosts.json"})));
    put(L"local-bridge", std::filesystem::path{}, true);
    put(L"opencode", findLocalCliExecutable(L"opencode", true),
        !localApp.empty() && hasAnyFile({localApp / L"Programs" / L"OpenCode" / L"OpenCode.exe"}));
    put(L"qoder", findLocalCliExecutable(L"qoder", true),
        !localApp.empty() && hasAnyFile({localApp / L"Programs" / L"Qoder" / L"Qoder.exe"}));
    put(L"trae", findLocalCliExecutable(L"trae", true),
        !localApp.empty() && hasAnyFile({localApp / L"Programs" / L"Trae" / L"Trae.exe",
                                         localApp / L"Programs" / L"Trae CN" / L"Trae CN.exe"}));
    put(L"codebuddy", findLocalCliExecutable(L"codebuddy", true),
        !localApp.empty() && hasAnyFile({localApp / L"Programs" / L"CodeBuddy" / L"CodeBuddy.exe"}));
    return out;
}

AiQuotaMonitor::Object AiQuotaMonitor::snapshot(const Object& settingsObj, const Array& profilesArr,
                                                const std::filesystem::path& dataDir) {
    // 归一化 settings 缺省字段（使用类型安全读取，防 WinRT JsonObject 类型不匹配抛异常）
    const bool enabled = jsonBool(settingsObj, L"enabled", false);
    Object s;
    s.SetNamedValue(L"enabled", JsonValue::CreateBooleanValue(enabled));
    s.SetNamedValue(L"codex", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"codex", false)));
    s.SetNamedValue(L"claude", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"claude", false)));
    s.SetNamedValue(L"antigravity", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"antigravity", false)));
    s.SetNamedValue(L"cursor", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"cursor", false)));
    s.SetNamedValue(L"gemini", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"gemini", false)));
    s.SetNamedValue(L"copilot", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"copilot", false)));
    s.SetNamedValue(L"localBridge", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"localBridge", false)));
    auto bridgeUrl = settingsObj ? jsonStr(settingsObj, L"localBridgeUrl") : L"";
    if (!bridgeUrl.empty()) {
        s.SetNamedValue(L"localBridgeUrl", JsonValue::CreateStringValue(bridgeUrl));
    }
    s.SetNamedValue(L"codexQuestions", JsonValue::CreateBooleanValue(jsonBool(settingsObj, L"codexQuestions", false)));
    s.SetNamedValue(L"fiveHour", JsonValue::CreateNumberValue(jsonNumOr(settingsObj, L"fiveHour", 20.0)));
    s.SetNamedValue(L"weekly", JsonValue::CreateNumberValue(jsonNumOr(settingsObj, L"weekly", 10.0)));
    auto cur = settingsObj ? jsonStr(settingsObj, L"relayCurrency") : L"";
    if (cur != L"USD" && cur != L"CNY" && cur != L"POINTS") cur = L"USD";
    s.SetNamedValue(L"relayCurrency", JsonValue::CreateStringValue(cur));

    // 若已启用且距离上次刷新 >= 60s，后台静默触发周期刷新
    if (enabled) {
        triggerRefresh(s, profilesArr, dataDir, false);
    }

    Object out;
    out.SetNamedValue(L"settings", s);
    Array rArr;
    Array hArr;
    {
        std::lock_guard lock(mutex);
        const int64_t nowSec = unixNowSec();
        constexpr int64_t kPushTtlSec = 900;
        std::set<std::wstring> coveredProviders;
        for (const auto& r : readings) {
            if (!r.metrics.empty()) coveredProviders.insert(r.provider);
            rArr.Append(readingToJson(r));
        }
        for (const auto& pr : pushedReadings) {
            if (nowSec - pr.sampledAt > kPushTtlSec) continue;
            if (coveredProviders.contains(pr.provider)) continue;
            rArr.Append(readingToJson(pr));
        }
        for (const auto& pt : history) {
            Object ho;
            ho.SetNamedValue(L"at", JsonValue::CreateNumberValue(static_cast<double>(pt.at)));
            ho.SetNamedValue(L"provider", JsonValue::CreateStringValue(pt.provider));
            ho.SetNamedValue(L"label", JsonValue::CreateStringValue(pt.label));
            ho.SetNamedValue(L"remaining", JsonValue::CreateNumberValue(pt.remaining));
            if (pt.resetAt > 0) ho.SetNamedValue(L"resetAt", JsonValue::CreateNumberValue(static_cast<double>(pt.resetAt)));
            hArr.Append(ho);
        }
    }
    const bool isPending = pending.load(std::memory_order_acquire);
    out.SetNamedValue(L"readings", rArr);
    out.SetNamedValue(L"history", hArr);
    out.SetNamedValue(L"detectedTools", detectLocalToolsJson());
    out.SetNamedValue(L"pending", JsonValue::CreateBooleanValue(isPending));
    out.SetNamedValue(L"status", JsonValue::CreateStringValue(!enabled ? L"未启用" : (isPending ? L"正在读取…" : L"就绪")));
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
