#pragma once

#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>

namespace island {

inline constexpr std::size_t kMaxVersionTagLength = 32;

inline bool isAsciiDigit(wchar_t ch) noexcept {
    return ch >= L'0' && ch <= L'9';
}

inline bool isAsciiAlphaNum(wchar_t ch) noexcept {
    return (ch >= L'0' && ch <= L'9') ||
           (ch >= L'A' && ch <= L'Z') ||
           (ch >= L'a' && ch <= L'z');
}

// Strict semantic version allowlist shared by UpdaterService and DotIsle.Updater:
// - non-empty and <= 32 characters
// - matches ^\d+\.\d+\.\d+(-[A-Za-z0-9.]+)?$
// - prerelease label cannot start or end with '.' or contain consecutive '..'
inline bool isValidVersionTag(std::wstring_view tag) noexcept {
    if (tag.empty() || tag.size() > kMaxVersionTagLength) return false;

    std::size_t pos = 0;
    for (int part = 0; part < 3; ++part) {
        if (part > 0) {
            if (pos >= tag.size() || tag[pos] != L'.') return false;
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < tag.size() && isAsciiDigit(tag[pos])) ++pos;
        if (pos == start) return false;
    }

    if (pos == tag.size()) return true;
    if (tag[pos] != L'-') return false;
    ++pos;

    if (pos >= tag.size()) return false;
    if (tag[pos] == L'.' || tag.back() == L'.') return false;

    wchar_t prev = L'\0';
    for (; pos < tag.size(); ++pos) {
        const wchar_t ch = tag[pos];
        if (ch == L'.') {
            if (prev == L'.') return false;
        } else if (!isAsciiAlphaNum(ch)) {
            return false;
        }
        prev = ch;
    }
    return true;
}

inline std::filesystem::path stripTrailingSeparator(std::filesystem::path p) {
    p = p.lexically_normal();
    while (p.has_relative_path() && p.filename().empty()) {
        p = p.parent_path();
    }
    return p;
}

// Verifies that candidate remains a direct child of baseDir after lexical normalization.
inline bool isDirectChildPath(const std::filesystem::path& baseDir, const std::filesystem::path& candidate) {
    if (baseDir.empty() || candidate.empty()) return false;
    const auto normBase = stripTrailingSeparator(baseDir);
    const auto normCand = stripTrailingSeparator(candidate);
    if (normBase.empty() || normCand.empty() || normCand == normBase) return false;

    const std::wstring name = normCand.filename().wstring();
    if (name.empty() || name == L"." || name == L".." ||
        name.find_first_of(L"/\\:") != std::wstring::npos) {
        return false;
    }

    const auto parent = stripTrailingSeparator(normCand.parent_path());
    return parent == normBase;
}

// Quotes a single argument following Windows CommandLineToArgvW escaping rules:
// - doubles backslashes immediately preceding a double quote, and escapes the quote
// - doubles trailing backslashes before the closing quote
inline std::wstring quoteWindowsArg(std::wstring_view arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\r\n\v\"") == std::wstring_view::npos) {
        return std::wstring(arg);
    }

    std::wstring out;
    out.reserve(arg.size() + 2);
    out.push_back(L'"');

    for (auto it = arg.begin(); it != arg.end(); ++it) {
        std::size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }

        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        }

        if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }

    out.push_back(L'"');
    return out;
}

inline std::wstring joinWindowsArgs(std::initializer_list<std::wstring_view> args) {
    std::wstring cmd;
    bool first = true;
    for (const auto arg : args) {
        if (!first) cmd.push_back(L' ');
        cmd += quoteWindowsArg(arg);
        first = false;
    }
    return cmd;
}

} // namespace island
