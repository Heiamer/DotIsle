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
        unsigned start = 0, end = 0;
        double fraction = 0, duration = 0;
    };
    void load(const std::filesystem::path& folder, const std::wstring& artist, const std::wstring& title);
    void parse(std::string_view raw);
    bool empty() const { return lines.empty(); }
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
