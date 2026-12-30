#pragma once
// Windows WinHTTP 安全下载与手工重定向实现（禁止自动重定向，每一跳发请求前强制白名单校验）。
#ifdef _WIN32

#include "calendar_winhttp_guard.h"
#include "dotisle_version.h"
#include "updater_security.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace island {

inline constexpr int kMaxUpdaterRedirects = 8;

struct UpdaterWinHttpHandle {
    HINTERNET h = nullptr;
    UpdaterWinHttpHandle() = default;
    explicit UpdaterWinHttpHandle(HINTERNET handle) : h(handle) {}
    ~UpdaterWinHttpHandle() {
        if (h) WinHttpCloseHandle(h);
    }
    UpdaterWinHttpHandle(const UpdaterWinHttpHandle&) = delete;
    UpdaterWinHttpHandle& operator=(const UpdaterWinHttpHandle&) = delete;
    operator HINTERNET() const { return h; }
};

struct UpdaterWinHttpCloseOp {
    bool operator()(HINTERNET h) const noexcept {
        return WinHttpCloseHandle(h) != FALSE;
    }
};

using UpdaterWinHttpAsyncContext = calendar::AsyncRequestCoordinator<HINTERNET, UpdaterWinHttpCloseOp>;

struct UpdaterAsyncCloser {
    std::shared_ptr<UpdaterWinHttpAsyncContext> ctx;
    ~UpdaterAsyncCloser() {
        if (ctx) {
            ctx->requestClose();
            ctx->waitForHandleClosing();
        }
    }
};

inline void CALLBACK updaterWinHttpAsyncCallback(
    HINTERNET /*hInternet*/,
    DWORD_PTR dwContext,
    DWORD dwInternetStatus,
    LPVOID lpvStatusInformation,
    DWORD dwStatusInformationLength) {
    if (dwContext == 0) return;
    auto* holder = reinterpret_cast<std::shared_ptr<UpdaterWinHttpAsyncContext>*>(dwContext);
    if (!holder || !(*holder)) return;
    std::shared_ptr<UpdaterWinHttpAsyncContext> ctx = *holder;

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
        std::unique_ptr<std::shared_ptr<UpdaterWinHttpAsyncContext>> ownedHolder(holder);
        ctx->onHandleClosing();
        break;
    }
    default:
        break;
    }
}

inline bool updaterParseUrl(const std::wstring& url, std::wstring& host, INTERNET_PORT& port, std::wstring& path,
                            bool& isHttps, bool allowLoopbackHttp = false) {
    if (!isAllowedUpdaterUrl(url, allowLoopbackHttp)) return false;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[kMaxUpdaterUrlLength + 1]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = ARRAYSIZE(hostBuf);
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = ARRAYSIZE(pathBuf);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return false;
    host = hostBuf;
    port = uc.nPort;
    path = pathBuf;
    if (path.empty()) path = L"/";
    isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    if (!isHttps) {
        if (!allowLoopbackHttp || uc.nScheme != INTERNET_SCHEME_HTTP || host != L"127.0.0.1") return false;
    }
    return !host.empty();
}

inline bool updaterHttpGetBytes(const std::wstring& url, std::string& body, size_t maxBytes, std::wstring& err,
                                const std::atomic<bool>* cancel = nullptr,
                                const std::function<void(uint64_t, uint64_t)>& progress = nullptr,
                                const std::filesystem::path* saveToFile = nullptr,
                                std::wstring* resolvedUrl = nullptr,
                                bool allowLoopbackHttp = false,
                                calendar::CancelGroup* cancelGroup = nullptr) {
    auto isCancelled = [&]() -> bool {
        return (cancel && cancel->load(std::memory_order_acquire)) ||
               (cancelGroup && cancelGroup->isCancelled());
    };
    if (isCancelled()) {
        err = L"更新已取消";
        return false;
    }

    const DWORD accessType = allowLoopbackHttp ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    UpdaterWinHttpHandle session(
        WinHttpOpen(L"DotIsle-Updater/" DOTISLE_VERSION_WSTR, accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!session) {
        err = L"无法初始化网络会话";
        return false;
    }
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);

    std::wstring currentUrl = url;
    for (int hop = 0; hop <= kMaxUpdaterRedirects; ++hop) {
        if (isCancelled()) {
            err = L"更新已取消";
            return false;
        }

        std::wstring host, path;
        INTERNET_PORT port = 0;
        bool isHttps = true;
        if (!updaterParseUrl(currentUrl, host, port, path, isHttps, allowLoopbackHttp)) {
            err = (hop == 0) ? L"更新地址无效或不在安全白名单内" : L"更新源重定向目标不在安全白名单内";
            return false;
        }

        UpdaterWinHttpHandle connect(WinHttpConnect(session, host.c_str(), port, 0));
        if (!connect) {
            err = L"无法连接更新服务器";
            return false;
        }

        const DWORD flags = isHttps ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET rawReq = WinHttpOpenRequest(connect, resolvedUrl ? L"HEAD" : L"GET", path.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!rawReq) {
            err = L"无法创建网络请求";
            return false;
        }

        // 彻底禁用 WinHTTP 自动重定向，确保跨源/降级跳转在连接建立前即被拦截。
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(rawReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy))) {
            WinHttpCloseHandle(rawReq);
            err = L"无法配置安全重定向策略";
            return false;
        }

        auto ctx = std::make_shared<UpdaterWinHttpAsyncContext>(rawReq, UpdaterWinHttpCloseOp{});
        auto* callbackHolder = new std::shared_ptr<UpdaterWinHttpAsyncContext>(ctx);
        DWORD_PTR dwCtx = reinterpret_cast<DWORD_PTR>(callbackHolder);
        if (!WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &dwCtx, sizeof(dwCtx))) {
            delete callbackHolder;
            WinHttpCloseHandle(rawReq);
            err = L"无法初始化网络请求上下文";
            return false;
        }
        const DWORD cbFlags = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;
        if (WinHttpSetStatusCallback(rawReq, updaterWinHttpAsyncCallback, cbFlags, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
            DWORD_PTR zeroCtx = 0;
            WinHttpSetOption(rawReq, WINHTTP_OPTION_CONTEXT_VALUE, &zeroCtx, sizeof(zeroCtx));
            delete callbackHolder;
            WinHttpCloseHandle(rawReq);
            err = L"无法注册异步网络状态回调";
            return false;
        }

        // buf 声明在 UpdaterAsyncCloser 之前，确保异步读缓冲区在 HANDLE_CLOSING 排空后才释放
        std::vector<char> buf;
        UpdaterAsyncCloser closer{ctx};
        calendar::CancelGroup::ScopedRegistration cancelReg(cancelGroup, [weakCtx = std::weak_ptr<UpdaterWinHttpAsyncContext>(ctx)] {
            if (auto c = weakCtx.lock()) {
                c->onCancelled();
            }
        });
        if (!cancelReg.registered() || isCancelled()) {
            err = L"更新已取消";
            return false;
        }

        const wchar_t* hdrs =
            L"Accept: application/vnd.github+json, application/json, */*\r\nUser-Agent: DotIsle-Updater/" DOTISLE_VERSION_WSTR L"\r\n";
        ctx->prepareStage(calendar::AsyncWinHttpStage::SendComplete);
        const bool sendStarted = ctx->withHandle([&](HINTERNET h) {
            return WinHttpSendRequest(h, hdrs, static_cast<DWORD>(wcslen(hdrs)), WINHTTP_NO_REQUEST_DATA, 0, 0, dwCtx) != FALSE;
        });
        if (!sendStarted) {
            err = (ctx->isCancelled() || isCancelled()) ? L"更新已取消" : L"连接更新源超时或失败";
            return false;
        }
        const auto sendRes = ctx->waitForStage();
        if (sendRes.cancelled || isCancelled()) {
            err = L"更新已取消";
            return false;
        }
        if (!sendRes.completed) {
            err = L"连接更新源超时或失败";
            return false;
        }

        ctx->prepareStage(calendar::AsyncWinHttpStage::HeadersAvailable);
        const bool recvStarted = ctx->withHandle([](HINTERNET h) {
            return WinHttpReceiveResponse(h, nullptr) != FALSE;
        });
        if (!recvStarted) {
            err = (ctx->isCancelled() || isCancelled()) ? L"更新已取消" : L"连接更新源超时或失败";
            return false;
        }
        const auto recvRes = ctx->waitForStage();
        if (recvRes.cancelled || isCancelled()) {
            err = L"更新已取消";
            return false;
        }
        if (!recvRes.completed) {
            err = L"连接更新源超时或失败";
            return false;
        }

        DWORD status = 0, statusSize = sizeof(status);
        const bool statusOk = ctx->withHandle([&](HINTERNET h) {
            return WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                       WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) != FALSE;
        });
        if (!statusOk) {
            err = (ctx->isCancelled() || isCancelled()) ? L"更新已取消" : L"无法读取更新源响应状态码";
            return false;
        }

        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            if (hop >= kMaxUpdaterRedirects) {
                err = L"更新源重定向次数过多";
                return false;
            }
            DWORD locBytes = 0;
            DWORD locErr = 0;
            const bool locProbeOk = ctx->withHandle([&](HINTERNET h) {
                if (WinHttpQueryHeaders(h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                        WINHTTP_NO_OUTPUT_BUFFER, &locBytes, WINHTTP_NO_HEADER_INDEX)) {
                    return true;
                }
                locErr = GetLastError();
                return false;
            });
            if (!locProbeOk && (locErr != ERROR_INSUFFICIENT_BUFFER || locBytes == 0)) {
                err = L"更新源重定向缺少目标地址";
                return false;
            }
            std::wstring locBuf(locBytes / sizeof(wchar_t) + 1, L'\0');
            const bool locReadOk = ctx->withHandle([&](HINTERNET h) {
                return WinHttpQueryHeaders(h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, locBuf.data(),
                                           &locBytes, WINHTTP_NO_HEADER_INDEX) != FALSE;
            });
            if (!locReadOk) {
                err = L"无法读取更新源重定向地址";
                return false;
            }
            locBuf.resize(locBytes / sizeof(wchar_t));
            while (!locBuf.empty() && locBuf.back() == L'\0') locBuf.pop_back();

            std::wstring nextUrl = resolveUpdaterRedirectUrl(currentUrl, locBuf);
            if (nextUrl.empty()) {
                err = L"更新源重定向地址无效";
                return false;
            }
            if (isHttps && isHttpSchemeUrl(nextUrl)) {
                err = L"更新源重定向禁止从 HTTPS 降级为 HTTP";
                return false;
            }
            if (!isAllowedUpdaterUrl(nextUrl, allowLoopbackHttp)) {
                err = L"更新源重定向目标不在安全白名单内";
                return false;
            }
            currentUrl = std::move(nextUrl);
            continue;
        }

        if (status < 200 || status >= 300) {
            err = L"更新源返回状态码 " + std::to_wstring(status);
            return false;
        }

        wchar_t finalUrl[kMaxUpdaterUrlLength + 1]{};
        DWORD finalUrlBytes = sizeof(finalUrl);
        const bool urlOk = ctx->withHandle([&](HINTERNET h) {
            return WinHttpQueryOption(h, WINHTTP_OPTION_URL, finalUrl, &finalUrlBytes) != FALSE;
        });
        if (!urlOk || !isAllowedUpdaterUrl(finalUrl, allowLoopbackHttp)) {
            err = L"更新源重定向目标不在安全白名单内";
            return false;
        }
        if (resolvedUrl) {
            *resolvedUrl = finalUrl;
            return true;
        }

        uint64_t total = 0;
        wchar_t clBuf[64]{};
        DWORD clSize = sizeof(clBuf);
        if (ctx->withHandle([&](HINTERNET h) {
                return WinHttpQueryHeaders(h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize,
                                           WINHTTP_NO_HEADER_INDEX) != FALSE;
            })) {
            total = _wcstoui64(clBuf, nullptr, 10);
        }

        std::ofstream ofs;
        if (saveToFile) {
            std::error_code ec;
            std::filesystem::create_directories(saveToFile->parent_path(), ec);
            if (ec) {
                err = L"无法创建本地更新缓存目录";
                return false;
            }
            ofs.open(*saveToFile, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                err = L"无法创建本地更新缓存文件";
                return false;
            }
        } else {
            body.clear();
        }

        uint64_t received = 0;
        buf.resize(64 * 1024);
        for (;;) {
            if (isCancelled()) {
                err = L"更新已取消";
                return false;
            }
            ctx->prepareStage(calendar::AsyncWinHttpStage::DataAvailable);
            const bool availStarted = ctx->withHandle([](HINTERNET h) {
                return WinHttpQueryDataAvailable(h, nullptr) != FALSE;
            });
            if (!availStarted) {
                err = (ctx->isCancelled() || isCancelled()) ? L"更新已取消" : L"读取更新数据失败";
                return false;
            }
            const auto availRes = ctx->waitForStage();
            if (availRes.cancelled || isCancelled()) {
                err = L"更新已取消";
                return false;
            }
            if (!availRes.completed) {
                err = L"读取更新数据失败";
                return false;
            }
            const DWORD avail = static_cast<DWORD>(availRes.value);
            if (avail == 0) break;

            const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, buf.size()));
            ctx->prepareStage(calendar::AsyncWinHttpStage::ReadComplete);
            const bool readStarted = ctx->withHandle([&](HINTERNET h) {
                return WinHttpReadData(h, buf.data(), toRead, nullptr) != FALSE;
            });
            if (!readStarted) {
                err = (ctx->isCancelled() || isCancelled()) ? L"更新已取消" : L"下载数据中断";
                return false;
            }
            const auto readRes = ctx->waitForStage();
            if (readRes.cancelled || isCancelled()) {
                err = L"更新已取消";
                return false;
            }
            if (!readRes.completed) {
                err = L"下载数据中断";
                return false;
            }
            const DWORD got = static_cast<DWORD>(readRes.value);
            if (got == 0) break;
            received += got;
            if (received > maxBytes) {
                err = L"更新内容超出大小限制";
                return false;
            }
            if (saveToFile && !ofs.write(buf.data(), static_cast<std::streamsize>(got))) {
                err = L"无法写入更新缓存";
                return false;
            }
            if (!saveToFile) body.append(buf.data(), got);
            if (progress) progress(received, total);
        }
        if (saveToFile) {
            ofs.close();
            if (!ofs) {
                err = L"无法完成更新缓存写入";
                return false;
            }
        }
        return true;
    }

    err = L"更新源重定向次数过多";
    return false;
}

} // namespace island

#endif // _WIN32
