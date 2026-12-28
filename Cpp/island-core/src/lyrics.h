#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace island {
class Lyrics {
public:
    struct Cue {
        std::wstring_view text, translation, next;
        std::wstring_view prev, prevTranslation, nextTranslation;
        unsigned start = 0, end = 0;
        double fraction = 0, duration = 0;
    };
    using KrcDecoder = std::string(*)(std::string_view);
    void load(const std::filesystem::path& folder, const std::wstring& artist, const std::wstring& title);
    void loadPlayerCache(const std::wstring& artist, const std::wstring& title,
                         const std::wstring& source = {}, double durationSeconds = 0.0,
                         int64_t trackStartedUnixMs = 0, KrcDecoder krcDecoder = nullptr);
    void parse(std::string_view raw);
    bool empty() const { return lines.empty(); }
    double estimatedDuration() const { return lines.empty() ? 0.0 : (lines.back().time / 1000.0 + 5.0); }
    std::wstring_view line(double seconds) const;
    Cue at(double seconds) const;
private:
    struct Mark { int time; unsigned position; };
    struct Entry {
        int time;
        std::wstring text, translation;
        std::vector<Mark> marks;
    };
    std::vector<Entry> lines;
    int offset{};
};
}
