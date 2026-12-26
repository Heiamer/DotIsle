#include "media_fallback.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <unordered_map>

namespace island {
namespace {

std::wstring_view trimWide(std::wstring_view sv) {
    while (!sv.empty() && std::iswspace(sv.front())) sv.remove_prefix(1);
    while (!sv.empty() && std::iswspace(sv.back())) sv.remove_suffix(1);
    return sv;
}

std::wstring toLowerWide(std::wstring_view sv) {
    std::wstring out(trimWide(sv));
    for (auto& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

bool endsWithIgnoreCase(std::wstring_view text, std::wstring_view suffix) {
    if (text.size() < suffix.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::towlower(text[offset + i]) != std::towlower(suffix[i])) return false;
    }
    return true;
}

bool startsWithIgnoreCase(std::wstring_view text, std::wstring_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(text[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

std::wstring_view extractFileName(std::wstring_view path) {
    path = trimWide(path);
    if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') {
        path = path.substr(1, path.size() - 2);
    }
    const auto slash = path.find_last_of(L"/\\");
    if (slash != std::wstring_view::npos) path.remove_prefix(slash + 1);
    return path;
}

std::wstring stripMediaExtension(std::wstring_view name) {
    static constexpr std::wstring_view kExts[] = {
        L".mp3", L".flac", L".wav", L".m4a", L".ogg", L".aac",
        L".ape", L".opus", L".wma", L".alac", L".dsf", L".dff",
        L".mp4", L".mkv", L".webm", L".avi", L".mov", L".ts",
    };
    name = trimWide(name);
    for (auto ext : kExts) {
        if (name.size() > ext.size() && endsWithIgnoreCase(name, ext)) {
            return std::wstring(trimWide(name.substr(0, name.size() - ext.size())));
        }
    }
    return std::wstring(name);
}

std::wstring stripKnownSuffix(DesktopPlayerKind kind, std::wstring_view raw) {
    std::wstring_view s = trimWide(raw);
    auto stripList = [&](std::initializer_list<std::wstring_view> suffixes) {
        for (auto suf : suffixes) {
            if (s.size() > suf.size() && endsWithIgnoreCase(s, suf)) {
                s = trimWide(s.substr(0, s.size() - suf.size()));
                break;
            }
        }
    };

    switch (kind) {
    case DesktopPlayerKind::netease:
        stripList({L" - 网易云音乐", L" — 网易云音乐", L" – 网易云音乐"});
        break;
    case DesktopPlayerKind::qqmusic:
        stripList({L" - QQ音乐", L" - QQMusic"});
        break;
    case DesktopPlayerKind::kugou:
        stripList({L" - 酷狗音乐", L" - KuGou"});
        break;
    case DesktopPlayerKind::kuwo:
        stripList({L" - 酷我音乐", L" - KuWo"});
        break;
    case DesktopPlayerKind::sodamusic:
        stripList({L" - 汽水音乐", L" - SodaMusic"});
        break;
    case DesktopPlayerKind::migu:
        stripList({L" - 咪咕音乐", L" - MiguMusic"});
        break;
    case DesktopPlayerKind::spotify:
        stripList({L" - Spotify", L" - Spotify Free", L" - Spotify Premium"});
        break;
    case DesktopPlayerKind::applemusic:
        stripList({L" - Apple Music"});
        break;
    case DesktopPlayerKind::youtubemusic:
        stripList({L" - YouTube Music"});
        break;
    case DesktopPlayerKind::potplayer:
        stripList({L" - PotPlayer", L" - PotPlayerMini64", L" - PotPlayerMini", L" - PotPlayer64"});
        break;
    case DesktopPlayerKind::foobar2000:
        stripList({L" [foobar2000]", L" - foobar2000"});
        break;
    case DesktopPlayerKind::musicbee:
        stripList({L" - MusicBee"});
        break;
    case DesktopPlayerKind::aimp:
        stripList({L" - AIMP", L" - AIMP5", L" - AIMP4", L" - AIMP3"});
        break;
    case DesktopPlayerKind::saltplayer:
        stripList({L" - Salt Player", L" - 椒盐音乐"});
        break;
    case DesktopPlayerKind::lxmusic:
        stripList({L" - LX Music", L" - 洛雪音乐", L" - 洛雪音乐助手"});
        break;
    case DesktopPlayerKind::musicfree:
        stripList({L" - MusicFree"});
        break;
    case DesktopPlayerKind::yesplaymusic:
        stripList({L" - YesPlayMusic"});
        break;
    case DesktopPlayerKind::cider:
        stripList({L" - Cider"});
        break;
    }
    return std::wstring(s);
}

bool isArtistFirst(DesktopPlayerKind kind) noexcept {
    switch (kind) {
    case DesktopPlayerKind::spotify:
    case DesktopPlayerKind::kugou:
    case DesktopPlayerKind::kuwo:
    case DesktopPlayerKind::foobar2000:
    case DesktopPlayerKind::musicbee:
    case DesktopPlayerKind::aimp:
    case DesktopPlayerKind::potplayer:
        return true;
    default:
        return false;
    }
}

void appendUtf32ToWide(uint32_t cp, std::wstring& out) {
#if WCHAR_MAX <= 0xFFFF
    if (cp <= 0xFFFFu) {
        out.push_back(static_cast<wchar_t>(cp));
    } else if (cp <= 0x10FFFFu) {
        cp -= 0x10000u;
        out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
    }
#else
    out.push_back(static_cast<wchar_t>(cp));
#endif
}

std::wstring utf8ToWidePortable(std::string_view s) {
    std::wstring out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        if (c < 0x80u) {
            out.push_back(static_cast<wchar_t>(c));
            ++i;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            uint32_t cp = ((c & 0x1Fu) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3Fu);
            appendUtf32ToWide(cp, out);
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            uint32_t cp = ((c & 0x0Fu) << 12) |
                          ((static_cast<uint8_t>(s[i + 1]) & 0x3Fu) << 6) |
                          (static_cast<uint8_t>(s[i + 2]) & 0x3Fu);
            appendUtf32ToWide(cp, out);
            i += 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            uint32_t cp = ((c & 0x07u) << 18) |
                          ((static_cast<uint8_t>(s[i + 1]) & 0x3Fu) << 12) |
                          ((static_cast<uint8_t>(s[i + 2]) & 0x3Fu) << 6) |
                          (static_cast<uint8_t>(s[i + 3]) & 0x3Fu);
            appendUtf32ToWide(cp, out);
            i += 4;
        } else {
            ++i;
        }
    }
    return out;
}

// 轻量可移植 JSON 解析器（仅用于解析扁平 CDP value 对象，零平台依赖）。
struct SimpleJsonValue {
    enum class Kind { nullVal, boolVal, numberVal, stringVal, other } kind = Kind::nullVal;
    bool b = false;
    double n = 0.0;
    std::wstring s;
};

class FlatJsonReader {
public:
    explicit FlatJsonReader(std::string_view input) : s_(input) {}

    bool parseObject(std::unordered_map<std::string, SimpleJsonValue>& out) {
        skipWs();
        if (!consume('{')) return false;
        skipWs();
        if (peek() == '}') {
            ++pos_;
            skipWs();
            return pos_ == s_.size();
        }
        while (pos_ < s_.size()) {
            skipWs();
            std::string key;
            if (!parseRawStringUtf8(key)) return false;
            skipWs();
            if (!consume(':')) return false;
            skipWs();
            SimpleJsonValue val;
            if (!parseValue(val)) return false;
            out.insert_or_assign(std::move(key), std::move(val));
            skipWs();
            if (consume(',')) continue;
            if (consume('}')) {
                skipWs();
                return pos_ == s_.size();
            }
            return false;
        }
        return false;
    }

private:
    std::string_view s_;
    size_t pos_ = 0;

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    bool consume(char ch) {
        if (peek() != ch) return false;
        ++pos_;
        return true;
    }
    void skipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    static bool hex4(std::string_view sv, size_t offset, uint16_t& out) {
        if (offset + 4 > sv.size()) return false;
        uint16_t v = 0;
        for (size_t i = 0; i < 4; ++i) {
            char c = sv[offset + i];
            uint16_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<uint16_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<uint16_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') d = static_cast<uint16_t>(10 + c - 'A');
            else return false;
            v = static_cast<uint16_t>((v << 4) | d);
        }
        out = v;
        return true;
    }

    static void appendUtf8(uint32_t cp, std::string& out) {
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parseRawStringUtf8(std::string& out) {
        if (!consume('"')) return false;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) return false;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) return false;
            char esc = s_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint16_t u1 = 0;
                if (!hex4(s_, pos_, u1)) return false;
                pos_ += 4;
                uint32_t cp = u1;
                if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
                    if (pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                        uint16_t u2 = 0;
                        if (hex4(s_, pos_ + 2, u2) && u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                            pos_ += 6;
                            cp = 0x10000u + (((static_cast<uint32_t>(u1) - 0xD800u) << 10) |
                                             (static_cast<uint32_t>(u2) - 0xDC00u));
                        }
                    }
                }
                appendUtf8(cp, out);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool skipComposite(char openCh, char closeCh, int depth) {
        if (depth > 32 || !consume(openCh)) return false;
        while (pos_ < s_.size()) {
            skipWs();
            char c = peek();
            if (c == closeCh) {
                ++pos_;
                return true;
            }
            if (c == '"') {
                std::string dummy;
                if (!parseRawStringUtf8(dummy)) return false;
            } else if (c == '{') {
                if (!skipComposite('{', '}', depth + 1)) return false;
            } else if (c == '[') {
                if (!skipComposite('[', ']', depth + 1)) return false;
            } else {
                ++pos_;
            }
        }
        return false;
    }

    bool parseValue(SimpleJsonValue& out) {
        char c = peek();
        if (c == '"') {
            std::string utf8;
            if (!parseRawStringUtf8(utf8)) return false;
            out.kind = SimpleJsonValue::Kind::stringVal;
            out.s = utf8ToWidePortable(utf8);
            return true;
        }
        if (c == 't' && s_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out.kind = SimpleJsonValue::Kind::boolVal;
            out.b = true;
            return true;
        }
        if (c == 'f' && s_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out.kind = SimpleJsonValue::Kind::boolVal;
            out.b = false;
            return true;
        }
        if (c == 'n' && s_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out.kind = SimpleJsonValue::Kind::nullVal;
            return true;
        }
        if (c == '{') {
            out.kind = SimpleJsonValue::Kind::other;
            return skipComposite('{', '}', 0);
        }
        if (c == '[') {
            out.kind = SimpleJsonValue::Kind::other;
            return skipComposite('[', ']', 0);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = pos_;
            if (s_[pos_] == '-') ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return false;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            if (pos_ < s_.size() && s_[pos_] == '.') {
                ++pos_;
                if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return false;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            }
            if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
                ++pos_;
                if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
                if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return false;
                while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            }
            std::string numStr(s_.substr(start, pos_ - start));
            char* endPtr = nullptr;
            double v = std::strtod(numStr.c_str(), &endPtr);
            if (!endPtr || *endPtr != '\0' || !std::isfinite(v)) return false;
            out.kind = SimpleJsonValue::Kind::numberVal;
            out.n = v;
            return true;
        }
        return false;
    }
};

} // namespace

// ---------- GsmtcFallbackTracker ----------

GsmtcFallbackTracker::GsmtcFallbackTracker(unsigned transientThreshold, uint64_t reprobeIntervalMs) noexcept
    : transientThreshold_(transientThreshold == 0 ? 1 : transientThreshold),
      reprobeIntervalMs_(reprobeIntervalMs) {}

bool GsmtcFallbackTracker::isPermanentError(int32_t hr) noexcept {
    return hr == kHrRegdbClassNotReg ||
           hr == kHrClassNotAvailable ||
           hr == kHrCoClassString ||
           hr == kHrNoInterface;
}

void GsmtcFallbackTracker::onFailure(int32_t hr, uint64_t nowMs) noexcept {
    lastError_ = hr;
    if (consecutiveFailures_ < 1000000u) ++consecutiveFailures_;
    if (isPermanentError(hr)) {
        permanentFailure_ = true;
        fallbackActive_ = true;
        nextProbeAtMs_ = nowMs + reprobeIntervalMs_;
        return;
    }
    if (fallbackActive_ || consecutiveFailures_ >= transientThreshold_) {
        fallbackActive_ = true;
        nextProbeAtMs_ = nowMs + reprobeIntervalMs_;
    }
}

void GsmtcFallbackTracker::onSuccess() noexcept {
    consecutiveFailures_ = 0;
    lastError_ = 0;
    nextProbeAtMs_ = 0;
    fallbackActive_ = false;
    permanentFailure_ = false;
}

bool GsmtcFallbackTracker::shouldProbeGsmtc(uint64_t nowMs) const noexcept {
    if (!fallbackActive_) return true;
    return nowMs >= nextProbeAtMs_;
}

// ---------- Desktop Player Matching & Capabilities ----------

std::optional<DesktopPlayerMatch> matchDesktopPlayer(std::wstring_view exeOrPath) {
    std::wstring name = toLowerWide(extractFileName(exeOrPath));
    if (name.empty()) return std::nullopt;
    if (name.ends_with(L".exe")) name.resize(name.size() - 4);

    static constexpr std::pair<std::wstring_view, DesktopPlayerMatch> kExact[] = {
        {L"cloudmusic", {DesktopPlayerKind::netease, L"cloudmusic.exe"}},
        {L"qqmusic", {DesktopPlayerKind::qqmusic, L"QQMusic.exe"}},
        {L"kugou", {DesktopPlayerKind::kugou, L"KuGou.exe"}},
        {L"kwmusic", {DesktopPlayerKind::kuwo, L"kwmusic.exe"}},
        {L"kuwo", {DesktopPlayerKind::kuwo, L"kwmusic.exe"}},
        {L"sodamusic", {DesktopPlayerKind::sodamusic, L"SodaMusic.exe"}},
        {L"migumusic", {DesktopPlayerKind::migu, L"MiguMusic.exe"}},
        {L"migu", {DesktopPlayerKind::migu, L"MiguMusic.exe"}},
        {L"spotify", {DesktopPlayerKind::spotify, L"Spotify.exe"}},
        {L"applemusic", {DesktopPlayerKind::applemusic, L"AppleMusic.exe"}},
        {L"youtube music", {DesktopPlayerKind::youtubemusic, L"YouTubeMusic.exe"}},
        {L"youtubemusic", {DesktopPlayerKind::youtubemusic, L"YouTubeMusic.exe"}},
        {L"pear-desktop", {DesktopPlayerKind::youtubemusic, L"YouTubeMusic.exe"}},
        {L"potplayer", {DesktopPlayerKind::potplayer, L"PotPlayerMini64.exe"}},
        {L"potplayer64", {DesktopPlayerKind::potplayer, L"PotPlayer64.exe"}},
        {L"potplayermini", {DesktopPlayerKind::potplayer, L"PotPlayerMini.exe"}},
        {L"potplayermini64", {DesktopPlayerKind::potplayer, L"PotPlayerMini64.exe"}},
        {L"foobar2000", {DesktopPlayerKind::foobar2000, L"foobar2000.exe"}},
        {L"musicbee", {DesktopPlayerKind::musicbee, L"MusicBee.exe"}},
        {L"aimp", {DesktopPlayerKind::aimp, L"AIMP.exe"}},
        {L"saltplayer", {DesktopPlayerKind::saltplayer, L"SaltPlayer.exe"}},
        {L"lx-music-desktop", {DesktopPlayerKind::lxmusic, L"lx-music-desktop.exe"}},
        {L"lxmusic", {DesktopPlayerKind::lxmusic, L"lx-music-desktop.exe"}},
        {L"musicfree", {DesktopPlayerKind::musicfree, L"MusicFree.exe"}},
        {L"yesplaymusic", {DesktopPlayerKind::yesplaymusic, L"YesPlayMusic.exe"}},
        {L"cider", {DesktopPlayerKind::cider, L"Cider.exe"}},
    };
    for (const auto& [exe, match] : kExact) {
        if (name == exe) return match;
    }
    return std::nullopt;
}

bool hasExclusiveFallbackAdapters(const MediaPolicy* policy, std::wstring_view pinned) {
    static constexpr std::wstring_view kSources[] = {
        L"cloudmusic.exe",
        L"QQMusic.exe",
        L"KuGou.exe",
        L"kwmusic.exe",
        L"kuwo.exe",
        L"SodaMusic.exe",
        L"MiguMusic.exe",
        L"Spotify.exe",
        L"AppleMusic.exe",
        L"YouTubeMusic.exe",
        L"pear-desktop.exe",
        L"PotPlayerMini64.exe",
        L"PotPlayer64.exe",
        L"PotPlayerMini.exe",
        L"foobar2000.exe",
        L"MusicBee.exe",
        L"AIMP.exe",
        L"SaltPlayer.exe",
        L"lx-music-desktop.exe",
        L"MusicFree.exe",
        L"YesPlayMusic.exe",
        L"Cider.exe",
    };
    if (!policy) {
        if (pinned.empty()) return true;
        return matchDesktopPlayer(pinned).has_value();
    }
    for (auto src : kSources) {
        if (policy->allows(src, pinned)) return true;
    }
    return false;
}

// ---------- Window Title Filtering & Parsing ----------

bool isIdleWindowTitle(std::wstring_view rawTitle) {
    std::wstring low = toLowerWide(rawTitle);
    if (low.empty()) return true;

    static constexpr std::wstring_view kExactIdle[] = {
        L"网易云音乐", L"netease cloud music", L"cloudmusic",
        L"qq音乐", L"qqmusic", L"qq 音乐",
        L"酷狗音乐", L"kugou", L"kugou music",
        L"酷我音乐", L"kuwo", L"kuwo music",
        L"汽水音乐", L"sodamusic", L"soda music",
        L"咪咕音乐", L"migu", L"migu music",
        L"spotify", L"spotify free", L"spotify premium", L"advertisement",
        L"apple music", L"applemusic", L"itunes",
        L"youtube music", L"youtubemusic",
        L"potplayer", L"potplayermini", L"potplayermini64", L"potplayer64",
        L"foobar2000", L"musicbee", L"aimp", L"aimp3", L"aimp4", L"aimp5",
        L"salt player", L"saltplayer", L"椒盐音乐",
        L"lx music", L"lx-music", L"lxmusic", L"洛雪音乐", L"洛雪音乐助手",
        L"musicfree", L"yesplaymusic", L"cider",
        L"桌面歌词", L"迷你模式", L"迷你播放器", L"mini mode", L"mini player",
        L"desktop lyrics", L"lyrics", L"歌词", L"播放列表", L"playlist",
        L"登录", L"登录网易云音乐", L"扫码登录", L"login", L"sign in",
        L"设置", L"偏好设置", L"settings", L"preferences", L"options",
        L"关于", L"about", L"提示", L"通知", L"notification", L"update", L"更新",
    };
    for (auto entry : kExactIdle) {
        if (low == entry) return true;
    }

    // 过滤带版本号或状态的纯应用标题（例如 "foobar2000 v2.1"、"PotPlayer 240618"、"网易云音乐 - 迷你模式"）
    static constexpr std::wstring_view kIdleSubstrings[] = {
        L"桌面歌词", L"迷你模式", L"迷你播放器", L"desktop lyrics", L"mini player", L"advertisement",
    };
    for (auto sub : kIdleSubstrings) {
        if (low.contains(sub)) return true;
    }
    if (low.starts_with(L"foobar2000 v") || low.starts_with(L"musicbee ") ||
        low.starts_with(L"aimp v") || low.starts_with(L"potplayer ")) {
        if (!low.contains(L" - ") && !low.contains(L" – ") && !low.contains(L" — ")) {
            return true;
        }
    }
    return false;
}

std::optional<ParsedWindowTrack> parseDesktopWindowTitle(DesktopPlayerKind kind, std::wstring_view rawTitle) {
    std::wstring_view trimmed = trimWide(rawTitle);
    if (trimmed.empty() || isIdleWindowTitle(trimmed)) return std::nullopt;

    std::wstring cleaned = stripKnownSuffix(kind, trimmed);
    if (cleaned.empty() || isIdleWindowTitle(cleaned)) return std::nullopt;

    // foobar2000 常见格式："[Album #01] Artist - Title" 或 "Artist - [Album #01] Title"
    if (kind == DesktopPlayerKind::foobar2000 && cleaned.starts_with(L"[")) {
        auto closeBracket = cleaned.find(L"] ");
        if (closeBracket != std::wstring::npos && closeBracket + 2 < cleaned.size()) {
            cleaned = std::wstring(trimWide(std::wstring_view(cleaned).substr(closeBracket + 2)));
        }
    }
    if (kind == DesktopPlayerKind::potplayer) {
        cleaned = stripMediaExtension(cleaned);
    }
    if (cleaned.empty() || isIdleWindowTitle(cleaned)) return std::nullopt;

    static constexpr std::wstring_view kDelimiters[] = {L" - ", L" – ", L" — "};
    for (auto delim : kDelimiters) {
        const auto pos = cleaned.find(delim);
        if (pos == std::wstring::npos) continue;
        std::wstring left(trimWide(std::wstring_view(cleaned).substr(0, pos)));
        std::wstring right(trimWide(std::wstring_view(cleaned).substr(pos + delim.size())));
        if (kind == DesktopPlayerKind::foobar2000 && right.starts_with(L"[")) {
            auto closeBracket = right.find(L"] ");
            if (closeBracket != std::wstring::npos && closeBracket + 2 < right.size()) {
                right = std::wstring(trimWide(std::wstring_view(right).substr(closeBracket + 2)));
            }
        }
        if (left.empty() || right.empty()) continue;

        ParsedWindowTrack result;
        if (isArtistFirst(kind)) {
            result.artist = std::move(left);
            result.title = std::move(right);
        } else {
            result.title = std::move(left);
            result.artist = std::move(right);
        }
        if (isIdleWindowTitle(result.title)) return std::nullopt;
        return result;
    }

    // 无分隔符时，仅在确实剥离了已知播放器后缀（且剥离后不是空闲标题）时才视作纯曲目标题，避免误识别普通弹窗
    if (cleaned != trimmed) {
        return ParsedWindowTrack{std::move(cleaned), L""};
    }
    return std::nullopt;
}

// ---------- NetEase CDP Trusted Cover URL & JSON Parser ----------

bool isTrustedNeteaseCoverUrl(std::wstring_view url) {
    if (url.empty() || url.size() > 2048) return false;
    for (wchar_t ch : url) {
        if (ch <= 0x20 || ch == 0x7F || ch == L'\\') return false;
    }

    std::wstring_view rest;
    if (startsWithIgnoreCase(url, L"https://")) {
        rest = url.substr(8);
    } else if (startsWithIgnoreCase(url, L"http://")) {
        rest = url.substr(7);
    } else {
        return false;
    }

    const auto pathSep = rest.find_first_of(L"/?#");
    std::wstring_view authority = pathSep == std::wstring_view::npos ? rest : rest.substr(0, pathSep);
    if (authority.empty() || authority.contains(L'@')) return false;

    std::wstring_view host = authority;
    if (const auto colon = authority.rfind(L':'); colon != std::wstring_view::npos) {
        std::wstring_view port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5) return false;
        for (wchar_t c : port) {
            if (c < L'0' || c > L'9') return false;
        }
        int portNum = 0;
        for (wchar_t c : port) portNum = portNum * 10 + (c - L'0');
        if (portNum <= 0 || portNum > 65535) return false;
        host = authority.substr(0, colon);
    }
    if (host.empty()) return false;

    std::wstring lowHost;
    lowHost.reserve(host.size());
    for (wchar_t c : host) {
        wchar_t lc = static_cast<wchar_t>(std::towlower(c));
        bool ok = (lc >= L'a' && lc <= L'z') || (lc >= L'0' && lc <= L'9') || lc == L'.' || lc == L'-';
        if (!ok) return false;
        lowHost.push_back(lc);
    }
    if (lowHost.front() == L'.' || lowHost.back() == L'.' || lowHost.contains(L"..")) return false;

    return lowHost == L"music.126.net" || lowHost.ends_with(L".music.126.net");
}

std::optional<std::wstring> normalizeTrustedNeteaseCoverUrl(std::wstring_view url) {
    if (!isTrustedNeteaseCoverUrl(url)) return std::nullopt;

    const bool isHttp = startsWithIgnoreCase(url, L"http://");
    const std::wstring_view rest = isHttp ? url.substr(7) : url.substr(8);
    const auto pathSep = rest.find_first_of(L"/?#");
    const std::wstring_view authority = (pathSep == std::wstring_view::npos) ? rest : rest.substr(0, pathSep);
    const std::wstring_view suffix = (pathSep == std::wstring_view::npos) ? std::wstring_view{} : rest.substr(pathSep);

    std::wstring_view host = authority;
    std::wstring_view port;
    if (const auto colon = authority.rfind(L':'); colon != std::wstring_view::npos) {
        host = authority.substr(0, colon);
        port = authority.substr(colon + 1);
    }

    if (isHttp) {
        // 仅允许将默认端口或 80/443 的受信任网易云 HTTP 链接升级为 HTTPS，拒绝非标准端口
        if (!port.empty() && port != L"80" && port != L"443") {
            return std::nullopt;
        }
    } else {
        if (!port.empty() && port != L"443") {
            return std::nullopt;
        }
    }

    std::wstring out;
    out.reserve(8 + host.size() + suffix.size() + 4);
    out.append(L"https://");
    out.append(host);
    if (!isHttp && port == L"443") {
        out.append(L":443");
    }
    out.append(suffix);
    return out;
}

std::optional<NeteaseCdpParsed> parseNeteaseCdpTimelineJson(std::string_view json, uint64_t nowMs) {
    if (json.empty() || json.size() > 65536) return std::nullopt;
    std::unordered_map<std::string, SimpleJsonValue> fields;
    FlatJsonReader reader(json);
    if (!reader.parseObject(fields)) return std::nullopt;

    auto getStr = [&](const char* key) -> std::wstring {
        auto it = fields.find(key);
        if (it == fields.end() || it->second.kind != SimpleJsonValue::Kind::stringVal) return {};
        return it->second.s;
    };
    auto getBool = [&](const char* key, bool fallback) -> bool {
        auto it = fields.find(key);
        if (it == fields.end() || it->second.kind != SimpleJsonValue::Kind::boolVal) return fallback;
        return it->second.b;
    };
    auto getNum = [&](const char* key, double fallback) -> double {
        auto it = fields.find(key);
        if (it == fields.end() || it->second.kind != SimpleJsonValue::Kind::numberVal) return fallback;
        return it->second.n;
    };

    NeteaseCdpParsed out;
    out.songId = getStr("songId");
    if (out.songId.empty() || out.songId.size() > 32) return std::nullopt;
    for (wchar_t c : out.songId) {
        if (c < L'0' || c > L'9') return std::nullopt;
    }

    out.title = std::wstring(trimWide(getStr("title")));
    if (out.title.empty()) return std::nullopt;
    out.artist = std::wstring(trimWide(getStr("artist")));
    out.album = std::wstring(trimWide(getStr("album")));

    std::wstring rawCover = getStr("coverUrl");
    if (auto safeCover = normalizeTrustedNeteaseCoverUrl(rawCover)) {
        out.coverUrl = std::move(*safeCover);
    }

    auto playingIt = fields.find("playing");
    if (playingIt == fields.end() || playingIt->second.kind != SimpleJsonValue::Kind::boolVal) {
        return std::nullopt;
    }
    out.playing = playingIt->second.b;
    out.controlReady = getBool("controlReady", false);

    double pos = getNum("position", -1.0);
    double dur = getNum("duration", 0.0);
    bool explicitHasTimeline = getBool("hasTimeline", true);
    bool validTimeline = explicitHasTimeline &&
                         std::isfinite(pos) && std::isfinite(dur) &&
                         dur > 0.0 && dur <= 86400.0 &&
                         pos >= 0.0 && pos <= dur + 1.0;
    if (validTimeline) {
        out.hasTimeline = true;
        out.duration = dur;
        out.position = std::clamp(pos, 0.0, dur);
    } else {
        out.hasTimeline = false;
        out.duration = 0.0;
        out.position = 0.0;
    }
    out.capturedMs = nowMs;
    return out;
}

// ---------- Fallback Playback Resolution (Zero-Fabrication Guard) ----------

FallbackPlaybackResolved resolveFallbackPlayback(const FallbackPlaybackInput& input) noexcept {
    FallbackPlaybackResolved out{};
    if (input.channel == FallbackChannel::none) return out;

    // 1. 严禁无脑伪造 playing = true
    switch (input.channel) {
    case FallbackChannel::neteaseCdp:
    case FallbackChannel::neteaseNative:
    case FallbackChannel::qqTransport:
        out.playing = input.reportedPlaying;
        break;
    case FallbackChannel::windowTitle:
        out.playing = input.wasapiAudioActive;
        break;
    case FallbackChannel::none:
        out.playing = false;
        break;
    }

    // 2. 严禁在无真实时间轴时伪造递增进度条
    const bool validTimeline = input.hasRealTimeline &&
                               std::isfinite(input.duration) && input.duration > 0.0 && input.duration <= 86400.0 &&
                               std::isfinite(input.position) && input.position >= 0.0;
    if (validTimeline) {
        out.hasTimeline = true;
        out.duration = input.duration;
        out.position = std::clamp(input.position, 0.0, input.duration);
    } else {
        out.hasTimeline = false;
        out.duration = 0.0;
        out.position = 0.0;
    }

    // 3. 严禁伪造 seek 成功：仅当真实支持跳转时 canSeek = true
    if (out.hasTimeline) {
        if (input.channel == FallbackChannel::neteaseCdp && input.cdpControlReady) {
            out.canSeek = true;
        } else if ((input.channel == FallbackChannel::neteaseNative || input.channel == FallbackChannel::windowTitle) &&
                   input.neteaseUiaAvailable) {
            out.canSeek = true;
        }
    }
    return out;
}

} // namespace island
