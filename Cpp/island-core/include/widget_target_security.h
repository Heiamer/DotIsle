#pragma once
#include "windows_path_security.h"
#include <filesystem>
#include <string>
#include <string_view>

namespace island::widget_security {

enum class TargetActionKind {
    Invalid,
    WebUrl,
    LocalDirectory,
    LocalApp,
};

struct ValidatedWidgetTarget {
    TargetActionKind kind = TargetActionKind::Invalid;
    std::wstring target;
};

// Rejects UNC paths (\\host\share, //host/share, \\?\UNC\...), device paths (\\.\...),
// relative paths, ".." traversal segments, NTFS ADS extra colons, and control chars.
// Strictly requires a local Windows drive-letter absolute path (e.g. C:\... or C:/...).
inline bool isSafeLocalDrivePathSyntax(std::wstring_view raw) noexcept {
    return path_security::isSafeLocalDrivePathSyntax(raw);
}

inline bool isSafeHttpsUrl(std::wstring_view raw) {
    if (path_security::hasControlCharsOrTooLong(raw)) return false;
    for (wchar_t ch : raw) {
        if (ch == L' ' || ch == L'\t') return false;
    }
    const auto lower = path_security::toAsciiLower(raw);
    if (!lower.starts_with(L"https://") || raw.size() <= 8) return false;
    const wchar_t hostFirst = raw[8];
    if (hostFirst == L'/' || hostFirst == L'\\' || hostFirst == L'?' || hostFirst == L'#') return false;
    return true;
}

// Strict allowlist for desktop widget app launcher targets.
// Only permits native `.exe` executables; rejects dangerous scripts and bypasses
// (.bat, .cmd, .ps1, .vbs, .hta, .js, .jse, .wsf, .wsh, .lnk, .scr, .msi, .com, .msc, .cpl, .reg, .pif, .jar, etc.).
inline bool isAllowedLauncherFileExtension(std::wstring_view extension) {
    if (extension.empty() || extension.front() != L'.') return false;
    return path_security::toAsciiLower(extension) == L".exe";
}

inline ValidatedWidgetTarget validateResolvedFolderPath(const std::filesystem::path& rawPath) {
    std::filesystem::path canonicalPath;
    std::wstring normalizedW;
    if (!path_security::resolveSafeCanonicalPath(rawPath, canonicalPath, normalizedW)) {
        return {TargetActionKind::Invalid, {}};
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(canonicalPath, ec) || ec) {
        return {TargetActionKind::Invalid, {}};
    }
    return {TargetActionKind::LocalDirectory, std::move(normalizedW)};
}

inline ValidatedWidgetTarget validateResolvedLauncherPath(const std::filesystem::path& rawPath,
                                                          std::wstring_view originalExt) {
    std::filesystem::path canonicalPath;
    std::wstring normalizedW;
    if (!path_security::resolveSafeCanonicalPath(rawPath, canonicalPath, normalizedW)) {
        return {TargetActionKind::Invalid, {}};
    }

    std::error_code ec;
    if (std::filesystem::is_directory(canonicalPath, ec) && !ec) {
        return {TargetActionKind::LocalDirectory, std::move(normalizedW)};
    }

    ec.clear();
    if (std::filesystem::is_regular_file(canonicalPath, ec) && !ec) {
        const auto resolvedExt = canonicalPath.extension().wstring();
        if (!isAllowedLauncherFileExtension(resolvedExt)) {
            return {TargetActionKind::Invalid, {}};
        }
        if (!originalExt.empty() && !isAllowedLauncherFileExtension(originalExt)) {
            return {TargetActionKind::Invalid, {}};
        }
        return {TargetActionKind::LocalApp, std::move(normalizedW)};
    }

    return {TargetActionKind::Invalid, {}};
}

inline ValidatedWidgetTarget validateFolderTarget(std::wstring_view raw) {
    if (!isSafeLocalDrivePathSyntax(raw)) return {TargetActionKind::Invalid, {}};
    return validateResolvedFolderPath(std::filesystem::path(raw));
}

inline ValidatedWidgetTarget validateLauncherTarget(std::wstring_view raw) {
    if (isSafeHttpsUrl(raw)) {
        return {TargetActionKind::WebUrl, std::wstring(raw)};
    }
    if (!isSafeLocalDrivePathSyntax(raw)) {
        return {TargetActionKind::Invalid, {}};
    }
    const std::filesystem::path rawPath(raw);
    return validateResolvedLauncherPath(rawPath, rawPath.extension().wstring());
}

} // namespace island::widget_security
