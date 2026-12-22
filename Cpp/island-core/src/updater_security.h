#pragma once
// 纯 C++23 OTA 更新器安全校验核心头文件（不依赖任何 Win32 头文件，支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace island {

inline constexpr size_t kMaxSemverLength = 32;
inline constexpr size_t kMaxSemverNumericDigits = 9; // <= 999,999,999，避免 32/64 位整型溢出
inline constexpr size_t kMaxUpdaterUrlLength = 2048;

inline bool isAsciiDigit(wchar_t ch) {
    return ch >= L'0' && ch <= L'9';
}

inline bool isAsciiAlpha(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

inline bool isAsciiAlphaNum(wchar_t ch) {
    return isAsciiDigit(ch) || isAsciiAlpha(ch);
}

inline bool isSemverIdentChar(wchar_t ch) {
    return isAsciiAlphaNum(ch) || ch == L'-';
}

inline wchar_t toAsciiLower(wchar_t ch) {
    if (ch >= L'A' && ch <= L'Z') return static_cast<wchar_t>(ch - L'A' + L'a');
    return ch;
}

// 严格 SemVer 2.0.0 BNF 文法校验：
//   <major>.<minor>.<patch>[-<prerelease>][+<build>]
// - 长度 <= kMaxSemverLength (32)，每段主/次/修订号 <= kMaxSemverNumericDigits (9) 且禁止前导零；
// - prerelease 标识符字符集 [0-9A-Za-z-]，纯数字标识符禁止前导零；
// - build metadata 标识符字符集 [0-9A-Za-z-]（允许数字前导零）；
// - 自动拒绝 '/', '\', '..', 引号、空格、NUL 与控制字符。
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
        const size_t len = i - start;
        if (len == 0 || len > kMaxSemverNumericDigits) return false;
        if (len > 1 && version[start] == L'0') return false;
    }

    if (i < n && version[i] == L'-') {
        ++i;
        for (;;) {
            const size_t start = i;
            bool allDigits = true;
            while (i < n && isSemverIdentChar(version[i])) {
                if (!isAsciiDigit(version[i])) allDigits = false;
                ++i;
            }
            const size_t len = i - start;
            if (len == 0) return false;
            if (allDigits && len > 1 && version[start] == L'0') return false;
            if (i == n || version[i] == L'+') break;
            if (version[i] != L'.') return false;
            ++i;
        }
    }

    if (i < n && version[i] == L'+') {
        ++i;
        for (;;) {
            const size_t start = i;
            while (i < n && isSemverIdentChar(version[i])) ++i;
            if (i == start) return false;
            if (i == n) break;
            if (version[i] != L'.') return false;
            ++i;
        }
    }

    return i == n;
}

// 去除前导空格与 'v'/'V' 后执行严格 SemVer 2.0.0 校验；非法输入返回空串。
inline std::wstring sanitizeSemverVersion(std::wstring_view tag) {
    while (!tag.empty() && (tag.front() == L'v' || tag.front() == L'V' || tag.front() == L' ')) {
        tag.remove_prefix(1);
    }
    if (!isValidSemverVersion(tag)) return {};
    return std::wstring(tag);
}

// 判断 SemVer 字符串是否包含预发布段（'-' 必须出现在 '+' 之前，避免把 '+build-1' 误判为预发布）。
inline bool hasSemverPrerelease(std::wstring_view version) {
    const size_t plus = version.find(L'+');
    const std::wstring_view coreAndPre = (plus == std::wstring_view::npos) ? version : version.substr(0, plus);
    return coreAndPre.find(L'-') != std::wstring_view::npos;
}

struct ParsedSemver {
    uint64_t major = 0;
    uint64_t minor = 0;
    uint64_t patch = 0;
    std::vector<std::wstring_view> prerelease;
};

inline bool parseBoundedUint64(std::wstring_view digits, uint64_t& out) {
    if (digits.empty()) return false;
    uint64_t val = 0;
    for (wchar_t ch : digits) {
        if (!isAsciiDigit(ch)) return false;
        const uint64_t d = static_cast<uint64_t>(ch - L'0');
        if (val > (std::numeric_limits<uint64_t>::max() - d) / 10u) return false;
        val = val * 10u + d;
    }
    out = val;
    return true;
}

inline bool parseSemver(std::wstring_view version, ParsedSemver& out) {
    if (!isValidSemverVersion(version)) return false;
    out = ParsedSemver{};

    const size_t plus = version.find(L'+');
    const std::wstring_view withoutBuild = (plus == std::wstring_view::npos) ? version : version.substr(0, plus);
    const size_t dash = withoutBuild.find(L'-');
    const std::wstring_view core = (dash == std::wstring_view::npos) ? withoutBuild : withoutBuild.substr(0, dash);

    const size_t dot1 = core.find(L'.');
    const size_t dot2 = (dot1 == std::wstring_view::npos) ? std::wstring_view::npos : core.find(L'.', dot1 + 1);
    if (dot1 == std::wstring_view::npos || dot2 == std::wstring_view::npos) return false;

    if (!parseBoundedUint64(core.substr(0, dot1), out.major) ||
        !parseBoundedUint64(core.substr(dot1 + 1, dot2 - dot1 - 1), out.minor) ||
        !parseBoundedUint64(core.substr(dot2 + 1), out.patch)) {
        return false;
    }

    if (dash != std::wstring_view::npos) {
        std::wstring_view pre = withoutBuild.substr(dash + 1);
        size_t pos = 0;
        while (pos <= pre.size()) {
            const size_t nextDot = pre.find(L'.', pos);
            if (nextDot == std::wstring_view::npos) {
                out.prerelease.push_back(pre.substr(pos));
                break;
            }
            out.prerelease.push_back(pre.substr(pos, nextDot - pos));
            pos = nextDot + 1;
        }
    }
    return true;
}

// 按 SemVer 2.0.0 第 11 节规则比较版本号（无整数溢出，忽略 +build 元数据）：
// 当且仅当 remote 严格大于 local 时返回 true；任一版本非法返回 false。
inline bool isNewerSemver(std::wstring_view remote, std::wstring_view local) {
    ParsedSemver r, l;
    if (!parseSemver(remote, r) || !parseSemver(local, l)) return false;
    if (r.major != l.major) return r.major > l.major;
    if (r.minor != l.minor) return r.minor > l.minor;
    if (r.patch != l.patch) return r.patch > l.patch;

    const bool rHasPre = !r.prerelease.empty();
    const bool lHasPre = !l.prerelease.empty();
    if (!rHasPre && lHasPre) return true;
    if (rHasPre && !lHasPre) return false;
    if (!rHasPre && !lHasPre) return false;

    auto isAllDigits = [](std::wstring_view s) {
        for (wchar_t ch : s) {
            if (!isAsciiDigit(ch)) return false;
        }
        return !s.empty();
    };

    const size_t common = std::min(r.prerelease.size(), l.prerelease.size());
    for (size_t i = 0; i < common; ++i) {
        const std::wstring_view ri = r.prerelease[i];
        const std::wstring_view li = l.prerelease[i];
        if (ri == li) continue;
        const bool rNum = isAllDigits(ri);
        const bool lNum = isAllDigits(li);
        if (rNum && lNum) {
            // 已通过 SemVer 校验无前导零，按长度再按字典序比较可完全避免大数溢出
            if (ri.size() != li.size()) return ri.size() > li.size();
            return ri > li;
        }
        if (rNum != lNum) return !rNum; // 数字标识符优先级低于非数字标识符
        return ri > li;
    }
    return r.prerelease.size() > l.prerelease.size();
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
    if (url.empty() || url.size() > kMaxUpdaterUrlLength) return false;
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

inline bool isHttpSchemeUrl(std::wstring_view url) {
    if (url.size() < 7) return false;
    return toAsciiLower(url[0]) == L'h' && toAsciiLower(url[1]) == L't' && toAsciiLower(url[2]) == L't' &&
           toAsciiLower(url[3]) == L'p' && url[4] == L':' && url[5] == L'/' && url[6] == L'/';
}

inline std::wstring normalizeUrlDotSegments(std::wstring_view path) {
    std::vector<std::wstring_view> segs;
    const bool trailingSlash = !path.empty() && path.back() == L'/';
    size_t i = 0;
    const size_t n = path.size();
    while (i < n) {
        while (i < n && path[i] == L'/') ++i;
        if (i >= n) break;
        const size_t start = i;
        while (i < n && path[i] != L'/') ++i;
        const std::wstring_view seg = path.substr(start, i - start);
        if (seg == L".") continue;
        if (seg == L"..") {
            if (!segs.empty()) segs.pop_back();
            continue;
        }
        segs.push_back(seg);
    }
    std::wstring out;
    for (const auto& s : segs) {
        out.push_back(L'/');
        out.append(s);
    }
    if (out.empty()) {
        out.push_back(L'/');
    } else if (trailingSlash || path.ends_with(L"/.") || path.ends_with(L"/..")) {
        out.push_back(L'/');
    }
    return out;
}

// 按 RFC 3986 解析 HTTP 重定向 Location（支持绝对 URL、协议相对 //host、根相对 /path、相对路径与 ?query），
// 自动剥离 #fragment 并拒绝控制字符、空白与反斜杠。返回空串表示非法。
inline std::wstring resolveUpdaterRedirectUrl(std::wstring_view baseUrl, std::wstring_view location) {
    while (!location.empty() && (location.front() == L' ' || location.front() == L'\t')) location.remove_prefix(1);
    while (!location.empty() && (location.back() == L' ' || location.back() == L'\t')) location.remove_suffix(1);
    if (baseUrl.empty() || location.empty() || location.size() > kMaxUpdaterUrlLength) return {};

    for (wchar_t ch : baseUrl) {
        if (ch == L'\0' || static_cast<unsigned int>(ch) <= 0x20u || ch == 0x7Fu || ch == L'\\') return {};
    }
    for (wchar_t ch : location) {
        if (ch == L'\0' || static_cast<unsigned int>(ch) <= 0x20u || ch == 0x7Fu || ch == L'\\') return {};
    }

    const size_t baseSchemeEnd = baseUrl.find(L"://");
    if (baseSchemeEnd == std::wstring_view::npos || baseSchemeEnd == 0) return {};
    std::wstring baseScheme;
    baseScheme.reserve(baseSchemeEnd);
    for (size_t i = 0; i < baseSchemeEnd; ++i) baseScheme.push_back(toAsciiLower(baseUrl[i]));

    const size_t baseAuthStart = baseSchemeEnd + 3;
    if (baseAuthStart >= baseUrl.size()) return {};
    size_t baseAuthEnd = baseUrl.find_first_of(L"/?#", baseAuthStart);
    if (baseAuthEnd == std::wstring_view::npos) baseAuthEnd = baseUrl.size();
    if (baseAuthEnd <= baseAuthStart) return {};

    const std::wstring_view baseOrigin = baseUrl.substr(0, baseAuthEnd);

    // 剥离 fragment（HTTP 请求目标不携带 fragment）
    const size_t fragPos = location.find(L'#');
    const std::wstring_view locNoFrag = (fragPos == std::wstring_view::npos) ? location : location.substr(0, fragPos);
    if (locNoFrag.empty()) {
        const size_t baseFrag = baseUrl.find(L'#');
        std::wstring res(baseFrag == std::wstring_view::npos ? baseUrl : baseUrl.substr(0, baseFrag));
        return res.size() <= kMaxUpdaterUrlLength ? res : std::wstring{};
    }

    // 1. 检查是否包含显式 URI scheme：ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) ":"
    if (isAsciiAlpha(locNoFrag[0])) {
        size_t i = 1;
        while (i < locNoFrag.size()) {
            const wchar_t c = locNoFrag[i];
            if (c == L':') {
                std::wstring res(locNoFrag);
                return res.size() <= kMaxUpdaterUrlLength ? res : std::wstring{};
            }
            if (!isAsciiAlphaNum(c) && c != L'+' && c != L'-' && c != L'.') break;
            ++i;
        }
    }

    // 2. 协议相对引用 //host/path
    if (locNoFrag.starts_with(L"//")) {
        std::wstring res = baseScheme;
        res.push_back(L':');
        res.append(locNoFrag);
        return res.size() <= kMaxUpdaterUrlLength ? res : std::wstring{};
    }

    // 3. 根相对路径 /path?query
    if (locNoFrag.starts_with(L"/")) {
        const size_t qPos = locNoFrag.find(L'?');
        const std::wstring_view locPath = (qPos == std::wstring_view::npos) ? locNoFrag : locNoFrag.substr(0, qPos);
        const std::wstring_view locQuery = (qPos == std::wstring_view::npos) ? std::wstring_view{} : locNoFrag.substr(qPos);
        std::wstring res(baseOrigin);
        res.append(normalizeUrlDotSegments(locPath));
        res.append(locQuery);
        return res.size() <= kMaxUpdaterUrlLength ? res : std::wstring{};
    }

    // 4. 仅查询串 ?query
    if (locNoFrag.starts_with(L"?")) {
        const size_t baseQ = baseUrl.find_first_of(L"?#", baseAuthEnd);
        const std::wstring_view baseNoQuery = (baseQ == std::wstring_view::npos) ? baseUrl : baseUrl.substr(0, baseQ);
        std::wstring res(baseNoQuery);
        res.append(locNoFrag);
        return res.size() <= kMaxUpdaterUrlLength ? res : std::wstring{};
    }

    // 5. 相对路径（如 v5.6.4/pkg.zip 或 ../tag/v5.6.4）
    const size_t baseQ = baseUrl.find_first_of(L"?#", baseAuthEnd);
    std::wstring_view basePath =
        (baseAuthEnd < baseUrl.size() && baseUrl[baseAuthEnd] == L'/')
            ? baseUrl.substr(baseAuthEnd, (baseQ == std::wstring_view::npos ? baseUrl.size() : baseQ) - baseAuthEnd)
            : std::wstring_view{L"/"};
    const size_t lastSlash = basePath.rfind(L'/');
    const std::wstring_view dir = (lastSlash == std::wstring_view::npos) ? std::wstring_view{L"/"} : basePath.substr(0, lastSlash + 1);

    const size_t qPos = locNoFrag.find(L'?');
    const std::wstring_view locPath = (qPos == std::wstring_view::npos) ? locNoFrag : locNoFrag.substr(0, qPos);
    const std::wstring_view locQuery = (qPos == std::wstring_view::npos) ? std::wstring_view{} : locNoFrag.substr(qPos);

    std::wstring merged(dir);
    merged.append(locPath);

    std::wstring res(baseOrigin);
    res.append(normalizeUrlDotSegments(merged));
    res.append(locQuery);
    return res.size() <= kMaxUpdaterUrlLength ? res : std::wstring{};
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
