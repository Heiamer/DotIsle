#pragma once
// Pure C++23 extensions icon specification validator and extensions-v1.json registry loader.
// Extracted from Cpp/island-core/src/extensions.cpp for isolated unit testing.

#include "json_util.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace island::extensions_parser {

inline constexpr unsigned kMaxPlugins = 32u;
inline constexpr unsigned kMaxDisplays = 16u;
inline constexpr size_t kMaxRegistryBytes = 256u << 10;

inline bool builtinIcon(std::wstring_view name) noexcept {
    static constexpr std::wstring_view kNames[]{
        L"check",    L"success", L"info",    L"warning", L"error",   L"fail",     L"download", L"upload",
        L"music",    L"bell",    L"star",    L"heart",   L"folder",  L"file",     L"link",     L"play",
        L"pause",    L"stop",    L"refresh", L"sync",    L"loading", L"settings", L"weather",  L"battery",
        L"calendar", L"lock",    L"mail",    L"chat",    L"rocket",  L"code",     L"timer",    L"home"};
    return std::ranges::find(kNames, name) != std::end(kNames);
}

inline bool iconSpecValid(const std::wstring& icon) {
    if (icon.empty()) return true;
    if (icon.size() > 44000u) return false;
    if (icon.starts_with(L"data:image/")) {
        const auto comma = icon.find(L',');
        if (comma == std::wstring::npos) return false;
        const auto header = std::wstring_view(icon).substr(5u, comma - 5u);
        if (!header.starts_with(L"image/") || !header.ends_with(L";base64") || header.size() <= 13u) return false;
        const auto mime = header.substr(6u, header.size() - 13u);
        if (mime != L"png" && mime != L"jpeg" && mime != L"jpg" && mime != L"bmp" && mime != L"gif" && mime != L"ico" &&
            mime != L"x-icon") {
            return false;
        }
        const auto payload = std::wstring_view(icon).substr(comma + 1u);
        if (payload.empty() || payload.size() > 40000u) return false;
        return std::ranges::all_of(payload, [](wchar_t ch) noexcept {
            return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') ||
                   ch == L'+' || ch == L'/' || ch == L'=' || ch == L'\r' || ch == L'\n';
        });
    }
    if (icon.starts_with(L"builtin:")) return builtinIcon(std::wstring_view(icon).substr(8u));
    if (builtinIcon(icon)) return true;
    if (icon.size() < 3u || icon[1] != L':' || (icon[2] != L'\\' && icon[2] != L'/') ||
        icon.find(L'\0') != std::wstring::npos) {
        return false;
    }
    auto ext = std::filesystem::path(icon).extension().wstring();
    std::ranges::transform(ext, ext.begin(), [](wchar_t ch) noexcept {
        return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch)));
    });
    if (ext != L".png" && ext != L".jpg" && ext != L".jpeg" && ext != L".bmp" && ext != L".gif" && ext != L".ico") {
        return false;
    }
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::path(icon), ec);
}

inline bool identifier(std::wstring_view text) noexcept {
    return !text.empty() && text.size() <= 64u && text.front() != L'.' && text.back() != L'.' &&
           text.find(L"..") == std::wstring_view::npos &&
           text.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789.-") == std::wstring_view::npos;
}

inline bool bindingValid(std::wstring_view path) noexcept {
    return !path.empty() && path.size() <= 128u && path.front() != L'.' && path.back() != L'.' &&
           path.find(L"..") == std::wstring_view::npos &&
           path.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") ==
               std::wstring_view::npos;
}

inline std::wstring shortText(std::wstring text, size_t maxUnits) {
    std::erase_if(text, [](wchar_t ch) noexcept { return std::iswcntrl(static_cast<wint_t>(ch)) != 0; });
    if (text.size() > maxUnits) {
        text.resize(maxUnits);
        if (!text.empty() && text.back() >= 0xd800 && text.back() <= 0xdbff) text.pop_back();
    }
    return text;
}

inline bool isValidLocalDrivePath(std::wstring_view raw) noexcept {
    return raw.size() >= 3u && raw.size() < 32767u && raw[1] == L':' && (raw[2] == L'\\' || raw[2] == L'/') &&
           raw.find(L'\0') == std::wstring_view::npos;
}

struct RegistryEntry {
    std::wstring id;
    std::wstring path;
    bool enabled = false;
};

struct RegistryLoadResult {
    bool ok = true;
    bool filePresent = false;
    std::wstring error;
    std::vector<RegistryEntry> entries;
};

inline std::wstring utf8ToWide(std::string_view s) {
    std::wstring out;
    out.reserve(s.size());
    auto appendCodePoint = [&](uint32_t cp) {
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                out.push_back(static_cast<wchar_t>(cp));
            } else {
                const uint32_t v = cp - 0x10000u;
                out.push_back(static_cast<wchar_t>(0xD800u + (v >> 10)));
                out.push_back(static_cast<wchar_t>(0xDC00u + (v & 0x3FFu)));
            }
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    };
    auto isCont = [](unsigned char b) noexcept -> bool { return (b & 0xC0u) == 0x80u; };

    size_t i = 0;
    while (i < s.size()) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80u) {
            appendCodePoint(b0);
            ++i;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1u < s.size() && isCont(static_cast<unsigned char>(s[i + 1u]))) {
                const uint32_t cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1u]) & 0x3Fu);
                appendCodePoint(cp);
                i += 2u;
            } else {
                appendCodePoint(0xFFFDu);
                ++i;
            }
        } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2u < s.size()) {
                const auto b1 = static_cast<unsigned char>(s[i + 1u]);
                const auto b2 = static_cast<unsigned char>(s[i + 2u]);
                if (isCont(b1) && isCont(b2)) {
                    const uint32_t cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                    if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                        appendCodePoint(cp);
                        i += 3u;
                        continue;
                    }
                }
            }
            appendCodePoint(0xFFFDu);
            ++i;
        } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3u < s.size()) {
                const auto b1 = static_cast<unsigned char>(s[i + 1u]);
                const auto b2 = static_cast<unsigned char>(s[i + 2u]);
                const auto b3 = static_cast<unsigned char>(s[i + 3u]);
                if (isCont(b1) && isCont(b2) && isCont(b3)) {
                    const uint32_t cp =
                        ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
                    if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                        appendCodePoint(cp);
                        i += 4u;
                        continue;
                    }
                }
            }
            appendCodePoint(0xFFFDu);
            ++i;
        } else {
            appendCodePoint(0xFFFDu);
            ++i;
        }
    }
    return out;
}

inline RegistryLoadResult loadExtensionsRegistry(const std::filesystem::path& directory) {
    RegistryLoadResult result;
    if (directory.empty()) return result;

    const auto registryPath = directory / "extensions-v1.json";
    std::error_code ec;
    if (!std::filesystem::exists(registryPath, ec)) {
        result.ok = true;
        result.filePresent = false;
        return result;
    }
    if (!std::filesystem::is_regular_file(registryPath, ec)) {
        result.ok = false;
        result.filePresent = true;
        result.error = L"扩展注册表读取失败，原文件已保留";
        return result;
    }
    result.filePresent = true;

    std::ifstream input(registryPath, std::ios::binary);
    if (!input) {
        result.ok = false;
        result.error = L"扩展注册表读取失败，原文件已保留";
        return result;
    }
    std::string bytes(kMaxRegistryBytes + 1u, '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    const size_t got = static_cast<size_t>(input.gcount());
    if (input.bad() || got > kMaxRegistryBytes) {
        result.ok = false;
        result.error = L"扩展注册表读取失败，原文件已保留";
        return result;
    }
    bytes.resize(got);

    json_util::ParseOptions opts{};
    opts.stripBom = true;
    opts.maxDepth = 16;
    auto parsed = json_util::parseJson(bytes, opts);
    if (!parsed || !parsed->isObject()) {
        result.ok = false;
        result.error = L"扩展注册表读取失败，原文件已保留";
        return result;
    }

    const auto* pluginsVal = parsed->find("plugins");
    if (!pluginsVal) {
        return result;
    }
    if (!pluginsVal->isArray()) {
        result.ok = false;
        result.error = L"扩展注册表读取失败，原文件已保留";
        return result;
    }
    const auto& rows = pluginsVal->asArray();
    if (rows.size() > kMaxPlugins) {
        result.ok = false;
        result.error = L"扩展注册表读取失败，原文件已保留";
        return result;
    }

    std::map<std::wstring, bool> seenIds;
    for (const auto& row : rows) {
        if (!row.isObject()) {
            result.ok = false;
            result.entries.clear();
            result.error = L"扩展注册表读取失败，原文件已保留";
            return result;
        }
        const auto* idVal = row.find("id");
        const auto* pathVal = row.find("path");
        const auto* enabledVal = row.find("enabled");
        if (!idVal || !idVal->isString() || !pathVal || !pathVal->isString() || !enabledVal || !enabledVal->isBool()) {
            result.ok = false;
            result.entries.clear();
            result.error = L"扩展注册表读取失败，原文件已保留";
            return result;
        }
        RegistryEntry entry;
        entry.id = utf8ToWide(idVal->asString());
        entry.path = utf8ToWide(pathVal->asString());
        entry.enabled = enabledVal->asBool();
        if (!identifier(entry.id) || seenIds.contains(entry.id) || !isValidLocalDrivePath(entry.path)) {
            result.ok = false;
            result.entries.clear();
            result.error = L"扩展注册表读取失败，原文件已保留";
            return result;
        }
        seenIds.emplace(entry.id, true);
        result.entries.push_back(std::move(entry));
    }
    return result;
}

} // namespace island::extensions_parser
