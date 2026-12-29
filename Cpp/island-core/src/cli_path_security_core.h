#pragma once

// 本地 CLI 可执行文件路径与 PATH 环境变量安全解析器（纯 C++23 核心 + 薄 Win32 壳）。
// 防御目标（CWE-427）：
// 1. 彻底消除 SearchPathW(nullptr, ...) 导致的 CWD / 应用目录二进制劫持；
// 2. 拒绝空段、`.`、`..`、相对路径、UNC 路径（\\server\share、//server/share、\/、/\）、
//    Windows 设备路径（\\.\、\\?\）、NT 对象命名空间（\??\）、NTFS ADS 冒号与尾随点号/空格；
// 3. 过滤与当前工作目录（CWD）或应用目录等价的低信任 PATH 目录（除非显式位于受信任安装前缀下）；
// 4. 严格限定可执行文件扩展名为 .exe（仅在 allowCmd == true 的安装检测路径允许 .cmd，绝不用于 CreateProcessW）；
// 5. Win32 壳核验文件属性、非目录、重解析点白名单（仅兼容 %LOCALAPPDATA%\Microsoft\WindowsApps 与 WinGet\Links）及最终规范化路径。

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::cli_path_security {

namespace detail {

template <typename CharT>
inline bool isAsciiAlpha(CharT ch) noexcept {
    return (ch >= static_cast<CharT>('A') && ch <= static_cast<CharT>('Z')) ||
           (ch >= static_cast<CharT>('a') && ch <= static_cast<CharT>('z'));
}

template <typename CharT>
inline bool isPathSep(CharT ch) noexcept {
    return ch == static_cast<CharT>('\\') || ch == static_cast<CharT>('/');
}

template <typename CharT>
inline CharT asciiToLower(CharT ch) noexcept {
    if (ch >= static_cast<CharT>('A') && ch <= static_cast<CharT>('Z')) {
        return static_cast<CharT>(ch - static_cast<CharT>('A') + static_cast<CharT>('a'));
    }
    return ch;
}

template <typename CharT>
inline std::basic_string<CharT> asciiLowerStr(std::basic_string_view<CharT> sv) {
    std::basic_string<CharT> out;
    out.reserve(sv.size());
    for (CharT ch : sv) {
        out.push_back(asciiToLower(ch));
    }
    return out;
}

template <typename CharT>
inline bool endsWithAsciiIgnoreCase(std::basic_string_view<CharT> text,
                                    std::basic_string_view<CharT> suffix) noexcept {
    if (text.size() < suffix.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (asciiToLower(text[offset + i]) != asciiToLower(suffix[i])) {
            return false;
        }
    }
    return true;
}

template <typename CharT>
inline bool hasControlChars(std::basic_string_view<CharT> s) noexcept {
    for (CharT ch : s) {
        const auto u = static_cast<unsigned int>(static_cast<std::make_unsigned_t<CharT>>(ch));
        if (u < 0x20u || u == 0x7Fu) {
            return true;
        }
    }
    return false;
}

template <typename CharT>
inline std::basic_string_view<CharT> trimOuterSpacesAndQuotes(std::basic_string_view<CharT> s) noexcept {
    while (!s.empty() && (s.front() == static_cast<CharT>(' ') || s.front() == static_cast<CharT>('\t'))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == static_cast<CharT>(' ') || s.back() == static_cast<CharT>('\t'))) {
        s.remove_suffix(1);
    }
    if (s.size() >= 2 && s.front() == static_cast<CharT>('"') && s.back() == static_cast<CharT>('"')) {
        s.remove_prefix(1);
        s.remove_suffix(1);
    }
    return s;
}

// 严格校验 Windows 盘符绝对路径基础语法（供目录与文件路径共用）：
// - 拒绝空串、控制字符、嵌入引号、UNC/设备/NT 命名空间前缀；
// - 要求 ^[A-Za-z]:[\\/] 开头；
// - 拒绝盘符后任意冒号（NTFS ADS 备用数据流）；
// - 拒绝任意 `.` 或 `..` 段，以及任何段的尾随点号或尾随空格。
template <typename CharT>
inline bool isValidWindowsDriveAbsolutePathImpl(std::basic_string_view<CharT> raw, bool allowTrailingSep) noexcept {
    if (raw.size() < 3) return false;
    if (hasControlChars(raw)) return false;
    for (CharT ch : raw) {
        if (ch == static_cast<CharT>('"')) return false;
    }
    // 阻断 UNC / 设备前缀（\\、//、\/、/\）与 NT 对象命名空间（\??\）
    if (isPathSep(raw[0]) && isPathSep(raw[1])) return false;
    if (raw.size() >= 4 && isPathSep(raw[0]) && raw[1] == static_cast<CharT>('?') &&
        raw[2] == static_cast<CharT>('?') && isPathSep(raw[3])) {
        return false;
    }
    // 严格要求盘符绝对路径 C:\... 或 C:/...
    if (!isAsciiAlpha(raw[0]) || raw[1] != static_cast<CharT>(':') || !isPathSep(raw[2])) {
        return false;
    }
    // 拒绝盘符后的任何冒号（NTFS ADS）
    for (size_t i = 2; i < raw.size(); ++i) {
        if (raw[i] == static_cast<CharT>(':')) {
            return false;
        }
    }
    if (!allowTrailingSep && isPathSep(raw.back())) {
        return false;
    }

    size_t pos = 3;
    while (pos < raw.size()) {
        size_t next = pos;
        while (next < raw.size() && !isPathSep(raw[next])) {
            ++next;
        }
        const std::basic_string_view<CharT> seg = raw.substr(pos, next - pos);
        if (seg == std::basic_string_view<CharT>{} && next < raw.size()) {
            // 跳过连续分隔符仅在目录校验时容忍；文件路径中拒绝空段（如 C:\a\\b.exe）
            if (!allowTrailingSep) return false;
        } else if (!seg.empty()) {
            if ((seg.size() == 1 && seg[0] == static_cast<CharT>('.')) ||
                (seg.size() == 2 && seg[0] == static_cast<CharT>('.') && seg[1] == static_cast<CharT>('.'))) {
                return false;
            }
            if (seg.back() == static_cast<CharT>('.') || seg.back() == static_cast<CharT>(' ')) {
                return false;
            }
        }
        if (next >= raw.size()) break;
        pos = next + 1;
    }
    return true;
}

template <typename CharT>
inline std::vector<std::basic_string<CharT>> normalizeDriveComponents(std::basic_string_view<CharT> raw) {
    std::vector<std::basic_string<CharT>> parts;
    if (raw.size() < 3 || !isAsciiAlpha(raw[0]) || raw[1] != static_cast<CharT>(':') || !isPathSep(raw[2])) {
        return parts;
    }
    std::basic_string<CharT> drive;
    drive.push_back(asciiToLower(raw[0]));
    drive.push_back(static_cast<CharT>(':'));
    parts.push_back(std::move(drive));

    size_t pos = 3;
    while (pos < raw.size()) {
        size_t next = pos;
        while (next < raw.size() && !isPathSep(raw[next])) {
            ++next;
        }
        const auto seg = raw.substr(pos, next - pos);
        if (!seg.empty() && !(seg.size() == 1 && seg[0] == static_cast<CharT>('.'))) {
            parts.push_back(asciiLowerStr(seg));
        }
        if (next >= raw.size()) break;
        pos = next + 1;
    }
    return parts;
}

template <typename CharT>
inline bool pathsEqualNormalized(const std::vector<std::basic_string<CharT>>& a,
                                 const std::vector<std::basic_string<CharT>>& b) noexcept {
    return !a.empty() && a == b;
}

template <typename CharT>
inline bool isPathUnderOrEqualPrefix(const std::vector<std::basic_string<CharT>>& cand,
                                     const std::vector<std::basic_string<CharT>>& prefix) noexcept {
    if (prefix.empty() || cand.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (cand[i] != prefix[i]) return false;
    }
    return true;
}

template <typename CharT>
inline bool isSafeCliExecutablePathImpl(std::basic_string_view<CharT> path, bool allowCmd) noexcept {
    if (!isValidWindowsDriveAbsolutePathImpl(path, false)) {
        return false;
    }
    // 必须包含文件名部分（不能仅为盘符根目录）
    size_t lastSep = path.size();
    for (size_t i = path.size(); i > 0; --i) {
        if (isPathSep(path[i - 1])) {
            lastSep = i - 1;
            break;
        }
    }
    if (lastSep >= path.size() - 1) return false;
    const auto fileName = path.substr(lastSep + 1);
    if (fileName.size() <= 4) return false; // 至少 1 个基名字符 + ".exe"

    static constexpr CharT kExe[] = {static_cast<CharT>('.'), static_cast<CharT>('e'),
                                     static_cast<CharT>('x'), static_cast<CharT>('e')};
    static constexpr CharT kCmd[] = {static_cast<CharT>('.'), static_cast<CharT>('c'),
                                     static_cast<CharT>('m'), static_cast<CharT>('d')};
    if (endsWithAsciiIgnoreCase(fileName, std::basic_string_view<CharT>(kExe, 4))) {
        return true;
    }
    if (allowCmd && endsWithAsciiIgnoreCase(fileName, std::basic_string_view<CharT>(kCmd, 4))) {
        return true;
    }
    return false;
}

template <typename CharT>
inline std::vector<std::basic_string<CharT>> splitAndSanitizeWindowsPathEnvImpl(
    std::basic_string_view<CharT> pathEnv,
    const std::vector<std::basic_string<CharT>>& untrustedDirs,
    const std::vector<std::basic_string<CharT>>& trustedPrefixes) {
    std::vector<std::vector<std::basic_string<CharT>>> untrustedNorm;
    untrustedNorm.reserve(untrustedDirs.size());
    for (const auto& u : untrustedDirs) {
        const auto trimmed = trimOuterSpacesAndQuotes(std::basic_string_view<CharT>(u));
        if (isValidWindowsDriveAbsolutePathImpl(trimmed, true)) {
            auto parts = normalizeDriveComponents(trimmed);
            if (!parts.empty()) untrustedNorm.push_back(std::move(parts));
        }
    }

    std::vector<std::vector<std::basic_string<CharT>>> trustedNorm;
    trustedNorm.reserve(trustedPrefixes.size());
    for (const auto& t : trustedPrefixes) {
        const auto trimmed = trimOuterSpacesAndQuotes(std::basic_string_view<CharT>(t));
        if (isValidWindowsDriveAbsolutePathImpl(trimmed, true)) {
            auto parts = normalizeDriveComponents(trimmed);
            if (!parts.empty()) trustedNorm.push_back(std::move(parts));
        }
    }

    std::vector<std::basic_string<CharT>> out;
    std::vector<std::vector<std::basic_string<CharT>>> seenNorm;

    size_t pos = 0;
    while (pos <= pathEnv.size()) {
        size_t next = pathEnv.find(static_cast<CharT>(';'), pos);
        const auto rawSeg = (next == std::basic_string_view<CharT>::npos)
                                ? pathEnv.substr(pos)
                                : pathEnv.substr(pos, next - pos);
        const auto seg = trimOuterSpacesAndQuotes(rawSeg);
        if (!seg.empty() && isValidWindowsDriveAbsolutePathImpl(seg, true)) {
            auto norm = normalizeDriveComponents(seg);
            if (!norm.empty()) {
                bool isTrustedPrefix = false;
                for (const auto& tp : trustedNorm) {
                    if (isPathUnderOrEqualPrefix(norm, tp)) {
                        isTrustedPrefix = true;
                        break;
                    }
                }
                bool isUntrusted = false;
                if (!isTrustedPrefix) {
                    for (const auto& ud : untrustedNorm) {
                        if (pathsEqualNormalized(norm, ud)) {
                            isUntrusted = true;
                            break;
                        }
                    }
                }
                if (!isUntrusted) {
                    bool dup = false;
                    for (const auto& s : seenNorm) {
                        if (s == norm) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        seenNorm.push_back(std::move(norm));
                        out.emplace_back(seg);
                    }
                }
            }
        }
        if (next == std::basic_string_view<CharT>::npos) break;
        pos = next + 1;
    }
    return out;
}

template <typename CharT>
inline bool isAllowedReparseAliasDirectoryImpl(std::basic_string_view<CharT> dir,
                                               std::basic_string_view<CharT> localAppData) {
    if (!isValidWindowsDriveAbsolutePathImpl(dir, true) ||
        !isValidWindowsDriveAbsolutePathImpl(localAppData, true)) {
        return false;
    }
    const auto dirParts = normalizeDriveComponents(dir);
    auto baseParts = normalizeDriveComponents(localAppData);
    if (dirParts.empty() || baseParts.empty()) return false;

    auto mk = [](const char* ascii) {
        std::basic_string<CharT> s;
        for (const char* p = ascii; *p; ++p) s.push_back(static_cast<CharT>(*p));
        return s;
    };

    auto winApps = baseParts;
    winApps.push_back(mk("microsoft"));
    winApps.push_back(mk("windowsapps"));
    if (pathsEqualNormalized(dirParts, winApps)) {
        return true;
    }

    auto wingetLinks = baseParts;
    wingetLinks.push_back(mk("microsoft"));
    wingetLinks.push_back(mk("winget"));
    wingetLinks.push_back(mk("links"));
    if (pathsEqualNormalized(dirParts, wingetLinks)) {
        return true;
    }
    return false;
}

} // namespace detail

inline bool isSafeAbsoluteWindowsDirPath(std::string_view dir) noexcept {
    return detail::isValidWindowsDriveAbsolutePathImpl(dir, true);
}

inline bool isSafeAbsoluteWindowsDirPath(std::wstring_view dir) noexcept {
    return detail::isValidWindowsDriveAbsolutePathImpl(dir, true);
}

inline bool isSafeCliExecutablePath(std::string_view path, bool allowCmd = false) noexcept {
    return detail::isSafeCliExecutablePathImpl(path, allowCmd);
}

inline bool isSafeCliExecutablePath(std::wstring_view path, bool allowCmd = false) noexcept {
    return detail::isSafeCliExecutablePathImpl(path, allowCmd);
}

inline std::vector<std::string> splitAndSanitizeWindowsPathEnv(
    std::string_view pathEnv,
    const std::vector<std::string>& untrustedDirs,
    const std::vector<std::string>& trustedPrefixes = {}) {
    return detail::splitAndSanitizeWindowsPathEnvImpl(pathEnv, untrustedDirs, trustedPrefixes);
}

inline std::vector<std::wstring> splitAndSanitizeWindowsPathEnv(
    std::wstring_view pathEnv,
    const std::vector<std::wstring>& untrustedDirs,
    const std::vector<std::wstring>& trustedPrefixes = {}) {
    return detail::splitAndSanitizeWindowsPathEnvImpl(pathEnv, untrustedDirs, trustedPrefixes);
}

inline bool isAllowedReparseAliasDirectory(std::string_view dir, std::string_view localAppData) {
    return detail::isAllowedReparseAliasDirectoryImpl(dir, localAppData);
}

inline bool isAllowedReparseAliasDirectory(std::wstring_view dir, std::wstring_view localAppData) {
    return detail::isAllowedReparseAliasDirectoryImpl(dir, localAppData);
}

inline bool isPathInUntrustedDirs(std::wstring_view candidateFilePath,
                                  const std::vector<std::wstring>& untrustedDirs) {
    if (!isSafeCliExecutablePath(candidateFilePath, true)) return true;
    const auto candParts = detail::normalizeDriveComponents(candidateFilePath);
    if (candParts.size() < 2) return true;
    std::vector<std::wstring> parentParts(candParts.begin(), candParts.end() - 1);
    for (const auto& u : untrustedDirs) {
        if (!isSafeAbsoluteWindowsDirPath(u)) continue;
        const auto uParts = detail::normalizeDriveComponents(std::wstring_view(u));
        if (!uParts.empty() && parentParts == uParts) {
            return true;
        }
    }
    return false;
}

#ifdef _WIN32

namespace win32 {

inline std::wstring readEnvVarW(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0 || needed > 32768u) return {};
    std::wstring out(needed, L'\0');
    const DWORD got = GetEnvironmentVariableW(name, out.data(), needed);
    if (got == 0 || got >= needed) return {};
    out.resize(got);
    return out;
}

inline std::vector<std::wstring> collectUntrustedSearchDirsW() {
    std::vector<std::wstring> dirs;
    wchar_t buf[32768]{};
    const DWORD cwdLen = GetCurrentDirectoryW(static_cast<DWORD>(std::size(buf)), buf);
    if (cwdLen > 0 && cwdLen < std::size(buf)) {
        dirs.emplace_back(buf, cwdLen);
    }
    const DWORD selfLen = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (selfLen > 0 && selfLen < std::size(buf)) {
        const auto appDir = std::filesystem::path(std::wstring(buf, selfLen)).parent_path().wstring();
        if (!appDir.empty()) dirs.push_back(appDir);
    }
    return dirs;
}

inline std::wstring expandLongPathIfPossibleW(const std::wstring& p) {
    if (p.empty()) return {};
    const DWORD needed = GetLongPathNameW(p.c_str(), nullptr, 0);
    if (needed == 0 || needed > 32768u) return p;
    std::wstring out(needed, L'\0');
    const DWORD got = GetLongPathNameW(p.c_str(), out.data(), needed);
    if (got == 0 || got >= needed) return p;
    out.resize(got);
    return out;
}

inline std::vector<std::wstring> expandUntrustedDirsW(const std::vector<std::wstring>& untrustedDirs) {
    std::vector<std::wstring> out;
    out.reserve(untrustedDirs.size() * 2);
    for (const auto& d : untrustedDirs) {
        if (d.empty()) continue;
        out.push_back(d);
        const std::wstring expanded = expandLongPathIfPossibleW(d);
        if (!expanded.empty() && expanded != d) {
            out.push_back(expanded);
        }
    }
    return out;
}

/// 校验候选本地 CLI 可执行文件：
/// 1) 强制盘符绝对路径与严格 .exe（allowCmd==true 时允许 .cmd）语法；
/// 2) 检查文件属性存在且非目录；
/// 3) 拒绝任意重解析点（仅显式兼容 %LOCALAPPDATA%\Microsoft\WindowsApps 与 WinGet\Links 别名目录）；
/// 4) 对常规文件通过 GetFinalPathNameByHandleW 校验真实落盘路径非 UNC、无重解析逃逸且不落入低信任目录。
inline std::filesystem::path verifyTrustedCliFileW(const std::filesystem::path& candidate,
                                                   bool allowCmd,
                                                   const std::wstring& localAppData,
                                                   const std::vector<std::wstring>& untrustedDirs,
                                                   bool allowInsideUntrusted = false) {
    const std::wstring raw = candidate.wstring();
    if (!isSafeCliExecutablePath(raw, allowCmd)) {
        return {};
    }
    const auto normalizedUntrusted = expandUntrustedDirsW(untrustedDirs);
    if (!allowInsideUntrusted && isPathInUntrustedDirs(raw, normalizedUntrusted)) {
        return {};
    }
    const DWORD attrs = GetFileAttributesW(raw.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return {};
    }
    const std::wstring parentDir = candidate.parent_path().wstring();
    const bool inAliasDir = !localAppData.empty() && isAllowedReparseAliasDirectory(parentDir, localAppData);

    const DWORD parentAttrs = GetFileAttributesW(parentDir.c_str());
    if (parentAttrs == INVALID_FILE_ATTRIBUTES || (parentAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return {};
    }
    if ((parentAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && !inAliasDir) {
        return {};
    }

    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        if (!inAliasDir) {
            return {};
        }
        // WindowsApps App Execution Alias（IO_REPARSE_TAG_APPEXECLINK）或 WinGet\Links 符号链接：
        // 若可正常打开，则进一步核验最终路径非 UNC；若为受保护 AppExecLink 无法直接打开，则在已确认白名单父目录下放行。
        HANDLE hAlias = CreateFileW(
            raw.c_str(),
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (hAlias != INVALID_HANDLE_VALUE) {
            wchar_t finalBuf[MAX_PATH * 4]{};
            const DWORD finalLen = GetFinalPathNameByHandleW(
                hAlias, finalBuf, static_cast<DWORD>(std::size(finalBuf)),
                FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            CloseHandle(hAlias);
            if (finalLen > 0 && finalLen < std::size(finalBuf)) {
                std::wstring finalPath(finalBuf, finalLen);
                if (finalPath.size() >= 8 && _wcsnicmp(finalPath.c_str(), L"\\\\?\\UNC\\", 8) == 0) {
                    return {};
                }
                if (finalPath.size() >= 4 && finalPath.compare(0, 4, L"\\\\?\\") == 0) {
                    finalPath.erase(0, 4);
                }
                if (!isSafeCliExecutablePath(finalPath, allowCmd)) {
                    return {};
                }
                if (!allowInsideUntrusted && isPathInUntrustedDirs(finalPath, normalizedUntrusted)) {
                    return {};
                }
            }
        }
        return candidate;
    }

    // 常规文件：以 FILE_FLAG_OPEN_REPARSE_POINT 打开核验非重解析点并解析真实规范化路径
    HANDLE hFile = CreateFileW(
        raw.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return {};
    }
    BY_HANDLE_FILE_INFORMATION bhfi{};
    const BOOL infoOk = GetFileInformationByHandle(hFile, &bhfi);
    if (!infoOk || (bhfi.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        CloseHandle(hFile);
        return {};
    }
    wchar_t finalBuf[MAX_PATH * 4]{};
    const DWORD finalLen = GetFinalPathNameByHandleW(
        hFile, finalBuf, static_cast<DWORD>(std::size(finalBuf)),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(hFile);
    if (finalLen == 0 || finalLen >= std::size(finalBuf)) {
        return {};
    }
    std::wstring finalPath(finalBuf, finalLen);
    if (finalPath.size() >= 8 && _wcsnicmp(finalPath.c_str(), L"\\\\?\\UNC\\", 8) == 0) {
        return {};
    }
    if (finalPath.size() >= 4 && finalPath.compare(0, 4, L"\\\\?\\") == 0) {
        finalPath.erase(0, 4);
    }
    if (!isSafeCliExecutablePath(finalPath, allowCmd)) {
        return {};
    }
    if (!allowInsideUntrusted && isPathInUntrustedDirs(finalPath, normalizedUntrusted)) {
        return {};
    }
    return std::filesystem::path(finalPath);
}

/// 在预设受信任目录与经安全清洗后的 PATH 目录中解析本地 CLI 可执行文件（彻底移除 SearchPathW(nullptr, ...)）。
inline std::filesystem::path findTrustedCliExecutableInDirsW(
    std::wstring_view toolName,
    const std::vector<std::filesystem::path>& presetDirs,
    std::wstring_view pathEnv,
    const std::wstring& localAppData,
    const std::vector<std::wstring>& untrustedDirs,
    bool allowCmd = false) {
    if (toolName.empty()) return {};
    for (wchar_t ch : toolName) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'.' || ch < 0x20) {
            return {};
        }
    }

    std::vector<std::wstring> trustedPrefixes;
    if (!localAppData.empty() && isSafeAbsoluteWindowsDirPath(localAppData)) {
        trustedPrefixes.push_back(localAppData);
    }
    const auto sanitizedPathDirs = splitAndSanitizeWindowsPathEnv(pathEnv, untrustedDirs, trustedPrefixes);

    auto probeExtension = [&](const std::wstring& ext, bool extAllowCmd) -> std::filesystem::path {
        const std::wstring fileName = std::wstring(toolName) + ext;
        for (const auto& d : presetDirs) {
            if (d.empty()) continue;
            auto verified = verifyTrustedCliFileW(d / fileName, extAllowCmd, localAppData, untrustedDirs, false);
            if (!verified.empty()) return verified;
        }
        for (const auto& pd : sanitizedPathDirs) {
            auto verified = verifyTrustedCliFileW(std::filesystem::path(pd) / fileName, extAllowCmd, localAppData, untrustedDirs, false);
            if (!verified.empty()) return verified;
        }
        return {};
    };

    if (auto exe = probeExtension(L".exe", false); !exe.empty()) {
        return exe;
    }
    if (allowCmd) {
        if (auto cmd = probeExtension(L".cmd", true); !cmd.empty()) {
            return cmd;
        }
    }
    return {};
}

} // namespace win32

#endif // _WIN32

} // namespace island::cli_path_security
