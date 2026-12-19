#include "lyrics.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <optional>

namespace island {
namespace {
std::optional<int> integer(std::string_view token) {
    if (token.starts_with('+')) token.remove_prefix(1);
    int value{};
    auto result = std::from_chars(token.data(), token.data() + token.size(), value);
    if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) return {};
    return value;
}

std::optional<int> timestamp(std::string_view token) {
    auto colon = token.find(':');
    if (colon == token.npos) return {};
    auto minutes = integer(token.substr(0, colon));
    token.remove_prefix(colon + 1);
    auto point = token.find_first_of(".:");
    auto seconds = integer(token.substr(0, point));
    if (!minutes || *minutes < 0 || *minutes > 1440 || !seconds || *seconds < 0 || *seconds > 59) return {};
    int time = (*minutes * 60 + *seconds) * 1000;
    if (point == token.npos) return time;
    auto fraction = token.substr(point + 1, 3);
    auto part = integer(fraction);
    if (!part || *part < 0) return {};
    return time + *part * (fraction.size() == 1 ? 100 : fraction.size() == 2 ? 10 : 1);
}

std::wstring text(std::string_view raw) {
    std::wstring result(raw.size(), L'\0');
    const auto length = static_cast<int>(raw.size());
    result.resize(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), length, result.data(), length));
    return result;
}
} // namespace

void Lyrics::parse(std::string_view raw) {
    lines.clear();
    offset = 0;
    if (raw.starts_with("\xef\xbb\xbf")) raw.remove_prefix(3);
    while (!raw.empty() && lines.size() < 16384) {
        auto end = raw.find('\n');
        auto row = raw.substr(0, end);
        raw.remove_prefix(end == raw.npos ? raw.size() : end + 1);
        if (row.ends_with('\r')) row.remove_suffix(1);
        if (row.size() > 4096) continue;
        std::vector<int> times;
        while (row.starts_with('[') && times.size() < 32) {
            auto close = row.find(']');
            if (close == row.npos) break;
            auto tag = row.substr(1, close - 1);
            if (auto time = timestamp(tag))
                times.push_back(*time);
            else if (tag.starts_with("offset:"))
                offset = std::clamp(integer(tag.substr(7)).value_or(0), -60000, 60000);
            else if (!times.empty())
                break;
            row.remove_prefix(close + 1);
        }
        if (times.empty()) continue;
        Entry entry{};
        size_t consumed = 0;
        for (auto begin = row.find('<'); begin != row.npos; begin = row.find('<', begin + 1)) {
            auto endTag = row.find('>', begin + 1);
            if (endTag == row.npos) break;
            auto mark = timestamp(row.substr(begin + 1, endTag - begin - 1));
            if (!mark) continue;
            entry.text += text(row.substr(consumed, begin - consumed));
            consumed = endTag + 1;
            int relative = *mark - times.front();
            if (relative >= 0 && (entry.marks.empty() || relative > entry.marks.back().time))
                entry.marks.push_back({relative, static_cast<unsigned>(entry.text.size())});
        }
        entry.text += text(row.substr(consumed));
        for (int time : times) {
            entry.time = time;
            lines.push_back(entry);
        }
    }
    std::ranges::stable_sort(lines, {}, &Entry::time);
    size_t count = 0;
    for (size_t index = 0; index < lines.size(); ++index) {
        auto& row = lines[index];
        if (count && lines[count - 1].time == row.time) {
            auto& first = lines[count - 1];
            if (first.text.empty())
                first = std::move(row);
            else if (first.translation.empty() && first.text != row.text)
                first.translation = std::move(row.text);
        } else {
            if (index != count) lines[count] = std::move(row);
            ++count;
        }
    }
    lines.resize(count);
}

void Lyrics::load(const std::filesystem::path& folder, const std::wstring& artist, const std::wstring& title) {
    lines.clear();
    if (title.empty()) return;
    for (const auto& base : {artist + L" - " + title, title}) {
        if (base.empty() || base.size() > 245 || base.find_first_of(L"\\/:*?\"<>|") != base.npos ||
            base.contains(L'\0'))
            continue;
        const auto path = folder / (base + L".lrc");
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) continue;
        auto length = std::filesystem::file_size(path, error);
        if (error || !length || length > 1024 * 1024) continue;
        std::ifstream file(path, std::ios::binary);
        std::string bytes(static_cast<size_t>(length), '\0');
        if (file.read(bytes.data(), static_cast<std::streamsize>(length))) parse(bytes);
        if (!lines.empty()) break;
    }
}

namespace {

std::wstring normalizeKey(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (std::iswalnum(c) || c >= 0x4E00) out.push_back(static_cast<wchar_t>(std::towlower(c)));
    }
    return out;
}

std::optional<int64_t> parseTtmlTimeMs(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
    if (s.empty()) return std::nullopt;
    if (s.ends_with("ms")) {
        s.remove_suffix(2);
        double v = std::strtod(std::string(s).c_str(), nullptr);
        return (std::isfinite(v) && v >= 0.0) ? std::optional<int64_t>(static_cast<int64_t>(std::llround(v)))
                                              : std::nullopt;
    }
    if (s.ends_with('s')) {
        s.remove_suffix(1);
        double v = std::strtod(std::string(s).c_str(), nullptr);
        return (std::isfinite(v) && v >= 0.0) ? std::optional<int64_t>(static_cast<int64_t>(std::llround(v * 1000.0)))
                                              : std::nullopt;
    }
    double total = 0.0;
    size_t parts = 0;
    while (!s.empty() && parts < 4) {
        auto colon = s.find(':');
        auto seg = (colon == std::string_view::npos) ? s : s.substr(0, colon);
        double v = std::strtod(std::string(seg).c_str(), nullptr);
        if (!std::isfinite(v) || v < 0.0) return std::nullopt;
        total = total * 60.0 + v;
        ++parts;
        if (colon == std::string_view::npos) break;
        s.remove_prefix(colon + 1);
    }
    return parts > 0 ? std::optional<int64_t>(static_cast<int64_t>(std::llround(total * 1000.0))) : std::nullopt;
}

std::string unescapeXml(std::string s) {
    auto rep = [&](std::string_view a, std::string_view b) {
        size_t p = 0;
        while ((p = s.find(a, p)) != std::string::npos) {
            s.replace(p, a.size(), b);
            p += b.size();
        }
    };
    rep("&quot;", "\"");
    rep("&apos;", "'");
    rep("&lt;", "<");
    rep("&gt;", ">");
    rep("&amp;", "&");
    return s;
}

std::string jsonUnescapeField(std::string_view json, std::string_view key) {
    std::string needle = "\"";
    needle.append(key);
    needle.append("\"");
    auto pos = json.find(needle);
    if (pos == std::string_view::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string_view::npos) return {};
    ++pos;
    std::string out;
    for (size_t i = pos; i < json.size(); ++i) {
        char c = json[i];
        if (c == '"') break;
        if (c == '\\' && i + 1 < json.size()) {
            char n = json[++i];
            if (n == 'n')
                out.push_back('\n');
            else if (n == 'r')
                out.push_back('\r');
            else if (n == 't')
                out.push_back('\t');
            else if (n == '"' || n == '\\' || n == '/')
                out.push_back(n);
            else if (n == 'u' && i + 4 < json.size()) {
                unsigned code = 0;
                for (int k = 1; k <= 4; ++k) {
                    char h = json[i + k];
                    code <<= 4;
                    if (h >= '0' && h <= '9')
                        code |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f')
                        code |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F')
                        code |= static_cast<unsigned>(h - 'A' + 10);
                }
                i += 4;
                if (code < 0x80)
                    out.push_back(static_cast<char>(code));
                else if (code < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string xmlAttr(std::string_view tag, std::string_view name) {
    std::string needle = " ";
    needle.append(name);
    needle.append("=\"");
    auto p = tag.find(needle);
    if (p == std::string_view::npos) return {};
    p += needle.size();
    auto e = tag.find('"', p);
    return (e == std::string_view::npos) ? std::string{} : std::string(tag.substr(p, e - p));
}

std::string formatLrcStamp(int64_t ms, char openCh, char closeCh) {
    if (ms < 0) ms = 0;
    int64_t m = ms / 60000;
    int64_t s = (ms % 60000) / 1000;
    int64_t r = ms % 1000;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%c%02lld:%02lld.%03lld%c", openCh, m, s, r, closeCh);
    return buf;
}

std::string parseAppleTtmlToLrc(std::string_view jsonBytes, double durationSeconds) {
    if (jsonBytes.starts_with("\xef\xbb\xbf")) jsonBytes.remove_prefix(3);
    if (jsonUnescapeField(jsonBytes, "status") != "success") return {};
    std::string ttml = jsonUnescapeField(jsonBytes, "ttml");
    if (ttml.empty() || ttml.find("<tt") == std::string::npos) return {};
    auto bodyPos = ttml.find("<body");
    if (bodyPos == std::string::npos) return {};
    auto bodyEnd = ttml.find('>', bodyPos);
    if (bodyEnd == std::string::npos) return {};
    auto durMs = parseTtmlTimeMs(xmlAttr(std::string_view(ttml).substr(bodyPos, bodyEnd - bodyPos), "dur"));
    if (durationSeconds > 0.0 && durMs) {
        int64_t want = static_cast<int64_t>(std::llround(durationSeconds * 1000.0));
        if (std::abs(*durMs - want) > 1000) return {};
    }
    std::string out;
    size_t cur = bodyEnd + 1;
    while (cur < ttml.size()) {
        auto pOpen = ttml.find("<p", cur);
        if (pOpen == std::string::npos) break;
        auto pTagEnd = ttml.find('>', pOpen);
        if (pTagEnd == std::string::npos) break;
        auto pClose = ttml.find("</p>", pTagEnd);
        if (pClose == std::string::npos) break;
        cur = pClose + 4;
        std::string_view pTag = std::string_view(ttml).substr(pOpen, pTagEnd - pOpen);
        auto pBegin = parseTtmlTimeMs(xmlAttr(pTag, "begin"));
        auto pEnd = parseTtmlTimeMs(xmlAttr(pTag, "end"));
        if (!pBegin) continue;
        std::string_view inner = std::string_view(ttml).substr(pTagEnd + 1, pClose - pTagEnd - 1);
        std::string lineStr = formatLrcStamp(*pBegin, '[', ']');
        bool hasSpans = false;
        int64_t lastEnd = pEnd.value_or(*pBegin + 500);
        size_t sc = 0;
        while (sc < inner.size()) {
            auto sOpen = inner.find("<span", sc);
            if (sOpen == std::string_view::npos) break;
            auto sTagEnd = inner.find('>', sOpen);
            if (sTagEnd == std::string_view::npos) break;
            auto sClose = inner.find("</span>", sTagEnd);
            if (sClose == std::string_view::npos) break;
            sc = sClose + 7;
            std::string_view sTag = inner.substr(sOpen, sTagEnd - sOpen);
            auto sb = parseTtmlTimeMs(xmlAttr(sTag, "begin"));
            auto se = parseTtmlTimeMs(xmlAttr(sTag, "end"));
            std::string word = unescapeXml(std::string(inner.substr(sTagEnd + 1, sClose - sTagEnd - 1)));
            if (sb && !word.empty()) {
                hasSpans = true;
                lineStr.append(formatLrcStamp(*sb, '<', '>'));
                lineStr.append(word);
                if (se) lastEnd = *se;
            }
        }
        if (hasSpans) {
            lineStr.append(formatLrcStamp(lastEnd, '<', '>'));
            lineStr.push_back('\n');
            out.append(lineStr);
        } else {
            std::string plain;
            bool inTag = false;
            for (char ch : inner) {
                if (ch == '<')
                    inTag = true;
                else if (ch == '>')
                    inTag = false;
                else if (!inTag)
                    plain.push_back(ch);
            }
            plain = unescapeXml(std::move(plain));
            while (!plain.empty() &&
                   (plain.front() == ' ' || plain.front() == '\t' || plain.front() == '\r' || plain.front() == '\n'))
                plain.erase(plain.begin());
            while (!plain.empty() &&
                   (plain.back() == ' ' || plain.back() == '\t' || plain.back() == '\r' || plain.back() == '\n'))
                plain.pop_back();
            if (!plain.empty()) {
                lineStr.append(plain);
                lineStr.push_back('\n');
                out.append(lineStr);
            }
        }
    }
    return out;
}

std::filesystem::path readKugouIniLyricPath(const std::filesystem::path& iniPath) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(iniPath, ec)) return {};
    auto sz = std::filesystem::file_size(iniPath, ec);
    if (ec || sz == 0 || sz > 1024 * 1024) return {};
    std::ifstream f(iniPath, std::ios::binary);
    std::string raw(static_cast<size_t>(sz), '\0');
    if (!f.read(raw.data(), static_cast<std::streamsize>(sz))) return {};
    std::wstring text;
    if (raw.size() >= 2 &&
        ((static_cast<uint8_t>(raw[0]) == 0xFF && static_cast<uint8_t>(raw[1]) == 0xFE) || raw[1] == '\0')) {
        size_t off = (static_cast<uint8_t>(raw[0]) == 0xFF && static_cast<uint8_t>(raw[1]) == 0xFE) ? 2 : 0;
        for (size_t i = off; i + 1 < raw.size(); i += 2) {
            wchar_t wc = static_cast<wchar_t>(static_cast<uint8_t>(raw[i]) | (static_cast<uint8_t>(raw[i + 1]) << 8));
            text.push_back(wc);
        }
    } else {
        if (raw.starts_with("\xef\xbb\xbf")) raw.erase(0, 3);
        int n = MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
        if (n > 0) {
            text.resize(n);
            MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), text.data(), n);
        }
    }
    size_t pos = 0;
    while (pos < text.size()) {
        auto nl = text.find(L'\n', pos);
        auto line = (nl == std::wstring::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::wstring::npos) ? text.size() : nl + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        auto eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring k = line.substr(0, eq);
        while (!k.empty() && std::iswspace(k.front()))
            k.erase(k.begin());
        while (!k.empty() && std::iswspace(k.back()))
            k.pop_back();
        if (_wcsicmp(k.c_str(), L"LyricPath") == 0) {
            std::wstring v = line.substr(eq + 1);
            while (!v.empty() && (std::iswspace(v.front()) || v.front() == L'"'))
                v.erase(v.begin());
            while (!v.empty() && (std::iswspace(v.back()) || v.back() == L'"'))
                v.pop_back();
            if (!v.empty()) return std::filesystem::path(v);
        }
    }
    return {};
}

} // namespace

void Lyrics::loadPlayerCache(const std::wstring& artist, const std::wstring& title, const std::wstring& source,
                             double durationSeconds, int64_t trackStartedUnixMs, KrcDecoder krcDecoder) {
    if (!lines.empty() || title.empty()) return;
    auto envPath = [](const wchar_t* key) -> std::filesystem::path {
        wchar_t buf[32768]{};
        DWORD len = GetEnvironmentVariableW(key, buf, ARRAYSIZE(buf));
        return (len > 0 && len < ARRAYSIZE(buf)) ? std::filesystem::path(buf) : std::filesystem::path{};
    };
    const std::filesystem::path appData = envPath(L"APPDATA");
    const std::filesystem::path localAppData = envPath(L"LOCALAPPDATA");
    std::wstring lowSource = source;
    for (auto& c : lowSource)
        c = static_cast<wchar_t>(std::towlower(c));
    const bool isApple =
        lowSource.find(L"applemusic") != std::wstring::npos || lowSource.find(L"appleinc") != std::wstring::npos;
    const bool isKugou = lowSource.find(L"kugou") != std::wstring::npos;

    // 1. Apple Music 本地 TTML 缓存（对照原版 player_cache.rs）
    if ((isApple || source.empty()) && !localAppData.empty() && durationSeconds > 0.0) {
        std::error_code ec;
        auto packages = localAppData / L"Packages";
        if (std::filesystem::is_directory(packages, ec)) {
            int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                .count();
            int64_t refMs = (trackStartedUnixMs > 0) ? trackStartedUnixMs : nowMs;
            int seen = 0;
            for (const auto& pkg : std::filesystem::directory_iterator(packages, ec)) {
                auto name = pkg.path().filename().wstring();
                if (!name.starts_with(L"AppleInc.AppleMusicWin_")) continue;
                auto root = pkg.path() / L"AC" / L"INetCache";
                if (!std::filesystem::is_directory(root, ec)) continue;
                std::vector<std::pair<std::filesystem::path, int>> stack{{root, 0}};
                while (!stack.empty() && seen < 4096) {
                    auto [dir, depth] = stack.back();
                    stack.pop_back();
                    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                        if (++seen > 4096) break;
                        if (depth < 5 && entry.is_directory(ec)) {
                            stack.emplace_back(entry.path(), depth + 1);
                            continue;
                        }
                        if (!entry.is_regular_file(ec)) continue;
                        auto fn = entry.path().filename().wstring();
                        if (!fn.starts_with(L"ttmlLyrics") || !fn.ends_with(L".json")) continue;
                        auto fsz = entry.file_size(ec);
                        if (ec || fsz == 0 || fsz > 2 * 1024 * 1024) continue;
                        auto ft = entry.last_write_time(ec);
                        if (!ec) {
                            auto sysTp = std::chrono::clock_cast<std::chrono::system_clock>(ft);
                            int64_t fms =
                                std::chrono::duration_cast<std::chrono::milliseconds>(sysTp.time_since_epoch()).count();
                            if (fms < refMs - 5000 || fms > nowMs + 2000) continue;
                        }
                        std::ifstream f(entry.path(), std::ios::binary);
                        std::string bytes(static_cast<size_t>(fsz), '\0');
                        if (f.read(bytes.data(), static_cast<std::streamsize>(fsz))) {
                            std::string lrc = parseAppleTtmlToLrc(bytes, durationSeconds);
                            if (!lrc.empty()) {
                                parse(lrc);
                                if (!lines.empty()) return;
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. 酷狗本地加密 KRC 缓存（对照原版 player_cache.rs）
    if ((isKugou || source.empty()) && !appData.empty() && krcDecoder) {
        std::vector<std::filesystem::path> kugouDirs;
        if (auto iniDir = readKugouIniLyricPath(appData / L"KuGou8" / L"KuGou.ini"); !iniDir.empty()) {
            kugouDirs.push_back(std::move(iniDir));
        }
        kugouDirs.push_back(appData / L"KuGou8" / L"Lyric");
        kugouDirs.push_back(appData / L"KuGou" / L"Lyric");
        const std::wstring wantArtist = normalizeKey(artist);
        const std::wstring wantTitle = normalizeKey(title);
        std::error_code ec;
        for (const auto& dir : kugouDirs) {
            if (!std::filesystem::is_directory(dir, ec)) continue;
            int scanned = 0;
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (++scanned > 4096) break;
                if (!entry.is_regular_file(ec)) continue;
                auto fn = entry.path().filename().wstring();
                if (fn.size() < 40) continue;
                std::wstring ext = fn.substr(fn.size() - 4);
                if (_wcsicmp(ext.c_str(), L".krc") != 0) continue;
                auto sep = fn.find(L" - ");
                if (sep == std::wstring::npos) continue;
                std::wstring fArtist = normalizeKey(fn.substr(0, sep));
                std::wstring rest = fn.substr(sep + 3);
                auto dash = rest.find(L'-');
                std::wstring fTitle = normalizeKey(dash == std::wstring::npos ? rest : rest.substr(0, dash));
                if (fTitle != wantTitle || (!wantArtist.empty() && fArtist != wantArtist)) continue;
                auto fsz = entry.file_size(ec);
                if (ec || fsz < 16 || fsz > 2 * 1024 * 1024) continue;
                std::ifstream f(entry.path(), std::ios::binary);
                std::string bytes(static_cast<size_t>(fsz), '\0');
                if (f.read(bytes.data(), static_cast<std::streamsize>(fsz)) && bytes.starts_with("krc1")) {
                    std::string lrc = krcDecoder(bytes);
                    if (!lrc.empty()) {
                        parse(lrc);
                        if (!lines.empty()) return;
                    }
                }
            }
        }
    }

    // 3. 通用目录 .lrc 兜底
    std::vector<std::filesystem::path> dirs;
    if (!appData.empty()) {
        dirs.push_back(appData / L"KuGou8" / L"Lyric");
        dirs.push_back(appData / L"KuGou" / L"Lyric");
    }
    if (!localAppData.empty()) {
        dirs.push_back(localAppData / L"Packages" / L"AppleInc.AppleMusicWin_nzyj5cx40ttqa" / L"LocalCache");
    }
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec)) continue;
        load(dir, artist, title);
        if (!lines.empty()) return;
    }
}

std::wstring_view Lyrics::line(double seconds) const {
    return at(seconds).text;
}

Lyrics::Cue Lyrics::at(double seconds) const {
    double now = seconds * 1000 + offset;
    auto next = std::ranges::upper_bound(lines, now, {}, &Entry::time);
    Cue cue;
    if (next != lines.end()) cue.next = next->text;
    if (next == lines.begin()) return cue;
    auto& row = *std::prev(next);
    cue.text = row.text;
    cue.translation = row.translation;
    if (row.marks.empty()) return cue;
    double elapsed = now - row.time;
    auto mark = std::ranges::upper_bound(row.marks, elapsed, {}, &Mark::time);
    if (mark == row.marks.begin()) return cue;
    auto& previous = *std::prev(mark);
    cue.start = previous.position;
    cue.end = mark == row.marks.end() ? static_cast<unsigned>(row.text.size()) : mark->position;
    int stop = mark != row.marks.end() ? mark->time : next != lines.end() ? next->time - row.time : previous.time + 500;
    if (stop > previous.time && cue.end > cue.start) {
        cue.fraction = std::clamp((elapsed - previous.time) / (stop - previous.time), 0., 1.);
        cue.duration = (stop - previous.time) / 1000.;
    }
    return cue;
}
} // namespace island
