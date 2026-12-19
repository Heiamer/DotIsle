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
#endif

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace island::calendar_sync {
namespace {

#ifdef _WIN32
std::wstring utf8ToWideLocal(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string resolveEnvPlaceholder(std::string_view ref) {
    if (ref.size() >= 4 && ref.starts_with("${") && ref.ends_with("}")) {
        const std::string varName(ref.substr(2, ref.size() - 3));
        const std::wstring wName = utf8ToWideLocal(varName);
        if (wName.empty()) return {};
        wchar_t buf[512]{};
        const DWORD len = GetEnvironmentVariableW(wName.c_str(), buf, static_cast<DWORD>(std::size(buf)));
        if (len > 0 && len < std::size(buf)) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
            if (n > 0) {
                std::string out(static_cast<size_t>(n), '\0');
                WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(), n, nullptr, nullptr);
                return out;
            }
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
#endif

} // namespace

FetchResult WinHttpCalendarFetchAdapter::fetch(const CalendarSource& source, size_t maxBytes) {
    if (source.type == SourceType::LocalIcsFile) {
        LocalFileCalendarFetchAdapter localAdapter;
        return localAdapter.fetch(source, maxBytes);
    }

    FetchResult res;
    if (!isValidSourceUrl(source.type, source.url)) {
        res.error = "非法的日历订阅 URL（仅允许 http:// 或 https://）";
        return res;
    }

#ifndef _WIN32
    res.error = "非 Windows 平台不支持 WinHTTP 远程抓取";
    return res;
#else
    const size_t limit = std::min(maxBytes, kMaxFetchResponseBytes);
    const std::wstring wUrl = utf8ToWideLocal(source.url);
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

    WinHttpHandle session(WinHttpOpen(L"DotIsle-CalendarSync/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) {
        res.error = "初始化 WinHTTP 会话失败";
        return res;
    }
    WinHttpSetTimeouts(session.h, 5000, 8000, 8000, 12000);

    WinHttpHandle connect(WinHttpConnect(session.h, hostBuf, uc.nPort, 0));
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

    std::wstring headers = L"Accept: text/calendar, text/plain, */*\r\n";
    if (source.type == SourceType::CalDav && !source.username.empty() && !source.credentialRef.empty()) {
        const std::string secret = resolveEnvPlaceholder(source.credentialRef);
        if (!secret.empty()) {
            const std::string token = base64Encode(source.username + ":" + secret);
            headers += L"Authorization: Basic " + utf8ToWideLocal(token) + L"\r\n";
        }
    }

    if (!WinHttpSendRequest(request.h, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_NO_REQUEST_DATA, 0,
                            0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        res.error = "日历订阅请求失败或超时";
        return res;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
        statusCode < 200 || statusCode >= 300) {
        res.error = "日历服务器返回 HTTP " + std::to_string(statusCode);
        return res;
    }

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
#endif
}

} // namespace island::calendar_sync
