#pragma once
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace island::path_security {

inline constexpr size_t kMaxPathLength = 2048;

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
    if (text.empty() || text.size() > kMaxPathLength) return true;
    return std::ranges::any_of(text, [](wchar_t ch) { return ch < 0x20 || ch == 0x7f; });
}

inline bool hasControlCharsOrTooLongAllowEmpty(std::wstring_view text) noexcept {
    if (text.size() > kMaxPathLength) return true;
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

// Rejects UNC paths (\\host\share, //host/share, \\?\UNC\...), device paths (\\.\...),
// relative paths, ".." traversal segments, NTFS ADS extra colons, and control chars.
// Strictly requires a local Windows drive-letter absolute path (e.g. C:\... or C:/...).
inline bool isSafeLocalDrivePathSyntax(std::wstring_view raw) noexcept {
    if (hasControlCharsOrTooLong(raw)) return false;
    if (raw.starts_with(L"\\\\") || raw.starts_with(L"//") || raw.starts_with(L"\\?") || raw.starts_with(L"/?") ||
        raw.starts_with(L"\\.") || raw.starts_with(L"/.")) {
        return false;
    }
    if (raw.size() < 3 || !isAsciiAlpha(raw[0]) || raw[1] != L':' || (raw[2] != L'\\' && raw[2] != L'/')) {
        return false;
    }
    if (raw.find(L':', 2) != std::wstring_view::npos) return false;
    if (hasDotDotSegment(raw, 3)) return false;
    return true;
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

inline bool resolveSafeCanonicalPath(const std::filesystem::path& rawPath, std::filesystem::path& outCanonical,
                                     std::wstring& outNormalized) {
    std::error_code ec;
    auto canonicalPath = std::filesystem::canonical(rawPath, ec);
    if (ec) return false;

    const std::wstring resolvedW = canonicalPath.wstring();
#ifdef _WIN32
    if (!isSafeCanonicalWindowsPath(resolvedW)) {
        return false;
    }
#else
    if (hasControlCharsOrTooLong(resolvedW) || resolvedW.starts_with(L"//") || resolvedW.starts_with(L"\\\\") ||
        resolvedW.find(L':') != std::wstring::npos) {
        return false;
    }
#endif

    outCanonical = std::move(canonicalPath);
    outNormalized = normalizeCanonicalOutput(resolvedW);
    return true;
}

} // namespace island::path_security
