#pragma once
// Windows WinHTTP 安全下载与手工重定向实现（禁止自动重定向，每一跳发请求前强制白名单校验）。
#ifdef _WIN32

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
                                bool allowLoopbackHttp = false) {
    if (cancel && cancel->load(std::memory_order_acquire)) {
        err = L"更新已取消";
        return false;
    }

    const DWORD accessType = allowLoopbackHttp ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    UpdaterWinHttpHandle session(
        WinHttpOpen(L"DotIsle-Updater/5.6.3", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        err = L"无法初始化网络会话";
        return false;
    }
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);

    std::wstring currentUrl = url;
    for (int hop = 0; hop <= kMaxUpdaterRedirects; ++hop) {
        if (cancel && cancel->load(std::memory_order_acquire)) {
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
        UpdaterWinHttpHandle req(WinHttpOpenRequest(connect, resolvedUrl ? L"HEAD" : L"GET", path.c_str(), nullptr,
                                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!req) {
            err = L"无法创建网络请求";
            return false;
        }

        // 彻底禁用 WinHTTP 自动重定向，确保跨源/降级跳转在连接建立前即被拦截。
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy))) {
            err = L"无法配置安全重定向策略";
            return false;
        }

        const wchar_t* hdrs =
            L"Accept: application/vnd.github+json, application/json, */*\r\nUser-Agent: DotIsle-Updater/5.6.3\r\n";
        if (!WinHttpSendRequest(req, hdrs, static_cast<DWORD>(wcslen(hdrs)), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(req, nullptr)) {
            err = L"连接更新源超时或失败";
            return false;
        }

        DWORD status = 0, statusSize = sizeof(status);
        if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            err = L"无法读取更新源响应状态码";
            return false;
        }

        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            if (hop >= kMaxUpdaterRedirects) {
                err = L"更新源重定向次数过多";
                return false;
            }
            DWORD locBytes = 0;
            if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                     WINHTTP_NO_OUTPUT_BUFFER, &locBytes, WINHTTP_NO_HEADER_INDEX)) {
                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || locBytes == 0) {
                    err = L"更新源重定向缺少目标地址";
                    return false;
                }
            }
            std::wstring locBuf(locBytes / sizeof(wchar_t) + 1, L'\0');
            if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, locBuf.data(),
                                     &locBytes, WINHTTP_NO_HEADER_INDEX)) {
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
        if (!WinHttpQueryOption(req, WINHTTP_OPTION_URL, finalUrl, &finalUrlBytes) ||
            !isAllowedUpdaterUrl(finalUrl, allowLoopbackHttp)) {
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
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize,
                                WINHTTP_NO_HEADER_INDEX)) {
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
        std::vector<char> buf(64 * 1024);
        for (;;) {
            if (cancel && cancel->load(std::memory_order_acquire)) {
                err = L"更新已取消";
                return false;
            }
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail)) {
                err = L"读取更新数据失败";
                return false;
            }
            if (avail == 0) break;
            const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, buf.size()));
            DWORD got = 0;
            if (!WinHttpReadData(req, buf.data(), toRead, &got)) {
                err = L"下载数据中断";
                return false;
            }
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
