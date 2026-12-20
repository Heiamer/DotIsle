#pragma once
#include "sources.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>

namespace island {

enum class MediaBackendKind {
    gsmtc,
    neteaseCdp,
    neteaseNative,
    qqTransport,
    desktopWindow,
    unavailable,
};

inline constexpr std::wstring_view mediaBackendLabel(MediaBackendKind kind) noexcept {
    switch (kind) {
    case MediaBackendKind::gsmtc:
        return L"Windows GSMTC";
    case MediaBackendKind::neteaseCdp:
        return L"Desktop Fallback (Netease CDP)";
    case MediaBackendKind::neteaseNative:
        return L"Desktop Fallback (Netease Native)";
    case MediaBackendKind::qqTransport:
        return L"Desktop Fallback (QQ Transport)";
    case MediaBackendKind::desktopWindow:
        return L"Desktop Fallback (Window/UIA)";
    case MediaBackendKind::unavailable:
        return L"Unavailable";
    }
    return L"Windows GSMTC";
}

inline constexpr bool isPermanentGsmtcFailure(uint32_t hresult) noexcept {
    // REGDB_E_CLASSNOTREG (0x80040154), CLASS_E_CLASSNOTAVAILABLE (0x80040111),
    // CO_E_CLASSSTRING (0x800401F3), E_NOINTERFACE (0x80004002)
    return hresult == 0x80040154u || hresult == 0x80040111u || hresult == 0x800401F3u || hresult == 0x80004002u;
}

class GsmtcFallbackTracker {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr unsigned kTransientThreshold = 3;
    static constexpr auto kPermanentReprobeInterval = std::chrono::seconds(30);
    static constexpr auto kTransientReprobeInterval = std::chrono::seconds(15);

    bool shouldProbeGsmtc(Clock::time_point now) const noexcept {
        if (!fallbackActive_) return true;
        return now >= nextProbeAt_;
    }

    bool inFallbackMode() const noexcept { return fallbackActive_; }
    bool gsmtcAvailable() const noexcept { return !fallbackActive_; }
    unsigned consecutiveFailures() const noexcept { return failures_; }
    uint32_t lastErrorCode() const noexcept { return lastError_; }
    bool enteredFallbackJustNow() const noexcept { return newlyEnteredFallback_; }

    void recordGsmtcSuccess() noexcept {
        failures_ = 0;
        lastError_ = 0;
        fallbackActive_ = false;
        permanent_ = false;
        newlyEnteredFallback_ = false;
        nextProbeAt_ = {};
    }

    void recordGsmtcFailure(uint32_t hresult, Clock::time_point now) noexcept {
        lastError_ = hresult;
        ++failures_;
        const bool wasFallback = fallbackActive_;
        if (isPermanentGsmtcFailure(hresult)) {
            permanent_ = true;
            fallbackActive_ = true;
            nextProbeAt_ = now + kPermanentReprobeInterval;
        } else if (failures_ >= kTransientThreshold) {
            fallbackActive_ = true;
            nextProbeAt_ = now + (permanent_ ? kPermanentReprobeInterval : kTransientReprobeInterval);
        }
        newlyEnteredFallback_ = !wasFallback && fallbackActive_;
    }

    void reset() noexcept {
        failures_ = 0;
        lastError_ = 0;
        fallbackActive_ = false;
        permanent_ = false;
        newlyEnteredFallback_ = false;
        nextProbeAt_ = {};
    }

private:
    unsigned failures_ = 0;
    uint32_t lastError_ = 0;
    bool fallbackActive_ = false;
    bool permanent_ = false;
    bool newlyEnteredFallback_ = false;
    Clock::time_point nextProbeAt_{};
};

struct MediaCapabilitiesState {
    bool gsmtc = true;
    bool exclusiveAdapters = true;
};

inline constexpr MediaCapabilitiesState computeMediaCapabilities(bool gsmtcAvailable,
                                                                 bool exclusiveAdaptersAvailable) noexcept {
    // exclusiveAdapters must NOT be gated on gsmtcAvailable.
    return MediaCapabilitiesState{gsmtcAvailable, exclusiveAdaptersAvailable};
}

enum class DesktopTitleOrder {
    titleDashArtist,
    artistDashTitle,
};

struct DesktopPlayerRule {
    std::wstring_view exeLower;
    std::wstring_view canonicalSource;
    DesktopTitleOrder order;
};

inline constexpr std::array<DesktopPlayerRule, 16> kSupportedDesktopPlayers{{
    {L"cloudmusic.exe", L"cloudmusic.exe", DesktopTitleOrder::titleDashArtist},
    {L"qqmusic.exe", L"QQMusic.exe", DesktopTitleOrder::artistDashTitle},
    {L"kugou.exe", L"KuGou.exe", DesktopTitleOrder::artistDashTitle},
    {L"kwmusic.exe", L"kwmusic.exe", DesktopTitleOrder::titleDashArtist},
    {L"spotify.exe", L"Spotify.exe", DesktopTitleOrder::artistDashTitle},
    {L"foobar2000.exe", L"foobar2000.exe", DesktopTitleOrder::artistDashTitle},
    {L"sodamusic.exe", L"SodaMusic.exe", DesktopTitleOrder::titleDashArtist},
    {L"musicbee.exe", L"MusicBee.exe", DesktopTitleOrder::artistDashTitle},
    {L"aimp.exe", L"AIMP.exe", DesktopTitleOrder::artistDashTitle},
    {L"yesplaymusic.exe", L"YesPlayMusic.exe", DesktopTitleOrder::titleDashArtist},
    {L"lx-music-desktop.exe", L"lx-music-desktop.exe", DesktopTitleOrder::titleDashArtist},
    {L"potplayermini64.exe", L"PotPlayerMini64.exe", DesktopTitleOrder::titleDashArtist},
    {L"potplayermini.exe", L"PotPlayerMini.exe", DesktopTitleOrder::titleDashArtist},
    {L"potplayer64.exe", L"PotPlayer64.exe", DesktopTitleOrder::titleDashArtist},
    {L"cider.exe", L"Cider.exe", DesktopTitleOrder::titleDashArtist},
    {L"applemusic.exe", L"AppleMusic.exe", DesktopTitleOrder::titleDashArtist},
}};

inline std::wstring fallbackTrim(std::wstring_view input) {
    const auto first = input.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) return {};
    const auto last = input.find_last_not_of(L" \t\r\n");
    return std::wstring(input.substr(first, last - first + 1));
}

inline std::wstring fallbackLower(std::wstring_view input) {
    std::wstring out = fallbackTrim(input);
    for (wchar_t& ch : out)
        ch = static_cast<wchar_t>(std::towlower(static_cast<std::wint_t>(ch)));
    return out;
}

inline std::optional<DesktopPlayerRule> matchDesktopPlayerExe(std::wstring_view exeName) {
    auto slash = exeName.find_last_of(L"/\\");
    if (slash != std::wstring_view::npos) exeName = exeName.substr(slash + 1);
    const std::wstring low = fallbackLower(exeName);
    for (const auto& rule : kSupportedDesktopPlayers) {
        if (low == rule.exeLower) return rule;
    }
    return std::nullopt;
}

inline bool hasSupportedDesktopFallbackSource(const MediaPolicy* policy, std::wstring_view pinned = {}) {
    if (!policy) return true;
    for (const auto& rule : kSupportedDesktopPlayers) {
        if (policy->allows(rule.canonicalSource, pinned)) return true;
    }
    return false;
}

struct ParsedDesktopTrack {
    std::wstring source;
    std::wstring title;
    std::wstring artist;
};

inline bool isIdlePlayerWindowTitle(std::wstring_view title) {
    const std::wstring low = fallbackLower(title);
    if (low.empty()) return true;
    constexpr std::wstring_view kIdleTitles[] = {
        L"网易云音乐",    L"netease cloud music",
        L"cloudmusic",    L"qq音乐",
        L"qqmusic",       L"酷狗音乐",
        L"kugou",         L"酷我音乐",
        L"kuwo",          L"spotify",
        L"spotify free",  L"spotify premium",
        L"advertisement", L"foobar2000",
        L"musicbee",      L"aimp",
        L"汽水音乐",      L"sodamusic",
        L"yesplaymusic",  L"lx music",
        L"洛雪音乐助手",  L"potplayer",
        L"cider",         L"apple music",
        L"桌面歌词",      L"迷你模式",
        L"mini",
    };
    for (const auto idle : kIdleTitles) {
        if (low == idle) return true;
    }
    return false;
}

inline std::wstring stripPlayerTitleSuffix(std::wstring_view raw) {
    std::wstring text = fallbackTrim(raw);
    constexpr std::wstring_view kSuffixes[] = {
        L" - 网易云音乐",   L" - NetEase Cloud Music",
        L" - QQ音乐",       L" - QQMusic",
        L" - 酷狗音乐",     L" - KuGou",
        L" - 酷我音乐",     L" - KuWo",
        L" - MusicBee",     L" - AIMP",
        L" - YesPlayMusic", L" - LX Music",
        L" - 洛雪音乐助手", L" - PotPlayer",
        L" - 汽水音乐",     L" - Cider",
        L" - Apple Music",  L" [foobar2000]",
        L" - foobar2000",
    };
    bool stripped = true;
    while (stripped) {
        stripped = false;
        const std::wstring low = fallbackLower(text);
        for (const auto suffix : kSuffixes) {
            const std::wstring lowSuffix = fallbackLower(suffix);
            if (low.size() > lowSuffix.size() && low.ends_with(lowSuffix)) {
                text = fallbackTrim(std::wstring_view(text).substr(0, text.size() - suffix.size()));
                stripped = true;
                break;
            }
        }
    }
    return text;
}

inline std::optional<ParsedDesktopTrack> parseDesktopWindowTitle(std::wstring_view exeName,
                                                                 std::wstring_view windowTitle) {
    auto rule = matchDesktopPlayerExe(exeName);
    if (!rule) return std::nullopt;
    std::wstring cleaned = stripPlayerTitleSuffix(windowTitle);
    if (isIdlePlayerWindowTitle(cleaned)) return std::nullopt;

    constexpr std::wstring_view kDelimiters[] = {L" - ", L" \u2013 ", L" \u2014 "};
    std::wstring left, right;
    bool splitFound = false;
    for (const auto delim : kDelimiters) {
        const auto pos =
            (rule->order == DesktopTitleOrder::titleDashArtist) ? cleaned.rfind(delim) : cleaned.find(delim);
        if (pos == std::wstring::npos || pos == 0 || pos + delim.size() >= cleaned.size()) continue;
        left = fallbackTrim(std::wstring_view(cleaned).substr(0, pos));
        right = fallbackTrim(std::wstring_view(cleaned).substr(pos + delim.size()));
        if (!left.empty() && !right.empty()) {
            splitFound = true;
            break;
        }
    }

    ParsedDesktopTrack out;
    out.source = std::wstring(rule->canonicalSource);
    if (splitFound) {
        if (rule->order == DesktopTitleOrder::titleDashArtist) {
            out.title = std::move(left);
            out.artist = std::move(right);
        } else {
            out.artist = std::move(left);
            out.title = std::move(right);
        }
    } else {
        // Only accept single-segment titles when the player explicitly stripped a known app suffix
        // (e.g. "Song Title [foobar2000]" or "Video.mp4 - PotPlayer"), to avoid false positives on dialog windows.
        if (cleaned == fallbackTrim(windowTitle)) return std::nullopt;
        out.title = std::move(cleaned);
    }

    if (out.title.empty() || isIdlePlayerWindowTitle(out.title)) return std::nullopt;
    return out;
}

inline uint16_t parseNeteaseCdpPort(std::wstring_view raw, uint16_t fallbackPort = 9223) noexcept {
    const std::wstring trimmed = fallbackTrim(raw);
    if (trimmed.empty() || trimmed.size() > 5) return fallbackPort;
    uint32_t value = 0;
    for (wchar_t ch : trimmed) {
        if (ch < L'0' || ch > L'9') return fallbackPort;
        value = value * 10u + static_cast<uint32_t>(ch - L'0');
    }
    if (value < 1024u || value > 65535u) return fallbackPort;
    return static_cast<uint16_t>(value);
}

inline std::wstring normalizeNeteaseCoverHost(std::wstring_view rawHost) {
    if (rawHost.empty() || rawHost.size() > 253) return {};
    std::wstring host;
    host.reserve(rawHost.size());
    for (wchar_t ch : rawHost) {
        if (ch >= L'A' && ch <= L'Z') {
            host.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            host.push_back(ch);
        }
    }
    if (!host.empty() && host.back() == L'.') host.pop_back();
    if (host.empty() || host.front() == L'.') return {};
    bool prevDot = false;
    for (wchar_t ch : host) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'.';
        if (!ok) return {};
        if (ch == L'.') {
            if (prevDot) return {};
            prevDot = true;
        } else {
            prevDot = false;
        }
    }
    return host;
}

inline bool isTrustedNeteaseCoverHost(std::wstring_view rawHost) {
    const std::wstring host = normalizeNeteaseCoverHost(rawHost);
    if (host.empty()) return false;
    return host == L"music.126.net" || (host.size() > 14 && host.ends_with(L".music.126.net"));
}

inline std::optional<std::wstring> normalizeTrustedNeteaseCoverUrl(std::wstring_view url) {
    if (url.empty() || url.size() > 2048) return std::nullopt;
    for (wchar_t ch : url) {
        if (ch <= 0x20 || ch == 0x7f || ch == L'\\') return std::nullopt;
    }

    const size_t schemeEnd = url.find(L"://");
    if (schemeEnd == std::wstring_view::npos || schemeEnd == 0) return std::nullopt;

    std::wstring scheme;
    scheme.reserve(schemeEnd);
    for (size_t i = 0; i < schemeEnd; ++i) {
        wchar_t ch = url[i];
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
        scheme.push_back(ch);
    }

    bool isHttps = false;
    if (scheme == L"https") {
        isHttps = true;
    } else if (scheme == L"http") {
        isHttps = false;
    } else {
        return std::nullopt;
    }

    const std::wstring_view rest = url.substr(schemeEnd + 3);
    if (rest.empty()) return std::nullopt;

    const size_t delimPos = rest.find_first_of(L"/?#");
    if (delimPos == std::wstring_view::npos || delimPos == 0 || rest[delimPos] != L'/') return std::nullopt;

    const std::wstring_view authority = rest.substr(0, delimPos);
    if (authority.contains(L'@') || authority.contains(L'\\')) return std::nullopt;

    std::wstring_view hostPart = authority;
    const size_t colonPos = authority.find(L':');
    if (colonPos != std::wstring_view::npos) {
        if (authority.substr(colonPos + 1).contains(L':')) return std::nullopt;
        hostPart = authority.substr(0, colonPos);
        const std::wstring_view portPart = authority.substr(colonPos + 1);
        if (portPart.empty() || portPart.size() > 5) return std::nullopt;
        uint32_t portNum = 0;
        for (wchar_t ch : portPart) {
            if (ch < L'0' || ch > L'9') return std::nullopt;
            portNum = portNum * 10u + static_cast<uint32_t>(ch - L'0');
        }
        const uint32_t expectedPort = isHttps ? 443u : 80u;
        if (portNum != expectedPort) return std::nullopt;
    }

    const std::wstring host = normalizeNeteaseCoverHost(hostPart);
    if (!isTrustedNeteaseCoverHost(host)) return std::nullopt;

    std::wstring_view pathAndQuery = rest.substr(delimPos);
    if (const size_t fragPos = pathAndQuery.find(L'#'); fragPos != std::wstring_view::npos) {
        pathAndQuery = pathAndQuery.substr(0, fragPos);
    }
    if (pathAndQuery.empty() || pathAndQuery.front() != L'/') return std::nullopt;

    // Upgrade validated trusted http:// NetEase cover URLs to https:// on standard port 443.
    return L"https://" + host + std::wstring(pathAndQuery);
}

inline bool isTrustedNeteaseCoverUrl(std::wstring_view url) {
    return normalizeTrustedNeteaseCoverUrl(url).has_value();
}

struct ParsedCdpTimeline {
    std::string songId;
    std::string title;
    std::string artist;
    std::string album;
    std::string coverUrl;
    double position = 0.0;
    double duration = 0.0;
    bool playing = false;
    bool hasTimeline = false;
    bool controlReady = false;
};

namespace detail {
inline void skipWs(std::string_view s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        ++i;
}

inline bool parseJsonStringAt(std::string_view s, size_t& i, std::string& out) {
    skipWs(s, i);
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= s.size()) return false;
            char esc = s[i++];
            switch (esc) {
            case '"':
            case '\\':
            case '/':
                out.push_back(esc);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                if (i + 4 > s.size()) return false;
                uint32_t cp = 0;
                for (int k = 0; k < 4; ++k) {
                    char h = s[i++];
                    cp <<= 4;
                    if (h >= '0' && h <= '9')
                        cp |= static_cast<uint32_t>(h - '0');
                    else if (h >= 'a' && h <= 'f')
                        cp |= static_cast<uint32_t>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F')
                        cp |= static_cast<uint32_t>(h - 'A' + 10);
                    else
                        return false;
                }
                if (cp < 0x80) {
                    out.push_back(static_cast<char>(cp));
                } else if (cp < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default:
                return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

inline bool findJsonFieldValue(std::string_view obj, std::string_view key, size_t& valuePos) {
    size_t i = 0;
    skipWs(obj, i);
    if (i >= obj.size() || obj[i] != '{') return false;
    ++i;
    while (i < obj.size()) {
        skipWs(obj, i);
        if (i >= obj.size() || obj[i] == '}') return false;
        std::string curKey;
        if (!parseJsonStringAt(obj, i, curKey)) return false;
        skipWs(obj, i);
        if (i >= obj.size() || obj[i] != ':') return false;
        ++i;
        skipWs(obj, i);
        if (curKey == key) {
            valuePos = i;
            return true;
        }
        // Skip current value (string, primitive, nested object/array)
        if (i >= obj.size()) return false;
        if (obj[i] == '"') {
            std::string dummy;
            if (!parseJsonStringAt(obj, i, dummy)) return false;
        } else if (obj[i] == '{' || obj[i] == '[') {
            const char open = obj[i];
            const char close = (open == '{') ? '}' : ']';
            int depth = 0;
            while (i < obj.size()) {
                if (obj[i] == '"') {
                    std::string dummy;
                    if (!parseJsonStringAt(obj, i, dummy)) return false;
                    continue;
                }
                if (obj[i] == open) ++depth;
                if (obj[i] == close && --depth == 0) {
                    ++i;
                    break;
                }
                ++i;
            }
        } else {
            while (i < obj.size() && obj[i] != ',' && obj[i] != '}')
                ++i;
        }
        skipWs(obj, i);
        if (i < obj.size() && obj[i] == ',') ++i;
    }
    return false;
}

inline bool readJsonStringField(std::string_view obj, std::string_view key, std::string& out) {
    size_t pos = 0;
    if (!findJsonFieldValue(obj, key, pos)) return false;
    return parseJsonStringAt(obj, pos, out);
}

inline bool readJsonNumberField(std::string_view obj, std::string_view key, double& out) {
    size_t pos = 0;
    if (!findJsonFieldValue(obj, key, pos)) return false;
    size_t end = pos;
    while (end < obj.size() && obj[end] != ',' && obj[end] != '}' && obj[end] != ' ' && obj[end] != '\t' &&
           obj[end] != '\r' && obj[end] != '\n') {
        ++end;
    }
    if (end == pos) return false;
    try {
        std::string token(obj.substr(pos, end - pos));
        size_t consumed = 0;
        double val = std::stod(token, &consumed);
        if (consumed != token.size() || !std::isfinite(val)) return false;
        out = val;
        return true;
    } catch (...) {
        return false;
    }
}

inline bool readJsonBoolField(std::string_view obj, std::string_view key, bool& out) {
    size_t pos = 0;
    if (!findJsonFieldValue(obj, key, pos)) return false;
    if (obj.substr(pos).starts_with("true")) {
        out = true;
        return true;
    }
    if (obj.substr(pos).starts_with("false")) {
        out = false;
        return true;
    }
    return false;
}
} // namespace detail

inline std::optional<ParsedCdpTimeline> parseNeteaseCdpPayload(std::string_view valueJson) {
    ParsedCdpTimeline out;
    if (!detail::readJsonStringField(valueJson, "songId", out.songId)) return std::nullopt;
    if (out.songId.empty() || out.songId.size() > 32) return std::nullopt;
    for (char c : out.songId) {
        if (c < '0' || c > '9') return std::nullopt;
    }

    detail::readJsonStringField(valueJson, "title", out.title);
    detail::readJsonStringField(valueJson, "artist", out.artist);
    detail::readJsonStringField(valueJson, "album", out.album);
    detail::readJsonStringField(valueJson, "coverUrl", out.coverUrl);
    detail::readJsonBoolField(valueJson, "playing", out.playing);
    detail::readJsonBoolField(valueJson, "controlReady", out.controlReady);

    const bool hasDur = detail::readJsonNumberField(valueJson, "duration", out.duration);
    const bool hasPos = detail::readJsonNumberField(valueJson, "position", out.position);
    bool explicitHasTimeline = false;
    if (detail::readJsonBoolField(valueJson, "hasTimeline", explicitHasTimeline)) {
        out.hasTimeline = explicitHasTimeline;
    } else {
        out.hasTimeline = hasDur && hasPos && out.duration > 0.0 && out.position >= 0.0;
    }

    if (!std::isfinite(out.duration) || out.duration < 0.0 || out.duration > 86400.0) out.duration = 0.0;
    if (!std::isfinite(out.position) || out.position < 0.0) out.position = 0.0;
    if (out.hasTimeline && out.duration <= 0.0) out.hasTimeline = false;
    if (out.title.empty() && !out.hasTimeline) return std::nullopt;
    return out;
}

} // namespace island
