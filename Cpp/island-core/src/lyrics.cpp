#include "lyrics.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>

namespace island {
namespace {
std::optional<int> integer(std::string_view token) {
    if (token.starts_with('+')) token.remove_prefix(1);
    int value{};
    auto result = std::from_chars(token.data(),token.data()+token.size(),value);
    if (result.ec!=std::errc{} || result.ptr!=token.data()+token.size()) return {};
    return value;
}

std::optional<int> timestamp(std::string_view token) {
    auto colon = token.find(':');
    if (colon==token.npos) return {};
    auto minutes = integer(token.substr(0,colon));
    token.remove_prefix(colon+1);
    auto point = token.find_first_of(".:");
    auto seconds = integer(token.substr(0,point));
    if (!minutes || *minutes<0 || *minutes>1440 || !seconds || *seconds<0 || *seconds>59) return {};
    int time = (*minutes*60+*seconds)*1000;
    if (point==token.npos) return time;
    auto fraction = token.substr(point+1,3);
    auto part = integer(fraction);
    if (!part || *part<0) return {};
    return time+*part*(fraction.size()==1 ? 100 : fraction.size()==2 ? 10 : 1);
}

std::wstring text(std::string_view raw) {
    std::wstring result(raw.size(),L'\0');
    const auto length = static_cast<int>(raw.size());
    result.resize(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,raw.data(),length,result.data(),length));
    return result;
}
}

void Lyrics::parse(std::string_view raw) {
    lines.clear();
    offset = 0;
    if (raw.starts_with("\xef\xbb\xbf")) raw.remove_prefix(3);
    while (!raw.empty() && lines.size()<16384) {
        auto end = raw.find('\n');
        auto row = raw.substr(0,end);
        raw.remove_prefix(end==raw.npos ? raw.size() : end+1);
        if (row.ends_with('\r')) row.remove_suffix(1);
        if (row.size()>4096) continue;
        std::vector<int> times;
        while (row.starts_with('[') && times.size()<32) {
            auto close = row.find(']');
            if (close==row.npos) break;
            auto tag = row.substr(1,close-1);
            if (auto time = timestamp(tag)) times.push_back(*time);
            else if (tag.starts_with("offset:")) offset = std::clamp(integer(tag.substr(7)).value_or(0),-60000,60000);
            else if (!times.empty()) break;
            row.remove_prefix(close+1);
        }
        if (times.empty()) continue;
        Entry entry{};
        size_t consumed = 0;
        for (auto begin=row.find('<'); begin!=row.npos; begin=row.find('<',begin+1)) {
            auto endTag = row.find('>',begin+1);
            if (endTag==row.npos) break;
            auto mark = timestamp(row.substr(begin+1,endTag-begin-1));
            if (!mark) continue;
            entry.text += text(row.substr(consumed,begin-consumed));
            consumed = endTag+1;
            int relative = *mark-times.front();
            if (relative>=0 && (entry.marks.empty() || relative>entry.marks.back().time))
                entry.marks.push_back({relative,static_cast<unsigned>(entry.text.size())});
        }
        entry.text += text(row.substr(consumed));
        for (int time : times) {
            entry.time = time;
            lines.push_back(entry);
        }
    }
    std::ranges::stable_sort(lines,{},&Entry::time);
    size_t count = 0;
    for (size_t index=0; index<lines.size(); ++index) {
        auto& row = lines[index];
        if (count && lines[count-1].time==row.time) {
            auto& first = lines[count-1];
            if (first.text.empty()) first = std::move(row);
            else if (first.translation.empty() && first.text!=row.text) first.translation = std::move(row.text);
        } else {
            if (index!=count) lines[count] = std::move(row);
            ++count;
        }
    }
    lines.resize(count);
}

void Lyrics::load(const std::filesystem::path& folder, const std::wstring& artist, const std::wstring& title) {
    lines.clear();
    if (title.empty()) return;
    for (const auto& base : {artist+L" - "+title,title}) {
        if (base.empty() || base.size()>245 || base.find_first_of(L"\\/:*?\"<>|")!=base.npos || base.contains(L'\0')) continue;
        const auto path = folder/(base+L".lrc");
        std::error_code error;
        if (!std::filesystem::is_regular_file(path,error)) continue;
        auto length = std::filesystem::file_size(path,error);
        if (error || !length || length>1024*1024) continue;
        std::ifstream file(path,std::ios::binary);
        std::string bytes(static_cast<size_t>(length),'\0');
        if (file.read(bytes.data(),static_cast<std::streamsize>(length))) parse(bytes);
        if (!lines.empty()) break;
    }
}

std::wstring_view Lyrics::line(double seconds) const {
    return at(seconds).text;
}

Lyrics::Cue Lyrics::at(double seconds) const {
    double now = seconds*1000+offset;
    auto next = std::ranges::upper_bound(lines,now,{},&Entry::time);
    Cue cue;
    if (next!=lines.end()) cue.next = next->text;
    if (next==lines.begin()) return cue;
    auto& row = *std::prev(next);
    cue.text = row.text;
    cue.translation = row.translation;
    if (row.marks.empty()) return cue;
    double elapsed = now-row.time;
    auto mark = std::ranges::upper_bound(row.marks,elapsed,{},&Mark::time);
    if (mark==row.marks.begin()) return cue;
    auto& previous = *std::prev(mark);
    cue.start = previous.position;
    cue.end = mark==row.marks.end() ? static_cast<unsigned>(row.text.size()) : mark->position;
    int stop = mark!=row.marks.end() ? mark->time : next!=lines.end() ? next->time-row.time : previous.time+500;
    if (stop>previous.time && cue.end>cue.start) {
        cue.fraction = std::clamp((elapsed-previous.time)/(stop-previous.time),0.,1.);
        cue.duration = (stop-previous.time)/1000.;
    }
    return cue;
}
}
