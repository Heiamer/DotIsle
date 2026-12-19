#pragma once
#include <algorithm>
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

namespace detail {

constexpr bool isAsciiAlpha(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

constexpr wchar_t asciiLower(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

inline std::wstring toAsciiLower(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text)
        out.push_back(asciiLower(ch));
    return out;
}

inline bool hasControlCharsOrTooLong(std::wstring_view text) noexcept {
    if (text.empty() || text.size() > 2048) return true;
    return std::ranges::any_of(text, [](wchar_t ch) { return ch < 0x20 || ch == 0x7f; });
}

inline bool hasDotDotSegment(std::wstring_view text, size_t startPos) noexcept {
    size_t pos = startPos;
    while (pos <= text.size()) {
        const size_t sep = text.find_first_of(L"\\/", pos);
        const auto segment = (sep == std::wstring_view::npos) ? text.substr(pos) : text.substr(pos, sep - pos);
        if (segment == L"..") return true;
        if (sep == std::wstring_view::npos) break;
        pos = sep + 1;
    }
    return false;
}

inline bool isSafeCanonicalWindowsPath(std::wstring_view resolved) noexcept {
    if (hasControlCharsOrTooLong(resolved)) return false;
    if (resolved.starts_with(L"\\\\?\\")) {
        // Reject \\?\UNC\... remote shares; only allow \\?\X:\...
        if (resolved.size() < 7 || !isAsciiAlpha(resolved[4]) || resolved[5] != L':' || resolved[6] != L'\\') {
            return false;
        }
        return resolved.find(L':', 6) == std::wstring_view::npos;
    }
    if (resolved.starts_with(L"\\\\") || resolved.starts_with(L"//")) return false;
    if (resolved.size() < 3 || !isAsciiAlpha(resolved[0]) || resolved[1] != L':' ||
        (resolved[2] != L'\\' && resolved[2] != L'/')) {
        return false;
    }
    return resolved.find(L':', 2) == std::wstring_view::npos;
}

inline std::wstring normalizeCanonicalOutput(std::wstring resolved) {
#ifdef _WIN32
    if (resolved.starts_with(L"\\\\?\\") && resolved.size() >= 7 && isAsciiAlpha(resolved[4]) && resolved[5] == L':' &&
        resolved[6] == L'\\') {
        resolved.erase(0, 4);
    }
#endif
    return resolved;
}

} // namespace detail

// Rejects UNC paths (\\host\share, //host/share, \\?\UNC\...), device paths (\\.\...),
// relative paths, ".." traversal segments, NTFS ADS extra colons, and control chars.
// Strictly requires a local Windows drive-letter absolute path (e.g. C:\... or C:/...).
inline bool isSafeLocalDrivePathSyntax(std::wstring_view raw) noexcept {
    if (detail::hasControlCharsOrTooLong(raw)) return false;
    if (raw.starts_with(L"\\\\") || raw.starts_with(L"//") || raw.starts_with(L"\\?") || raw.starts_with(L"/?") ||
        raw.starts_with(L"\\.") || raw.starts_with(L"/.")) {
        return false;
    }
    if (raw.size() < 3 || !detail::isAsciiAlpha(raw[0]) || raw[1] != L':' || (raw[2] != L'\\' && raw[2] != L'/')) {
        return false;
    }
    if (raw.find(L':', 2) != std::wstring_view::npos) return false;
    if (detail::hasDotDotSegment(raw, 3)) return false;
    return true;
}

inline bool isSafeHttpsUrl(std::wstring_view raw) {
    if (detail::hasControlCharsOrTooLong(raw)) return false;
    for (wchar_t ch : raw) {
        if (ch == L' ' || ch == L'\t') return false;
    }
    const auto lower = detail::toAsciiLower(raw);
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
    return detail::toAsciiLower(extension) == L".exe";
}

inline ValidatedWidgetTarget validateResolvedFolderPath(const std::filesystem::path& rawPath) {
    std::error_code ec;
    const auto canonicalPath = std::filesystem::canonical(rawPath, ec);
    if (ec) return {TargetActionKind::Invalid, {}};

    const std::wstring resolvedW = canonicalPath.wstring();
#ifdef _WIN32
    if (!detail::isSafeCanonicalWindowsPath(resolvedW)) {
        return {TargetActionKind::Invalid, {}};
    }
#else
    if (detail::hasControlCharsOrTooLong(resolvedW) || resolvedW.starts_with(L"//") || resolvedW.starts_with(L"\\\\") ||
        resolvedW.find(L':') != std::wstring::npos) {
        return {TargetActionKind::Invalid, {}};
    }
#endif

    ec.clear();
    if (!std::filesystem::is_directory(canonicalPath, ec) || ec) {
        return {TargetActionKind::Invalid, {}};
    }
    return {TargetActionKind::LocalDirectory, detail::normalizeCanonicalOutput(resolvedW)};
}

inline ValidatedWidgetTarget validateResolvedLauncherPath(const std::filesystem::path& rawPath,
                                                          std::wstring_view originalExt) {
    std::error_code ec;
    const auto canonicalPath = std::filesystem::canonical(rawPath, ec);
    if (ec) return {TargetActionKind::Invalid, {}};

    const std::wstring resolvedW = canonicalPath.wstring();
#ifdef _WIN32
    if (!detail::isSafeCanonicalWindowsPath(resolvedW)) {
        return {TargetActionKind::Invalid, {}};
    }
#else
    if (detail::hasControlCharsOrTooLong(resolvedW) || resolvedW.starts_with(L"//") || resolvedW.starts_with(L"\\\\") ||
        resolvedW.find(L':') != std::wstring::npos) {
        return {TargetActionKind::Invalid, {}};
    }
#endif

    ec.clear();
    if (std::filesystem::is_directory(canonicalPath, ec) && !ec) {
        return {TargetActionKind::LocalDirectory, detail::normalizeCanonicalOutput(resolvedW)};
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
        return {TargetActionKind::LocalApp, detail::normalizeCanonicalOutput(resolvedW)};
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
