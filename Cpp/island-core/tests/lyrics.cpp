#include "lyrics.h"

int main() {
    island::Lyrics lyrics;
    lyrics.parse("\xef\xbb\xbf[offset:+200]\r\n[00:04.500]最后\n[00:01.00][00:03.0]<00:01.00>晚风<00:02.00>轻吹\r\n[00:"
                 "02.00]\n[00:90.00]无效");
    if (!lyrics.line(0.79).empty() || lyrics.line(0.80) != L"晚风轻吹" || !lyrics.line(2).empty()) return 1;
    if (lyrics.line(3) != L"晚风轻吹" || lyrics.line(4.3) != L"最后" || lyrics.line(100) != L"最后") return 2;
    auto repeat = lyrics.at(3.3);
    if (repeat.start != 0 || repeat.end != 2 || repeat.fraction != 0.5 || repeat.next != L"最后") return 5;
    lyrics.parse("[00:01]<00:01>🎵<00:01.5>风<00:02>\n[00:01]Wind\n[00:03]夜");
    auto cue = lyrics.at(1.75);
    if (cue.translation != L"Wind" || cue.next != L"夜" || cue.start != 2 || cue.end != 3 || cue.fraction != 0.5 ||
        cue.duration != 0.5)
        return 6;
    if (lyrics.at(2.1).start != 3 || lyrics.at(2.1).end != 3 || lyrics.at(3).start != 0) return 7;
    lyrics.parse("[offset:-500]\n[00:00]Hello\n[100:00.12]世界");
    if (!lyrics.line(0.49).empty() || lyrics.line(0.5) != L"Hello" || lyrics.line(6001) != L"世界") return 3;
    lyrics.parse("");
    return lyrics.line(10).empty() ? 0 : 4;
}
