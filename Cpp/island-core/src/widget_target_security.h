#pragma once
#include <algorithm>
#include <array>
#include <cwctype>
#include <string>
#include <string_view>

namespace island {

namespace detail {

inline constexpr std::size_t kMaxTargetLength = 2048;

inline constexpr wchar_t asciiLower(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

inline constexpr bool isAsciiAlpha(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

inline bool isWhitespace(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || std::iswspace(static_cast<wint_t>(ch)) != 0;
}

inline bool startsWithAsciiIgnoreCase(std::wstring_view text, std::wstring_view prefix) noexcept {
    if (text.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (asciiLower(text[i]) != asciiLower(prefix[i])) return false;
    }
    return true;
}

inline bool hasValidStringBounds(std::wstring_view value) noexcept {
    if (value.empty() || value.size() > kMaxTargetLength) return false;
    if (isWhitespace(value.front()) || isWhitespace(value.back())) return false;
    for (wchar_t ch : value) {
        if (ch == L'\0' || ch < 0x20 || ch == 0x7F) return false;
    }
    return true;
}

inline bool hasBlockedExtension(std::wstring_view segment) noexcept {
    while (!segment.empty() && (segment.back() == L'.' || isWhitespace(segment.back()))) {
        segment.remove_suffix(1);
    }
    const auto dot = segment.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return false;
    const auto rawExt = segment.substr(dot);
    if (rawExt.size() <= 1 || rawExt.size() > 16) return false;

    std::wstring ext;
    ext.reserve(rawExt.size());
    for (wchar_t ch : rawExt) ext.push_back(asciiLower(ch));

    static constexpr std::array<std::wstring_view, 28> kBlockedExtensions{{
        L".exe", L".bat", L".cmd", L".ps1", L".vbs", L".vbe", L".js", L".jse",
        L".wsf", L".wsh", L".hta", L".scr", L".pif", L".com", L".msi", L".msp",
        L".msc", L".cpl", L".lnk", L".reg", L".jar", L".py",  L".pyw", L".sh",
        L".url", L".inf", L".scf", L".library-ms",
    }};
    return std::ranges::find(kBlockedExtensions, std::wstring_view{ext}) != kBlockedExtensions.end();
}

} // namespace detail

inline bool isSafeHttpsUrl(std::wstring_view url) noexcept {
    if (!detail::hasValidStringBounds(url)) return false;
    if (!detail::startsWithAsciiIgnoreCase(url, L"https://")) return false;

    const auto rest = url.substr(8);
    const auto endAuthority = rest.find_first_of(L"/?#");
    const auto authority = rest.substr(0, endAuthority);
    if (authority.empty()) return false;

    for (wchar_t ch : authority) {
        if (detail::isWhitespace(ch) || ch == L'\\') return false;
    }

    auto hostPort = authority;
    const auto at = hostPort.rfind(L'@');
    if (at != std::wstring_view::npos) {
        hostPort = hostPort.substr(at + 1);
        if (hostPort.empty()) return false;
    }

    if (hostPort.front() == L'[') {
        const auto close = hostPort.find(L']');
        if (close == std::wstring_view::npos || close <= 1) return false;
        return true;
    }

    const auto colon = hostPort.find(L':');
    const auto host = hostPort.substr(0, colon);
    if (host.empty() || host == L"." || host == L"..") return false;
    return true;
}

inline bool isSafeMailtoUrl(std::wstring_view url) noexcept {
    if (!detail::hasValidStringBounds(url)) return false;
    if (!detail::startsWithAsciiIgnoreCase(url, L"mailto:")) return false;

    const auto rest = url.substr(7);
    if (rest.empty() || rest.front() == L'/' || rest.front() == L'\\') return false;

    const auto query = rest.find(L'?');
    const auto recipient = rest.substr(0, query);
    if (recipient.empty()) return false;
    for (wchar_t ch : recipient) {
        if (detail::isWhitespace(ch) || ch == L'/' || ch == L'\\') return false;
    }
    const auto at = recipient.find(L'@');
    return at != std::wstring_view::npos && at > 0 && at + 1 < recipient.size();
}

inline bool isSafeLocalPath(std::wstring_view path) noexcept {
    if (!detail::hasValidStringBounds(path)) return false;

    // Reject UNC (\\..., //...), extended/device prefixes (\\?\, \\.\, //?/, //./), and root-relative paths.
    if (path.front() == L'\\' || path.front() == L'/') return false;

    // Require strict local drive absolute path: [A-Za-z]:\... or [A-Za-z]:/...
    if (path.size() < 3 || !detail::isAsciiAlpha(path[0]) || path[1] != L':' ||
        (path[2] != L'\\' && path[2] != L'/')) {
        return false;
    }

    // Reject NTFS Alternate Data Streams (e.g. C:\a.txt:evil.exe) and any extra colons or illegal path chars.
    if (path.find(L':', 2) != std::wstring_view::npos) return false;
    if (path.find_first_of(L"?*\"<>|") != std::wstring_view::npos) return false;

    std::wstring_view tail = path.substr(3);
    std::wstring_view lastSegment;
    std::size_t pos = 0;
    while (pos <= tail.size()) {
        const auto sep = tail.find_first_of(L"\\/", pos);
        const auto seg = (sep == std::wstring_view::npos) ? tail.substr(pos) : tail.substr(pos, sep - pos);
        if (!seg.empty()) {
            auto trimmed = seg;
            while (!trimmed.empty() && (trimmed.back() == L'.' || detail::isWhitespace(trimmed.back()))) {
                trimmed.remove_suffix(1);
            }
            if (trimmed.empty() || seg == L"." || seg == L".." || trimmed == L"." || trimmed == L"..") {
                return false;
            }
            lastSegment = seg;
        }
        if (sep == std::wstring_view::npos) break;
        pos = sep + 1;
    }

    if (!lastSegment.empty() && detail::hasBlockedExtension(lastSegment)) {
        return false;
    }
    return true;
}

inline bool isSafeDisplayLink(std::wstring_view url) noexcept {
    return isSafeHttpsUrl(url) || isSafeMailtoUrl(url);
}

inline bool isSafeWidgetTarget(std::wstring_view target) noexcept {
    return isSafeHttpsUrl(target) || isSafeLocalPath(target);
}

} // namespace island
