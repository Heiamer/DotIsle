#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace island::calendar {

namespace detail {

inline bool isAsciiAlpha(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline bool isPathSep(char ch) noexcept {
    return ch == '\\' || ch == '/';
}

inline std::string asciiLowerLocal(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

} // namespace detail

/// 纯 C++23 本地 ICS 路径词法安全校验（在任何文件系统 stat/open 之前执行）：
/// - 严格拒绝 UNC 路径（\\server\share、//server/share、\/server\share、/\server/share、\\?\UNC\...）；
/// - 严格拒绝 Windows 设备与 NT 对象命名空间路径（\\.\...、\\?\...、\??\...）；
/// - 严格拒绝控制字符、首尾空白、`.` / `..` 路径穿越段；
/// - 当 requireWindowsDrive=true 时，强制要求合法本地盘符绝对路径（如 C:\... 或 C:/...），
///   拒绝盘符相对路径（C:foo.ics）、NTFS 备用数据流（第二个 `:`）及非法 Windows 路径字符；
/// - 强制要求文件名非空且扩展名为 `.ics` 或 `.ical`（忽略大小写），拒绝尾部点号或空格。
inline bool validateLocalIcsPathSyntax(std::string_view utf8Path,
                                       bool requireWindowsDrive,
                                       std::string* errorOut = nullptr) {
    if (utf8Path.empty() || utf8Path.size() > 2048) {
        if (errorOut) *errorOut = "本地日历文件路径无效";
        return false;
    }
    for (unsigned char ch : utf8Path) {
        if (ch < 0x20 || ch == 0x7f) {
            if (errorOut) *errorOut = "本地日历文件路径包含非法控制字符";
            return false;
        }
    }
    if (utf8Path.front() == ' ' || utf8Path.back() == ' ' || utf8Path.back() == '.') {
        if (errorOut) *errorOut = "本地日历文件路径包含非法首尾空白或点号";
        return false;
    }

    // 1. 严禁 UNC、设备路径与 NT 命名空间前缀（绝不允许触发出站 SMB / NTLMv2 认证或打开设备句柄）
    if (utf8Path.size() >= 2 && detail::isPathSep(utf8Path[0]) && detail::isPathSep(utf8Path[1])) {
        if (errorOut) *errorOut = "禁止使用 UNC 网络路径或设备路径读取本地日历";
        return false;
    }
    if (utf8Path.size() >= 4 && detail::isPathSep(utf8Path[0]) &&
        utf8Path[1] == '?' && utf8Path[2] == '?' && detail::isPathSep(utf8Path[3])) {
        if (errorOut) *errorOut = "禁止使用 NT 命名空间路径读取本地日历";
        return false;
    }

    size_t scanStart = 0;
    if (requireWindowsDrive) {
        // 必须为合法本地盘符绝对路径：^[A-Za-z]:[\\/]
        if (utf8Path.size() < 4 ||
            !detail::isAsciiAlpha(static_cast<unsigned char>(utf8Path[0])) ||
            utf8Path[1] != ':' ||
            !detail::isPathSep(utf8Path[2])) {
            if (errorOut) *errorOut = "本地日历文件必须为合法本地盘符绝对路径";
            return false;
        }
        scanStart = 3;
        // 盘符之后禁止再出现 ':'（阻断 NTFS ADS 如 C:\a.ics:stream）以及非法 Windows 路径字符
        for (size_t i = scanStart; i < utf8Path.size(); ++i) {
            const char ch = utf8Path[i];
            if (ch == ':' || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' || ch == '*') {
                if (errorOut) *errorOut = "本地日历文件路径包含非法字符或备用数据流";
                return false;
            }
        }
    } else {
        // POSIX 本地绝对路径模式（供 Linux 跨平台单测）：必须以单个 '/' 开头，拒绝反斜杠
        if (utf8Path[0] != '/') {
            if (errorOut) *errorOut = "本地日历文件必须为绝对路径";
            return false;
        }
        if (utf8Path.find('\\') != std::string_view::npos) {
            if (errorOut) *errorOut = "本地日历文件路径包含非法分隔符";
            return false;
        }
        scanStart = 1;
    }

    // 2. 逐段检查：禁止 `.` / `..` 路径穿越段，禁止目录结尾（必须指向具体文件）
    if (detail::isPathSep(utf8Path.back())) {
        if (errorOut) *errorOut = "本地日历路径必须指向文件而非目录";
        return false;
    }

    std::string_view lastSegment;
    size_t pos = scanStart;
    while (pos < utf8Path.size()) {
        while (pos < utf8Path.size() && detail::isPathSep(utf8Path[pos])) {
            ++pos;
        }
        if (pos >= utf8Path.size()) {
            break;
        }
        size_t next = pos;
        while (next < utf8Path.size() && !detail::isPathSep(utf8Path[next])) {
            ++next;
        }
        const std::string_view seg = utf8Path.substr(pos, next - pos);
        if (seg == "." || seg == "..") {
            if (errorOut) *errorOut = "本地日历路径禁止包含相对目录穿越段";
            return false;
        }
        if (requireWindowsDrive && (seg.back() == ' ' || seg.back() == '.')) {
            if (errorOut) *errorOut = "本地日历路径包含非法段尾字符";
            return false;
        }
        lastSegment = seg;
        pos = next;
    }

    if (lastSegment.empty()) {
        if (errorOut) *errorOut = "本地日历文件名无效";
        return false;
    }

    // 3. 扩展名白名单（严格要求非空文件名主体 + .ics / .ical）
    const size_t dot = lastSegment.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        if (errorOut) *errorOut = "仅支持导入 .ics / .ical 日历文件";
        return false;
    }
    const std::string ext = detail::asciiLowerLocal(lastSegment.substr(dot));
    if (ext != ".ics" && ext != ".ical") {
        if (errorOut) *errorOut = "仅支持导入 .ics / .ical 日历文件";
        return false;
    }

    return true;
}

} // namespace island::calendar
