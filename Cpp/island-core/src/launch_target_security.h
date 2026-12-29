#pragma once
// 统一启动目标安全校验器（纯 C++23，零 Win32 依赖，供 Linux ASan/UBSan 单测与 Windows ShellExecuteW 入口复用）。
// 防御目标：
// 1. 阻断 UNC 路径（\\server\share、//server/share、\/...、/\...）导致的出站 SMB / NTLMv2 凭证外泄；
// 2. 阻断 Windows 设备路径（\\.\、\\?\）、NT 对象命名空间（\??\）与 NTFS ADS 备用数据流（盘符后冒号）；
// 3. 阻断不安全 URL 协议（http://、file://、ms-msdt:、search-ms:、javascript:、vbscript:、data: 等）；
// 4. 阻断危险可执行/脚本/快捷方式扩展名（.exe/.bat/.cmd/.ps1/.vbs/.js/.jse/.wsf/.hta/.scr/.msi/.com/.pif/.lnk/.url/.reg 等）
//    以及尾随点号/空格绕过（如 evil.exe. / evil.exe ）与目录穿越（..）。

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::launch_security {

enum class LaunchTargetKind {
    Invalid,
    HttpsUrl,
    MailtoUrl,
    ControlledProtocol,
    LocalPath,
};

struct LaunchTargetPolicy {
    bool allowHttps = true;
    bool allowMailto = false;
    bool allowLocalPath = true;
    bool allowControlledMsSettings = false;
    bool blockDangerousExtensions = true;
    bool requireWindowsDrive = true;
};

struct LaunchTargetValidation {
    bool ok = false;
    LaunchTargetKind kind = LaunchTargetKind::Invalid;
    std::string error;
    std::wstring errorWide;
};

namespace detail {

inline bool isAsciiAlpha(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline bool isAsciiDigit(unsigned char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

inline bool isPathSep(char ch) noexcept {
    return ch == '\\' || ch == '/';
}

inline std::string asciiLower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

inline bool startsWithIgnoreCase(std::string_view s, std::string_view prefix) noexcept {
    if (s.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(s[i]);
        unsigned char b = static_cast<unsigned char>(prefix[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline LaunchTargetValidation reject(const char* msgUtf8, const wchar_t* msgWide) {
    LaunchTargetValidation r{};
    r.ok = false;
    r.kind = LaunchTargetKind::Invalid;
    r.error = msgUtf8;
    r.errorWide = msgWide;
    return r;
}

inline bool isControlledMsSettingsUri(std::string_view lowerUri) noexcept {
    constexpr std::array<std::string_view, 7> kAllowedMsSettings = {
        "ms-settings:",
        "ms-settings:display",
        "ms-settings:network",
        "ms-settings:bluetooth",
        "ms-settings:clipboard",
        "ms-settings:powersleep",
        "ms-settings:notifications",
    };
    return std::ranges::find(kAllowedMsSettings, lowerUri) != kAllowedMsSettings.end();
}

inline bool isDangerousExtension(std::string_view lowerExt) noexcept {
    constexpr std::array<std::string_view, 48> kBlockedExtensions = {
        ".exe", ".com", ".bat", ".cmd",
        ".ps1", ".ps2", ".psc1", ".ps1xml", ".psm1", ".psd1",
        ".vbs", ".vbe", ".js", ".jse", ".wsf", ".wsh", ".hta", ".scr",
        ".msi", ".msp", ".msix", ".appx", ".pif",
        ".lnk", ".url", ".website", ".scf",
        ".reg", ".inf", ".cpl", ".chm", ".msc",
        ".jar", ".dll", ".sys", ".ocx",
        ".application", ".appref-ms", ".diagcab", ".settingcontent-ms", ".gadget",
        ".iso", ".img", ".vhd", ".vhdx",
        ".py", ".pyw", ".sh",
    };
    return std::ranges::find(kBlockedExtensions, lowerExt) != kBlockedExtensions.end();
}

inline bool validateHttpsUrl(std::string_view url) {
    // 严格要求 https:// 前缀，禁止任何空白、反斜杠或控制字符
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch == 0x7f || ch == '\\') {
            return false;
        }
    }
    const std::string_view rest = url.substr(8);
    if (rest.empty()) return false;
    const size_t pathSep = rest.find_first_of("/?#");
    const std::string_view authority = (pathSep == std::string_view::npos) ? rest : rest.substr(0, pathSep);
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
        return false;
    }

    std::string_view host = authority;
    std::string_view port;
    if (authority.front() == '[') {
        const size_t closeBracket = authority.find(']');
        if (closeBracket == std::string_view::npos || closeBracket == 1) {
            return false;
        }
        host = authority.substr(1, closeBracket - 1);
        for (unsigned char c : host) {
            const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!hex && c != ':' && c != '.') return false;
        }
        if (closeBracket + 1 < authority.size()) {
            if (authority[closeBracket + 1] != ':') return false;
            port = authority.substr(closeBracket + 2);
            if (port.empty()) return false;
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host = authority.substr(0, colon);
            port = authority.substr(colon + 1);
            if (port.empty()) return false;
        }
        if (host.empty() || host.front() == '.' || host.back() == '.' || host.find("..") != std::string_view::npos) {
            return false;
        }
        for (unsigned char c : host) {
            const bool ok = isAsciiAlpha(c) || isAsciiDigit(c) || c == '.' || c == '-';
            if (!ok) return false;
        }
    }

    if (!port.empty()) {
        if (port.size() > 5) return false;
        int portNum = 0;
        for (unsigned char c : port) {
            if (!isAsciiDigit(c)) return false;
            portNum = portNum * 10 + (c - '0');
        }
        if (portNum <= 0 || portNum > 65535) return false;
    }
    return true;
}

inline bool validateMailtoUrl(std::string_view url) {
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch == 0x7f || ch == '\\') {
            return false;
        }
    }
    const std::string_view rest = url.substr(7);
    if (rest.empty()) return false;
    const size_t query = rest.find('?');
    const std::string_view addr = (query == std::string_view::npos) ? rest : rest.substr(0, query);
    const size_t at = addr.find('@');
    if (at == std::string_view::npos || at == 0 || at + 1 >= addr.size()) {
        return false;
    }
    return addr.find('@', at + 1) == std::string_view::npos;
}

inline bool hasUriSchemePrefix(std::string_view target) noexcept {
    // 识别形如 scheme:... 的 URI（排除单字母 Windows 盘符绝对路径 C:\ 或 C:/）
    const size_t colon = target.find(':');
    if (colon == std::string_view::npos || colon == 0) {
        return false;
    }
    if (colon == 1 && isAsciiAlpha(static_cast<unsigned char>(target[0]))) {
        // Windows 盘符路径（例如 C:\... 或 C:foo.txt）交给本地路径分支处理
        return false;
    }
    if (!isAsciiAlpha(static_cast<unsigned char>(target[0]))) {
        return false;
    }
    for (size_t i = 1; i < colon; ++i) {
        const unsigned char c = static_cast<unsigned char>(target[i]);
        if (!isAsciiAlpha(c) && !isAsciiDigit(c) && c != '+' && c != '-' && c != '.') {
            return false;
        }
    }
    return true;
}

inline std::optional<std::string> wideToUtf8Strict(std::wstring_view wide) {
    std::string out;
    out.reserve(wide.size());
    for (size_t i = 0; i < wide.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp >= 0xD800u && cp <= 0xDBFFu) {
                if (i + 1 >= wide.size()) return std::nullopt;
                const uint32_t lo = static_cast<uint32_t>(wide[i + 1]);
                if (lo < 0xDC00u || lo > 0xDFFFu) return std::nullopt;
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                ++i;
            } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                return std::nullopt;
            }
        } else {
            if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                return std::nullopt;
            }
        }
        if (cp == 0u) return std::nullopt;
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

} // namespace detail

/// 统一校验即将传入 ShellExecuteW 的启动目标（UTF-8 版本）。
inline LaunchTargetValidation ValidateLaunchTarget(std::string_view target,
                                                   const LaunchTargetPolicy& policy = {}) {
    if (target.empty() || target.size() > 2048) {
        return detail::reject("启动目标为空或长度超限", L"启动目标为空或长度超限");
    }
    for (unsigned char ch : target) {
        if (ch < 0x20 || ch == 0x7f) {
            return detail::reject("启动目标包含非法控制字符", L"启动目标包含非法控制字符");
        }
    }
    if (target.front() == ' ' || target.back() == ' ') {
        return detail::reject("启动目标包含非法首尾空白", L"启动目标包含非法首尾空白");
    }

    // 1. URL / 受控协议判定
    if (detail::startsWithIgnoreCase(target, "https://")) {
        if (!policy.allowHttps) {
            return detail::reject("当前入口不允许打开 HTTPS 链接", L"当前入口不允许打开 HTTPS 链接");
        }
        if (!detail::validateHttpsUrl(target)) {
            return detail::reject("HTTPS 链接格式不合法或包含非法字符", L"HTTPS 链接格式不合法或包含非法字符");
        }
        return {true, LaunchTargetKind::HttpsUrl, {}, {}};
    }

    if (detail::startsWithIgnoreCase(target, "mailto:")) {
        if (!policy.allowMailto) {
            return detail::reject("当前入口不允许使用 mailto 协议", L"当前入口不允许使用 mailto 协议");
        }
        if (!detail::validateMailtoUrl(target)) {
            return detail::reject("mailto 链接格式不合法", L"mailto 链接格式不合法");
        }
        return {true, LaunchTargetKind::MailtoUrl, {}, {}};
    }

    if (detail::startsWithIgnoreCase(target, "ms-settings:")) {
        if (policy.allowControlledMsSettings && detail::isControlledMsSettingsUri(detail::asciiLower(target))) {
            return {true, LaunchTargetKind::ControlledProtocol, {}, {}};
        }
        return detail::reject("禁止打开未在白名单内的系统设置协议", L"禁止打开未在白名单内的系统设置协议");
    }

    if (detail::hasUriSchemePrefix(target)) {
        return detail::reject("禁止使用不安全的协议（仅允许 https://）", L"禁止使用不安全的协议（仅允许 https://）");
    }

    // 2. 本地路径防线（复用 local_ics_path_core.h 的词法隔离策略）
    if (!policy.allowLocalPath) {
        return detail::reject("当前入口仅允许安全的网络链接", L"当前入口仅允许安全的网络链接");
    }

    // 严禁 UNC（\\server\share、//server/share、\/...、/\...）、设备路径（\\.\、\\?\）与 NT 命名空间（\??\）
    if (target.size() >= 2 && detail::isPathSep(target[0]) && detail::isPathSep(target[1])) {
        return detail::reject("已拦截 UNC 网络路径或设备路径", L"已拦截 UNC 网络路径或设备路径");
    }
    if (target.size() >= 4 && detail::isPathSep(target[0]) &&
        target[1] == '?' && target[2] == '?' && detail::isPathSep(target[3])) {
        return detail::reject("已拦截 NT 命名空间路径", L"已拦截 NT 命名空间路径");
    }

    size_t scanStart = 0;
    if (policy.requireWindowsDrive) {
        if (target.size() < 3 ||
            !detail::isAsciiAlpha(static_cast<unsigned char>(target[0])) ||
            target[1] != ':' ||
            !detail::isPathSep(target[2])) {
            return detail::reject("本地路径必须为合法盘符绝对路径", L"本地路径必须为合法盘符绝对路径");
        }
        scanStart = 3;
        // 盘符后严禁再次出现 ':'（阻断 NTFS ADS 冒号流，如 file.txt:stream）及非法 Windows 路径字符
        for (size_t i = scanStart; i < target.size(); ++i) {
            const char ch = target[i];
            if (ch == ':') {
                return detail::reject("已拦截 NTFS 备用数据流（ADS）路径", L"已拦截 NTFS 备用数据流（ADS）路径");
            }
            if (ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' || ch == '*') {
                return detail::reject("本地路径包含非法字符", L"本地路径包含非法字符");
            }
        }
    } else {
        if (target[0] != '/') {
            return detail::reject("本地路径必须为绝对路径", L"本地路径必须为绝对路径");
        }
        if (target.find('\\') != std::string_view::npos) {
            return detail::reject("本地路径包含非法分隔符", L"本地路径包含非法分隔符");
        }
        if (target.find(':') != std::string_view::npos) {
            return detail::reject("已拦截包含冒号流的非法路径", L"已拦截包含冒号流的非法路径");
        }
        scanStart = 1;
    }

    // 逐段检查：禁止 `.` / `..` 路径穿越段，禁止段尾点号或空格（阻断 evil.exe. / evil.exe 绕过）
    std::string_view lastSegment;
    size_t pos = scanStart;
    while (pos < target.size()) {
        while (pos < target.size() && detail::isPathSep(target[pos])) {
            ++pos;
        }
        if (pos >= target.size()) {
            break;
        }
        size_t next = pos;
        while (next < target.size() && !detail::isPathSep(target[next])) {
            ++next;
        }
        const std::string_view seg = target.substr(pos, next - pos);
        if (seg == "." || seg == "..") {
            return detail::reject("本地路径禁止包含相对目录穿越段", L"本地路径禁止包含相对目录穿越段");
        }
        if (policy.requireWindowsDrive && (seg.back() == '.' || seg.back() == ' ')) {
            return detail::reject("本地路径禁止包含段尾点号或空格", L"本地路径禁止包含段尾点号或空格");
        }
        lastSegment = seg;
        pos = next;
    }

    // 3. 危险可执行/脚本/快捷方式扩展名拦截
    if (policy.blockDangerousExtensions && !lastSegment.empty()) {
        const size_t dot = lastSegment.rfind('.');
        if (dot != std::string_view::npos) {
            const std::string ext = detail::asciiLower(lastSegment.substr(dot));
            if (detail::isDangerousExtension(ext)) {
                return detail::reject("已拦截危险可执行、脚本或快捷方式文件类型",
                                      L"已拦截危险可执行、脚本或快捷方式文件类型");
            }
        }
    }

    return {true, LaunchTargetKind::LocalPath, {}, {}};
}

/// 统一校验即将传入 ShellExecuteW 的启动目标（宽字符版本，自动严格转 UTF-8）。
inline LaunchTargetValidation ValidateLaunchTarget(std::wstring_view target,
                                                   const LaunchTargetPolicy& policy = {}) {
    if (target.empty() || target.size() > 2048) {
        return detail::reject("启动目标为空或长度超限", L"启动目标为空或长度超限");
    }
    auto utf8 = detail::wideToUtf8Strict(target);
    if (!utf8) {
        return detail::reject("启动目标包含非法编码或 NUL 字符", L"启动目标包含非法编码或 NUL 字符");
    }
    return ValidateLaunchTarget(std::string_view(*utf8), policy);
}

/// 校验 Windows AUMID（Application User Model ID）合法性，用于收口 shell:AppsFolder\<AUMID> 启动路径。
/// 规则：非空且不超过 256 字符；禁止控制字符、空白、路径分隔符与命令注入字符；
/// 仅允许 [A-Za-z0-9._!+-]，禁止首尾点号及 ".." 目录穿越片段。
inline bool isValidAumid(std::string_view aumid) noexcept {
    if (aumid.empty() || aumid.size() > 256) {
        return false;
    }
    if (aumid.front() == '.' || aumid.back() == '.') {
        return false;
    }
    if (aumid.contains("..")) {
        return false;
    }
    for (unsigned char ch : aumid) {
        const bool ok = detail::isAsciiAlpha(ch) ||
                        detail::isAsciiDigit(ch) ||
                        ch == '.' || ch == '_' || ch == '!' || ch == '-' || ch == '+';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// 校验 Windows AUMID 合法性（宽字符版本）。
inline bool isValidAumid(std::wstring_view aumid) noexcept {
    if (aumid.empty() || aumid.size() > 256) {
        return false;
    }
    if (aumid.front() == L'.' || aumid.back() == L'.') {
        return false;
    }
    if (aumid.contains(L"..")) {
        return false;
    }
    for (wchar_t ch : aumid) {
        if (ch <= 0x20 || ch >= 0x7F) {
            return false;
        }
        const auto uc = static_cast<unsigned char>(ch);
        const bool ok = detail::isAsciiAlpha(uc) ||
                        detail::isAsciiDigit(uc) ||
                        uc == '.' || uc == '_' || uc == '!' || uc == '-' || uc == '+';
        if (!ok) {
            return false;
        }
    }
    return true;
}

} // namespace island::launch_security
