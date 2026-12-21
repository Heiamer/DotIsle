#pragma once
// 纯 C++23 OTA 更新器安全校验核心头文件（不依赖任何 Win32 头文件，支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。
#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace island {

inline constexpr size_t kMaxSemverLength = 32;

inline bool isAsciiDigit(wchar_t ch) {
    return ch >= L'0' && ch <= L'9';
}

inline bool isAsciiAlphaNum(wchar_t ch) {
    return (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

inline wchar_t toAsciiLower(wchar_t ch) {
    if (ch >= L'A' && ch <= L'Z') return static_cast<wchar_t>(ch - L'A' + L'a');
    return ch;
}

// 严格 SemVer 白名单校验：^\d+\.\d+\.\d+(?:-[A-Za-z0-9]+(?:\.[A-Za-z0-9]+)*)?$，长度 <= 32。
// 自动拒绝 '/', '\', '..', 引号、空格、NUL 与控制字符。
inline bool isValidSemverVersion(std::wstring_view version) {
    if (version.empty() || version.size() > kMaxSemverLength) return false;
    size_t i = 0;
    const size_t n = version.size();

    for (int part = 0; part < 3; ++part) {
        if (part > 0) {
            if (i >= n || version[i] != L'.') return false;
            ++i;
        }
        const size_t start = i;
        while (i < n && isAsciiDigit(version[i])) ++i;
        if (i == start) return false;
    }

    if (i == n) return true;
    if (version[i] != L'-') return false;
    ++i;

    for (;;) {
        const size_t start = i;
        while (i < n && isAsciiAlphaNum(version[i])) ++i;
        if (i == start) return false;
        if (i == n) return true;
        if (version[i] != L'.') return false;
        ++i;
    }
}

// 去除前导空格与 'v'/'V' 后执行严格 SemVer 校验；非法输入返回空串。
inline std::wstring sanitizeSemverVersion(std::wstring_view tag) {
    while (!tag.empty() && (tag.front() == L'v' || tag.front() == L'V' || tag.front() == L' ')) {
        tag.remove_prefix(1);
    }
    if (!isValidSemverVersion(tag)) return {};
    return std::wstring(tag);
}

// 校验 CLI 路径参数非空且不含 NUL 或 ASCII 控制字符。
inline bool isSafeCliPathArg(std::wstring_view arg) {
    if (arg.empty()) return false;
    for (wchar_t ch : arg) {
        if (ch == L'\0' || static_cast<unsigned int>(ch) < 0x20u || ch == 0x7Fu) return false;
    }
    return true;
}

inline bool isAllowedUpdaterHost(std::wstring_view host) {
    if (host.empty() || host.size() > 253) return false;
    if (host.front() == L'.' || host.back() == L'.' || host.front() == L'-' || host.back() == L'-') return false;

    bool allDigitsOrDots = true;
    bool prevDot = false;
    for (wchar_t ch : host) {
        const bool isDigit = isAsciiDigit(ch);
        const bool isLowerAlpha = (ch >= L'a' && ch <= L'z');
        if (!isDigit && !isLowerAlpha && ch != L'.' && ch != L'-') return false;
        if (ch == L'.') {
            if (prevDot) return false;
            prevDot = true;
        } else {
            prevDot = false;
            if (!isDigit) allDigitsOrDots = false;
        }
    }
    // 禁止纯 IPv4 字面量
    if (allDigitsOrDots) return false;

    static constexpr std::wstring_view kExactHosts[] = {
        L"github.com",
        L"api.github.com",
        L"codeload.github.com",
        L"uploads.github.com",
        L"objects.githubusercontent.com",
        L"release-assets.githubusercontent.com",
        L"github-releases.githubusercontent.com",
    };
    for (std::wstring_view allowed : kExactHosts) {
        if (host == allowed) return true;
    }

    static constexpr std::wstring_view kDomainSuffixes[] = {
        L"gitcode.com",
        L"gitee.com",
    };
    for (std::wstring_view domain : kDomainSuffixes) {
        if (host == domain) return true;
        if (host.size() > domain.size() + 1 &&
            host.ends_with(domain) &&
            host[host.size() - domain.size() - 1] == L'.') {
            return true;
        }
    }
    return false;
}

// 严格下载与元数据 URL 校验：
// 1. 强制 https://（仅当 allowLoopbackForTest == true 时允许 http(s)://127.0.0.1:<port>/...）；
// 2. 拒绝控制字符、空白、反斜杠、userinfo('@')、IPv6/任意 IP 与第三方域名；
// 3. 校验主机名属于 GitHub / GitCode / Gitee 官方发布与 CDN 白名单。
inline bool isAllowedUpdaterUrl(std::wstring_view url, bool allowLoopbackForTest = false) {
    if (url.empty() || url.size() > 2048) return false;
    for (wchar_t ch : url) {
        if (ch == L'\0' || static_cast<unsigned int>(ch) <= 0x20u || ch == 0x7Fu || ch == L'\\') return false;
    }

    const size_t schemeEnd = url.find(L"://");
    if (schemeEnd == std::wstring_view::npos || schemeEnd == 0) return false;

    std::wstring scheme;
    scheme.reserve(schemeEnd);
    for (size_t i = 0; i < schemeEnd; ++i) scheme.push_back(toAsciiLower(url[i]));

    const bool isHttps = (scheme == L"https");
    const bool isHttp = (scheme == L"http");
    if (!isHttps && !(isHttp && allowLoopbackForTest)) return false;

    const size_t authStart = schemeEnd + 3;
    if (authStart >= url.size()) return false;
    size_t authEnd = url.find_first_of(L"/?#", authStart);
    if (authEnd == std::wstring_view::npos) authEnd = url.size();
    if (authEnd <= authStart) return false;

    const std::wstring_view authority = url.substr(authStart, authEnd - authStart);
    if (authority.find(L'@') != std::wstring_view::npos) return false;
    if (authority.find(L'[') != std::wstring_view::npos || authority.find(L']') != std::wstring_view::npos) return false;

    std::wstring_view hostView = authority;
    const size_t colonPos = authority.find(L':');
    if (colonPos != std::wstring_view::npos) {
        if (authority.find(L':', colonPos + 1) != std::wstring_view::npos) return false;
        hostView = authority.substr(0, colonPos);
        const std::wstring_view portView = authority.substr(colonPos + 1);
        if (portView.empty() || portView.size() > 5) return false;
        unsigned int port = 0;
        for (wchar_t ch : portView) {
            if (!isAsciiDigit(ch)) return false;
            port = port * 10u + static_cast<unsigned int>(ch - L'0');
        }
        if (port == 0 || port > 65535u) return false;
    }
    if (hostView.empty()) return false;

    std::wstring host;
    host.reserve(hostView.size());
    for (wchar_t ch : hostView) host.push_back(toAsciiLower(ch));

    if (!isHttps) {
        return allowLoopbackForTest && host == L"127.0.0.1" && colonPos != std::wstring_view::npos;
    }
    if (allowLoopbackForTest && host == L"127.0.0.1") return true;
    return isAllowedUpdaterHost(host);
}

// 规范路径包含校验：确认 candidatePath 规范化后严格位于 baseDir 目录内（禁止等于 baseDir 或通过 '..' 逃逸）。
inline bool isPathStrictlyUnder(const std::filesystem::path& baseDir, const std::filesystem::path& candidatePath) {
    if (baseDir.empty() || candidatePath.empty()) return false;

    auto normalize = [](const std::filesystem::path& p, std::filesystem::path& out) -> bool {
        std::error_code ec;
        out = std::filesystem::weakly_canonical(p, ec);
        if (ec) {
            ec.clear();
            out = std::filesystem::absolute(p, ec);
            if (ec) return false;
        }
        out = out.lexically_normal();
        return !out.empty();
    };

    std::filesystem::path normBase, normCand;
    if (!normalize(baseDir, normBase) || !normalize(candidatePath, normCand)) return false;

    auto toParts = [](const std::filesystem::path& p, std::vector<std::wstring>& parts) -> bool {
        parts.clear();
        for (const auto& comp : p) {
            std::wstring text = comp.wstring();
            if (text.empty() || text == L".") continue;
            if (text == L"..") return false;
#ifdef _WIN32
            for (auto& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
#endif
            parts.push_back(std::move(text));
        }
        return !parts.empty();
    };

    std::vector<std::wstring> baseParts, candParts;
    if (!toParts(normBase, baseParts) || !toParts(normCand, candParts)) return false;
    if (candParts.size() <= baseParts.size()) return false;

    for (size_t i = 0; i < baseParts.size(); ++i) {
        if (candParts[i] != baseParts[i]) return false;
    }
    return true;
}

// Windows CommandLineToArgvW 兼容参数转义：
// 正确处理内嵌引号前的反斜杠倍增与末尾反斜杠倍增，防止参数边界逃逸与参数注入。
inline std::wstring quoteWinArg(std::wstring_view arg) {
    std::wstring out;
    out.reserve(arg.size() + 4);
    out.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                out.append(backslashes, L'\\');
                backslashes = 0;
            }
            out.push_back(ch);
        }
    }
    if (backslashes > 0) {
        out.append(backslashes * 2, L'\\');
    }
    out.push_back(L'"');
    return out;
}

} // namespace island
