#include "sources.h"
#include <algorithm>
#include <cwctype>

namespace island {
using Name = std::wstring_view;

static Name trim(Name input) {
    auto first = input.find_first_not_of(L" \t\r\n");
    return first == Name::npos ? Name{} : input.substr(first, input.find_last_not_of(L" \t\r\n") - first + 1);
}

static std::wstring lower(Name input) {
    std::wstring result(trim(input));
    std::ranges::transform(result, result.begin(),
                           [](wchar_t unit) { return static_cast<wchar_t>(std::towlower(unit)); });
    return result;
}

static Name identity(Name raw) {
    constexpr std::pair<Name, Name> aliases[]{{L"qqmusic", L"qqmusic"},
                                              {L"qq音乐", L"qqmusic"},
                                              {L"cloudmusic", L"netease"},
                                              {L"netease", L"netease"},
                                              {L"163music", L"netease"},
                                              {L"music.163", L"netease"},
                                              {L"wyy", L"netease"},
                                              {L"kugou", L"kugou"},
                                              {L"酷狗", L"kugou"},
                                              {L"kwmusic", L"kuwo"},
                                              {L"kuwo", L"kuwo"},
                                              {L"酷我", L"kuwo"},
                                              {L"spotify", L"spotify"},
                                              {L"sodamusic", L"sodamusic"},
                                              {L"汽水音乐", L"sodamusic"},
                                              {L"migu", L"migu"},
                                              {L"咪咕", L"migu"},
                                              {L"applemusic", L"applemusic"},
                                              {L"apple music", L"applemusic"},
                                              {L"youtubemusic", L"youtubemusic"},
                                              {L"youtube music", L"youtubemusic"},
                                              {L"potplayer", L"potplayer"},
                                              {L"saltplayer", L"saltplayer"},
                                              {L"salt player", L"saltplayer"},
                                              {L"lx-music", L"lxmusic"},
                                              {L"lxmusic", L"lxmusic"},
                                              {L"musicfree", L"musicfree"},
                                              {L"yesplaymusic", L"yesplaymusic"},
                                              {L"cider", L"cider"},
                                              {L"foobar", L"foobar2000"},
                                              {L"musicbee", L"musicbee"},
                                              {L"aimp", L"aimp"}};
    for (auto [part, canonical] : aliases)
        if (raw.contains(part)) return canonical;
    for (auto part : {L"chrome", L"msedge", L"firefox", L"browser", L"opera", L"brave", L"vivaldi"})
        if (raw.contains(part)) return L"browser";
    return raw;
}

static Name program(Name path) {
    if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') path = path.substr(1, path.size() - 2);
    path.remove_prefix(path.find_last_of(L"/\\") + 1);
    if (path.ends_with(L".exe")) path.remove_suffix(4);
    return path;
}

bool MediaPolicy::allows(Name source, Name pinned) const {
    auto raw = lower(source);
    if (raw.empty()) return false;
    if (!pinned.empty() && raw != lower(pinned) && program(raw) != lower(pinned)) return false;
    for (auto part : {L"explorer", L"shellexperiencehost", L"searchhost", L"startmenuexperiencehost"})
        if (raw.contains(part)) return false;
    auto canonical = identity(raw);
    auto matches = [&](const std::wstring& entry) {
        auto rule = lower(entry);
        if (rule == L"browser") return false;
        if (rule == canonical || raw == rule || program(raw) == program(rule)) return true;
        auto fragment = program(rule);
        if (fragment.empty() || fragment.contains(L'.')) return false;
        Name rest(raw);
        while (!rest.empty()) {
            auto end = rest.find_first_of(L".!/\\:");
            if (rest.substr(0, end) == fragment) return true;
            if (end == Name::npos) break;
            rest.remove_prefix(end + 1);
        }
        return false;
    };
    if (std::ranges::any_of(ignored, matches)) return false;
    if (canonical == L"browser") return browser;
    return !selectedOnly || std::ranges::any_of(selected, matches);
}

void normalizeMetadata(Name source, std::wstring& title, std::wstring& artist) {
    title = trim(title);
    artist = trim(artist);
    if (!artist.empty()) return;
    auto raw = lower(source);
    auto kind = identity(raw);
    if (kind != L"qqmusic" && kind != L"sodamusic" && kind != L"kugou" && kind != L"kuwo") return;
    for (auto delimiter : {L" - ", L" – ", L" — "}) {
        auto split = title.find(delimiter);
        if (split == Name::npos) continue;
        auto singer = trim(Name(title).substr(0, split)), song = trim(Name(title).substr(split + 3));
        if (!singer.empty() && !song.empty()) {
            artist = singer;
            title = song;
            return;
        }
    }
}
} // namespace island
