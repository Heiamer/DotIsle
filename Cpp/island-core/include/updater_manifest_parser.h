#pragma once
// Pure C++23 OTA updater URL, semver, and SHA-256 manifest helpers.
// Extracted from Cpp/island-core/src/updater.cpp for isolated unit testing.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::updater_manifest {

inline constexpr std::array<std::wstring_view, 18> kAllowedUpdateHosts{{
    L"github.com",
    L"api.github.com",
    L"objects.githubusercontent.com",
    L"release-assets.githubusercontent.com",
    L"github-releases.githubusercontent.com",
    L"gitcode.com",
    L"api.gitcode.com",
    L"raw.gitcode.com",
    L"cdn-static.gitcode.com",
    L"cdn.gitcode.com",
    L"releases.gitcode.com",
    L"gitcode-release.obs.cn-north-4.myhuaweicloud.com",
    L"gitee.com",
    L"api.gitee.com",
    L"foruda.gitee.com",
    L"cdn.gitee.com",
    L"assets.gitee.com",
    L"releases.gitee.com",
}};

inline std::wstring normalizeVersion(std::wstring_view tag) {
    while (!tag.empty() && (tag.front() == L'v' || tag.front() == L'V' || tag.front() == L' '))
        tag.remove_prefix(1);
    return std::wstring(tag);
}

inline std::vector<int> parseSemverNums(const std::wstring& v) {
    std::vector<int> out;
    int cur = 0;
    bool has = false;
    for (wchar_t ch : v) {
        if (ch >= L'0' && ch <= L'9') {
            if (cur > 200000000) break;
            cur = cur * 10 + static_cast<int>(ch - L'0');
            has = true;
        } else if (ch == L'.') {
            out.push_back(has ? cur : 0);
            cur = 0;
            has = false;
        } else {
            break;
        }
    }
    if (has) out.push_back(cur);
    while (out.size() < 3u)
        out.push_back(0);
    return out;
}

inline bool isNewerVersion(const std::wstring& remote, const std::wstring& local) {
    const auto r = parseSemverNums(remote);
    const auto l = parseSemverNums(local);
    for (size_t i = 0; i < std::min(r.size(), l.size()); ++i) {
        if (r[i] != l[i]) return r[i] > l[i];
    }
    const bool rPre = remote.contains(L'-');
    const bool lPre = local.contains(L'-');
    if (lPre && !rPre) return true;
    return false;
}

inline std::wstring extractOwnerRepo(const std::wstring& url) {
    const auto pos = url.find(L"://");
    if (pos == std::wstring::npos) return {};
    const auto slash = url.find(L'/', pos + 3u);
    if (slash == std::wstring::npos) return {};
    auto rest = url.substr(slash + 1u);
    while (!rest.empty() && rest.back() == L'/')
        rest.pop_back();
    return rest;
}

inline std::wstring normalizeAsciiHost(std::wstring_view rawHost) {
    if (rawHost.empty()) return {};
    std::wstring out;
    out.reserve(rawHost.size());
    for (wchar_t ch : rawHost) {
        if (ch <= 0x20 || ch >= 0x7f) return {};
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    if (!out.empty() && out.back() == L'.') out.pop_back();
    if (out.empty()) return {};
    for (wchar_t ch : out) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'.';
        if (!ok) return {};
    }
    return out;
}

inline bool isAllowedUpdateHost(std::wstring_view rawHost, bool allowLocalTestHttp) {
    const std::wstring host = normalizeAsciiHost(rawHost);
    if (host.empty()) return false;
    if (allowLocalTestHttp && host == L"127.0.0.1") return true;
    for (const auto allowed : kAllowedUpdateHosts) {
        if (host == allowed) return true;
    }
    return false;
}

inline bool parseUrl(const std::wstring& url, std::wstring& host, uint16_t& port, std::wstring& path, bool& isHttps,
                     bool allowLocalTestHttp) {
    host.clear();
    path.clear();
    port = 0;
    isHttps = false;
    if (url.empty() || url.size() > 2048u) return false;
    for (wchar_t ch : url) {
        if (ch <= 0x20 || ch == 0x7f) return false;
    }
    const size_t schemeEnd = url.find(L"://");
    if (schemeEnd == std::wstring::npos || schemeEnd == 0u) return false;

    std::wstring scheme;
    scheme.reserve(schemeEnd);
    for (size_t i = 0; i < schemeEnd; ++i) {
        wchar_t ch = url[i];
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
        scheme.push_back(ch);
    }
    if (scheme == L"https") {
        isHttps = true;
    } else if (scheme == L"http" && allowLocalTestHttp) {
        isHttps = false;
    } else {
        return false;
    }

    const size_t authStart = schemeEnd + 3u;
    size_t authEnd = url.find_first_of(L"/?#", authStart);
    if (authEnd == std::wstring::npos) authEnd = url.size();
    const std::wstring_view authority = std::wstring_view(url).substr(authStart, authEnd - authStart);
    if (authority.empty() || authority.find(L'@') != std::wstring_view::npos ||
        authority.find(L'\\') != std::wstring_view::npos || authority.find(L'[') != std::wstring_view::npos ||
        authority.find(L']') != std::wstring_view::npos) {
        return false;
    }

    std::wstring_view rawHost = authority;
    port = isHttps ? 443u : 80u;
    const size_t colon = authority.find(L':');
    if (colon != std::wstring_view::npos) {
        if (authority.find(L':', colon + 1u) != std::wstring_view::npos) return false;
        rawHost = authority.substr(0, colon);
        const std::wstring_view portView = authority.substr(colon + 1u);
        if (portView.empty() || portView.size() > 5u) return false;
        uint32_t parsedPort = 0;
        for (wchar_t ch : portView) {
            if (ch < L'0' || ch > L'9') return false;
            parsedPort = parsedPort * 10u + static_cast<uint32_t>(ch - L'0');
        }
        if (parsedPort == 0u || parsedPort > 65535u) return false;
        port = static_cast<uint16_t>(parsedPort);
    }

    const std::wstring normalizedHost = normalizeAsciiHost(rawHost);
    if (normalizedHost.empty() || !isAllowedUpdateHost(normalizedHost, allowLocalTestHttp)) return false;
    if (!isHttps && normalizedHost != L"127.0.0.1") return false;

    std::wstring_view rawPath =
        (authEnd < url.size()) ? std::wstring_view(url).substr(authEnd) : std::wstring_view(L"/");
    if (const size_t hashPos = rawPath.find(L'#'); hashPos != std::wstring_view::npos) {
        rawPath = rawPath.substr(0, hashPos);
    }
    if (rawPath.empty()) {
        path = L"/";
    } else if (rawPath.front() != L'/') {
        path = L"/" + std::wstring(rawPath);
    } else {
        path = std::wstring(rawPath);
    }
    host = normalizedHost;
    return !host.empty();
}

inline std::string wideToUtf8(std::wstring_view wide) {
    std::string out;
    out.reserve(wide.size());
    auto appendUtf8 = [&](uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    };
    for (size_t i = 0; i < wide.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if constexpr (sizeof(wchar_t) == 2) {
            cp &= 0xFFFFu;
            if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1u < wide.size()) {
                const uint32_t lo = static_cast<uint32_t>(wide[i + 1u]) & 0xFFFFu;
                if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    ++i;
                }
            }
        }
        appendUtf8(cp);
    }
    return out;
}

inline std::string extractShaForAssetUtf8(std::string_view manifest, std::string_view assetName) {
    if (manifest.empty() || assetName.empty()) return {};
    auto isHex64 = [](std::string_view s) noexcept -> bool {
        if (s.size() != 64u) return false;
        for (char c : s) {
            const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!ok) return false;
        }
        return true;
    };
    auto isSpace = [](char c) noexcept -> bool { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; };

    size_t start = 0;
    while (start < manifest.size()) {
        size_t end = manifest.find('\n', start);
        if (end == std::string_view::npos) end = manifest.size();
        std::string_view line = manifest.substr(start, end - start);
        start = (end < manifest.size()) ? (end + 1u) : manifest.size();

        // Strip UTF-8 BOM (EF BB BF) to match updater_sec::extractShaForAssetUtf8.
        if (line.size() >= 3u && static_cast<unsigned char>(line[0]) == 0xEFu &&
            static_cast<unsigned char>(line[1]) == 0xBBu && static_cast<unsigned char>(line[2]) == 0xBFu) {
            line.remove_prefix(3u);
        }

        while (!line.empty() && isSpace(line.front()))
            line.remove_prefix(1u);
        if (line.empty()) continue;

        size_t sep = 0;
        while (sep < line.size() && !isSpace(line[sep]))
            ++sep;
        const std::string_view hash = line.substr(0, sep);
        std::string_view rest = line.substr(sep);
        while (!rest.empty() && isSpace(rest.front()))
            rest.remove_prefix(1u);
        if (rest.empty()) continue;

        size_t nameEnd = 0;
        while (nameEnd < rest.size() && !isSpace(rest[nameEnd]))
            ++nameEnd;
        std::string_view name = rest.substr(0, nameEnd);
        if (!name.empty() && name.front() == '*') name.remove_prefix(1u);

        if (name == assetName && isHex64(hash)) {
            std::string out(hash);
            for (char& c : out) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }
            return out;
        }
    }
    return {};
}

inline std::wstring extractShaForAsset(const std::string& manifest, const std::wstring& assetName) {
    const std::string utf8Name = wideToUtf8(assetName);
    const std::string hex = extractShaForAssetUtf8(manifest, utf8Name);
    std::wstring out;
    out.reserve(hex.size());
    for (char c : hex)
        out.push_back(static_cast<wchar_t>(c));
    return out;
}

} // namespace island::updater_manifest
