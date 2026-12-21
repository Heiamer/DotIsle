#pragma once
#include <algorithm>
#include <array>
#include <cwctype>
#include <optional>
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

inline constexpr bool isAsciiDigit(wchar_t ch) noexcept {
    return ch >= L'0' && ch <= L'9';
}

inline bool isWhitespace(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || std::iswspace(static_cast<wint_t>(ch)) != 0;
}

inline std::wstring_view trimWhitespace(std::wstring_view text) noexcept {
    while (!text.empty() && isWhitespace(text.front())) text.remove_prefix(1);
    while (!text.empty() && isWhitespace(text.back())) text.remove_suffix(1);
    return text;
}

inline bool startsWithAsciiIgnoreCase(std::wstring_view text, std::wstring_view prefix) noexcept {
    if (text.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (asciiLower(text[i]) != asciiLower(prefix[i])) return false;
    }
    return true;
}

inline bool hasControlChars(std::wstring_view value) noexcept {
    for (wchar_t ch : value) {
        if (ch == L'\0' || ch < 0x20 || ch == 0x7F) return true;
    }
    return false;
}

inline bool hasValidStringBounds(std::wstring_view value) noexcept {
    if (value.empty() || value.size() > kMaxTargetLength) return false;
    if (isWhitespace(value.front()) || isWhitespace(value.back())) return false;
    return !hasControlChars(value);
}

inline bool isValidPort(std::wstring_view port) noexcept {
    if (port.empty() || port.size() > 5 || port.front() == L'0') return false;
    unsigned value = 0;
    for (wchar_t ch : port) {
        if (!isAsciiDigit(ch)) return false;
        value = value * 10u + static_cast<unsigned>(ch - L'0');
    }
    return value >= 1u && value <= 65535u;
}

inline bool hasBlockedExtension(std::wstring_view segment, bool allowAppBinaries) noexcept {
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

    if (!allowAppBinaries && (ext == L".exe" || ext == L".lnk")) {
        return true;
    }

    static constexpr std::array<std::wstring_view, 26> kBlockedScriptExtensions{{
        L".bat", L".cmd", L".ps1", L".vbs", L".vbe", L".js", L".jse", L".wsf",
        L".wsh", L".hta", L".scr", L".pif", L".com", L".msi", L".msp", L".msc",
        L".cpl", L".reg", L".jar", L".py",  L".pyw", L".sh", L".url", L".inf",
        L".scf", L".library-ms",
    }};
    return std::ranges::find(kBlockedScriptExtensions, std::wstring_view{ext}) != kBlockedScriptExtensions.end();
}

inline bool isSafeLocalPathImpl(std::wstring_view path, bool allowAppBinaries) noexcept {
    if (!hasValidStringBounds(path)) return false;

    // Reject UNC (\\..., //...), extended/device prefixes (\\?\, \\.\, //?/, //./), and root-relative paths.
    if (path.front() == L'\\' || path.front() == L'/') return false;

    // Require strict local drive absolute path: [A-Za-z]:\... or [A-Za-z]:/...
    if (path.size() < 3 || !isAsciiAlpha(path[0]) || path[1] != L':' ||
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
            // Reject trailing dots/whitespace on any segment to block Windows normalization bypasses (e.g. foo.exe., foo.bat.).
            if (seg.back() == L'.' || isWhitespace(seg.back())) return false;
            if (seg == L"." || seg == L"..") return false;
            lastSegment = seg;
        }
        if (sep == std::wstring_view::npos) break;
        pos = sep + 1;
    }

    if (!lastSegment.empty() && hasBlockedExtension(lastSegment, allowAppBinaries)) {
        return false;
    }
    return true;
}

} // namespace detail

struct AppFolderItem {
    std::wstring name;
    std::wstring target;
    std::wstring icon;
};

inline std::optional<AppFolderItem> parseAppFolderItem(std::wstring_view raw) {
    if (raw.empty() || raw.size() > detail::kMaxTargetLength * 2 || detail::hasControlChars(raw)) {
        return std::nullopt;
    }
    const auto p1 = raw.find(L'|');
    if (p1 == std::wstring_view::npos) {
        const auto target = detail::trimWhitespace(raw);
        if (target.empty()) return std::nullopt;
        return AppFolderItem{{}, std::wstring{target}, {}};
    }
    const auto p2 = raw.find(L'|', p1 + 1);
    if (p2 == std::wstring_view::npos) {
        const auto name = detail::trimWhitespace(raw.substr(0, p1));
        const auto target = detail::trimWhitespace(raw.substr(p1 + 1));
        if (target.empty()) return std::nullopt;
        return AppFolderItem{std::wstring{name}, std::wstring{target}, {}};
    }
    if (raw.find(L'|', p2 + 1) != std::wstring_view::npos) {
        return std::nullopt;
    }
    const auto name = detail::trimWhitespace(raw.substr(0, p1));
    const auto target = detail::trimWhitespace(raw.substr(p1 + 1, p2 - p1 - 1));
    const auto icon = detail::trimWhitespace(raw.substr(p2 + 1));
    if (target.empty()) return std::nullopt;
    return AppFolderItem{std::wstring{name}, std::wstring{target}, std::wstring{icon}};
}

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
        if (close + 1 == hostPort.size()) return true;
        if (hostPort[close + 1] != L':') return false;
        return detail::isValidPort(hostPort.substr(close + 2));
    }

    const auto colon = hostPort.find(L':');
    const auto host = hostPort.substr(0, colon);
    if (host.empty() || host == L"." || host == L"..") return false;
    if (colon != std::wstring_view::npos) {
        return detail::isValidPort(hostPort.substr(colon + 1));
    }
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
    return detail::isSafeLocalPathImpl(path, false);
}

inline bool isSafeDisplayLink(std::wstring_view url) noexcept {
    return isSafeHttpsUrl(url) || isSafeMailtoUrl(url);
}

inline bool isSafeWidgetTarget(std::wstring_view target) noexcept {
    return isSafeHttpsUrl(target) || isSafeMailtoUrl(target) || detail::isSafeLocalPathImpl(target, true);
}

} // namespace island
