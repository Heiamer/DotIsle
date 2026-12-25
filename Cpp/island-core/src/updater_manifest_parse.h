#pragma once

#include "config_backup.h"
#include "updater_security.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace island::updater_manifest {

inline constexpr size_t kMaxShaManifestBytes = 256 * 1024;
inline constexpr size_t kMaxReleaseFeedBytes = 4 * 1024 * 1024;
inline constexpr size_t kMaxReleaseEntries = 128;

struct ParsedRelease {
    std::wstring version;
    std::string notes;
    std::wstring source;
    std::wstring packageUrl;
    std::wstring shaUrl;
    std::wstring packageName;
};

namespace detail {

inline bool isAsciiHexChar(char ch) noexcept {
    return (ch >= '0' && ch <= '9') ||
           (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F');
}

inline std::wstring asciiOrUtf8ToWideSafe(std::string_view s) {
    // Only ASCII URLs/filenames/semver tags are expected here; non-ASCII bytes are rejected.
    std::wstring out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        if (ch == 0 || ch >= 0x80) return {};
        out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

} // namespace detail

// 严格解析 SHA256 清单文件：
// - 剥离 UTF-8 BOM；
// - 支持 `<64-hex>  <filename>` 或 `<64-hex> *<filename>` 格式；
// - 严格校验哈希为 64 位纯 ASCII 十六进制，并拒绝含控制字符或路径分隔符的 assetName。
inline std::string extractSha256ForAsset(std::string_view manifest, std::string_view assetName) {
    if (manifest.empty() || manifest.size() > kMaxShaManifestBytes) return {};
    if (assetName.empty() || assetName.size() > 256) return {};
    for (unsigned char ch : assetName) {
        if (ch < 0x20 || ch == 0x7F || ch == '/' || ch == '\\') return {};
    }

    manifest = backup::stripUtf8Bom(manifest);
    size_t pos = 0;
    while (pos < manifest.size()) {
        const size_t nl = manifest.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
            ? manifest.substr(pos)
            : manifest.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? manifest.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = backup::stripUtf8Bom(line);

        std::istringstream ls{std::string(line)};
        std::string hash;
        std::string name;
        if (!(ls >> hash >> name)) continue;
        if (!name.empty() && name.front() == '*') name.erase(0, 1);
        if (name != assetName || hash.size() != 64) continue;

        bool validHex = true;
        for (char& ch : hash) {
            if (!detail::isAsciiHexChar(ch)) {
                validHex = false;
                break;
            }
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (validHex) return hash;
    }
    return {};
}

// 严格解析 GitHub / GitCode / Gitee Release JSON 数组：
// - 拒绝畸形/超长 JSON、draft、非 beta 通道下的 prerelease；
// - 校验 SemVer 2.0.0 与下载 URL 白名单；
// - 要求同时具备对应的 Portable.zip 与 SHA256.txt 资产，选取最高版本。
inline std::optional<ParsedRelease> parseUpdaterReleaseManifestJson(
    std::string_view jsonBody,
    std::wstring_view source,
    std::wstring_view channel,
    bool allowLoopback = false) {
    if (jsonBody.empty() || jsonBody.size() > kMaxReleaseFeedBytes) return std::nullopt;
    backup::JsonValue doc;
    if (!backup::parseJsonStrict(jsonBody, doc, nullptr) || !doc.isArray()) return std::nullopt;

    const bool allowBeta = (channel == L"beta");
    ParsedRelease best;
    size_t scanned = 0;

    for (const auto& iv : doc.asArray()) {
        if (++scanned > kMaxReleaseEntries) break;
        if (!iv.isObject()) continue;
        const auto& rel = iv.asObject();

        if (auto it = rel.find("draft"); it != rel.end() && it->second.isBool() && it->second.asBool()) {
            continue;
        }
        bool pre = false;
        if (auto it = rel.find("prerelease"); it != rel.end() && it->second.isBool()) {
            pre = it->second.asBool();
        }
        auto tagIt = rel.find("tag_name");
        if (tagIt == rel.end() || !tagIt->second.isString()) continue;
        const std::wstring rawTag = detail::asciiOrUtf8ToWideSafe(tagIt->second.asString());
        if (rawTag.empty()) continue;
        const std::wstring tag = sanitizeSemverVersion(rawTag);
        if (tag.empty()) continue;
        if (!allowBeta && (pre || hasSemverPrerelease(tag))) continue;

        ParsedRelease info;
        info.version = tag;
        info.source = std::wstring(source);
        if (auto bodyIt = rel.find("body"); bodyIt != rel.end() && bodyIt->second.isString()) {
            info.notes = bodyIt->second.asString();
        }

        const std::wstring wantSha = L"LyricIsland-" + tag + L"-SHA256.txt";
        const std::wstring wantZip = L"LyricIsland-" + tag + L"-Portable.zip";

        if (auto assetsIt = rel.find("assets"); assetsIt != rel.end() && assetsIt->second.isArray()) {
            for (const auto& av : assetsIt->second.asArray()) {
                if (!av.isObject()) continue;
                const auto& a = av.asObject();
                auto nameIt = a.find("name");
                auto urlIt = a.find("browser_download_url");
                if (nameIt == a.end() || !nameIt->second.isString() ||
                    urlIt == a.end() || !urlIt->second.isString()) {
                    continue;
                }
                const std::wstring name = detail::asciiOrUtf8ToWideSafe(nameIt->second.asString());
                const std::wstring url = detail::asciiOrUtf8ToWideSafe(urlIt->second.asString());
                if (name.empty() || url.empty() || !isAllowedUpdaterUrl(url, allowLoopback)) continue;

                if (name == wantSha) {
                    info.shaUrl = url;
                } else if (name == wantZip) {
                    info.packageUrl = url;
                    info.packageName = name;
                }
            }
        }
        if (info.packageUrl.empty() || info.shaUrl.empty()) continue;
        if (best.version.empty() || isNewerSemver(info.version, best.version)) {
            best = std::move(info);
        }
    }

    if (best.version.empty()) return std::nullopt;
    return best;
}

} // namespace island::updater_manifest
