#pragma once
#include "windows_path_security.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace island {

enum class DisplayLinkKind {
    Empty,
    WebUrl,
    LocalDirectory,
    LocalFile,
    Invalid,
};

struct DisplayLinkInfo {
    DisplayLinkKind kind = DisplayLinkKind::Invalid;
    std::wstring target;
};

inline bool isSafeExternalUrl(std::wstring_view link) {
    if (path_security::hasControlCharsOrTooLong(link)) return false;
    const auto lower = path_security::toAsciiLower(link);
    if (lower.starts_with(L"https://")) return link.size() > 8;
    if (lower.starts_with(L"http://")) return link.size() > 7;
    if (lower.starts_with(L"mailto:")) return link.size() > 7;
    return false;
}

inline bool isSafeLocalDrivePathSyntax(std::wstring_view link) noexcept {
    return path_security::isSafeLocalDrivePathSyntax(link);
}

inline bool isAllowedLocalFileExtension(std::wstring_view extension) {
    if (extension.empty() || extension.front() != L'.') return false;
    const auto lower = path_security::toAsciiLower(extension);
    // Strict allowlist of non-executable document, text, data, image, and media files.
    // Never allows .exe, .bat, .cmd, .com, .ps1, .vbs, .hta, .lnk, .scr, .msi, .js, .wsf, .msc, .cpl, .reg, etc.
    static constexpr std::array<std::wstring_view, 40> allowed{
        L".txt", L".md",   L".markdown", L".log",  L".csv", L".tsv",  L".json", L".yaml", L".yml",  L".xml",
        L".ini", L".toml", L".pdf",      L".rtf",  L".doc", L".docx", L".xls",  L".xlsx", L".ppt",  L".pptx",
        L".odt", L".ods",  L".odp",      L".png",  L".jpg", L".jpeg", L".gif",  L".bmp",  L".webp", L".ico",
        L".tif", L".tiff", L".mp3",      L".flac", L".wav", L".ogg",  L".m4a",  L".aac",  L".mp4",  L".mkv",
    };
    return std::ranges::find(allowed, lower) != allowed.end();
}

inline DisplayLinkInfo classifyResolvedLocalPath(const std::filesystem::path& rawPath, std::wstring_view originalExt) {
    std::filesystem::path canonicalPath;
    std::wstring normalizedW;
    if (!path_security::resolveSafeCanonicalPath(rawPath, canonicalPath, normalizedW)) {
        return {DisplayLinkKind::Invalid, {}};
    }

    std::error_code ec;
    if (std::filesystem::is_directory(canonicalPath, ec) && !ec) {
        return {DisplayLinkKind::LocalDirectory, std::move(normalizedW)};
    }

    ec.clear();
    if (std::filesystem::is_regular_file(canonicalPath, ec) && !ec) {
        const auto resolvedExt = canonicalPath.extension().wstring();
        if (!isAllowedLocalFileExtension(resolvedExt)) {
            return {DisplayLinkKind::Invalid, {}};
        }
        if (!originalExt.empty() && !isAllowedLocalFileExtension(originalExt)) {
            return {DisplayLinkKind::Invalid, {}};
        }
        return {DisplayLinkKind::LocalFile, std::move(normalizedW)};
    }

    return {DisplayLinkKind::Invalid, {}};
}

inline DisplayLinkInfo classifyDisplayLink(std::wstring_view link) {
    if (link.empty()) return {DisplayLinkKind::Empty, {}};
    if (isSafeExternalUrl(link)) return {DisplayLinkKind::WebUrl, std::wstring(link)};
    if (!isSafeLocalDrivePathSyntax(link)) return {DisplayLinkKind::Invalid, {}};
    const std::filesystem::path rawPath(link);
    return classifyResolvedLocalPath(rawPath, rawPath.extension().wstring());
}

inline bool displayLinkValid(std::wstring_view link) {
    const auto info = classifyDisplayLink(link);
    return info.kind != DisplayLinkKind::Invalid;
}

inline std::wstring displayLinkHint(std::wstring_view link, size_t maxUnits = 18) {
    if (path_security::hasControlCharsOrTooLong(link)) return {};
    const auto lower = path_security::toAsciiLower(link);
    std::wstring hint;
    if (lower.starts_with(L"https://") || lower.starts_with(L"http://")) {
        const size_t start = lower.starts_with(L"https://") ? 8 : 7;
        const size_t end = link.find_first_of(L"/?#", start);
        auto authority = (end == std::wstring_view::npos) ? link.substr(start) : link.substr(start, end - start);
        if (const size_t at = authority.rfind(L'@'); at != std::wstring_view::npos) {
            authority = authority.substr(at + 1);
        }
        hint = std::wstring(authority);
    } else if (lower.starts_with(L"mailto:")) {
        const size_t end = link.find(L'?', 7);
        auto addr = (end == std::wstring_view::npos) ? link.substr(7) : link.substr(7, end - 7);
        hint = std::wstring(addr);
    } else if (isSafeLocalDrivePathSyntax(link)) {
        std::wstring_view trimmed = link;
        while (trimmed.size() > 3 && (trimmed.back() == L'\\' || trimmed.back() == L'/')) {
            trimmed.remove_suffix(1);
        }
        if (trimmed.size() == 3 && trimmed[1] == L':') {
            hint.push_back(trimmed[0]);
            hint += L":\\";
        } else {
            const size_t sep = trimmed.find_last_of(L"\\/");
            hint = std::wstring(sep == std::wstring_view::npos ? trimmed : trimmed.substr(sep + 1));
        }
    }

    if (hint.size() > maxUnits && maxUnits > 1) {
        hint.resize(maxUnits - 1);
        if (!hint.empty() && hint.back() >= 0xd800 && hint.back() <= 0xdbff) {
            hint.pop_back();
        }
        hint.push_back(L'\u2026');
    }
    return hint;
}

} // namespace island
