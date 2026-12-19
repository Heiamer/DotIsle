#include "lyrics.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <string>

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

    // Verify zero-padded LRC timestamps and word-level enhanced LRC tags.
    lyrics.parse("[00:05.007]<00:05.007>Hi<00:06.050>There<00:07.100>\n[01:02.009]End");
    if (!lyrics.line(5.006).empty() || lyrics.line(5.007) != L"HiThere") return 8;
    auto padded = lyrics.at(5.5285);
    if (padded.start != 0 || padded.end != 2 || padded.next != L"End") return 9;
    if (lyrics.line(62.008) != L"HiThere" || lyrics.line(62.009) != L"End") return 10;

    // Exercise Apple Music TTML -> LRC formatting (formatLrcStamp) via loadPlayerCache.
    {
        std::error_code ec;
        auto tempRoot = std::filesystem::temp_directory_path(ec) / L"dotisle_lyrics_test_localappdata";
        std::filesystem::remove_all(tempRoot, ec);
        auto cacheDir = tempRoot / L"Packages" / L"AppleInc.AppleMusicWin_test" / L"AC" / L"INetCache";
        std::filesystem::create_directories(cacheDir, ec);
        {
            std::ofstream ofs(cacheDir / L"ttmlLyrics_test.json", std::ios::binary);
            ofs << R"({"status":"success","ttml":"<tt><body dur=\"10s\"><p begin=\"00:01.005\" end=\"00:03.250\"><span begin=\"00:01.005\" end=\"00:02.050\">Hi</span><span begin=\"00:02.050\" end=\"00:03.250\">There</span></p></body></tt>"})";
        }
        wchar_t prevBuf[32768]{};
        DWORD prevLen = GetEnvironmentVariableW(L"LOCALAPPDATA", prevBuf, ARRAYSIZE(prevBuf));
        const bool hadPrev = (prevLen > 0 && prevLen < ARRAYSIZE(prevBuf));
        const std::wstring prevVal = hadPrev ? std::wstring(prevBuf, prevLen) : std::wstring{};
        SetEnvironmentVariableW(L"LOCALAPPDATA", tempRoot.c_str());

        island::Lyrics ttmlLyrics;
        ttmlLyrics.loadPlayerCache(L"Artist", L"Song", L"AppleMusic", 10.0);

        SetEnvironmentVariableW(L"LOCALAPPDATA", hadPrev ? prevVal.c_str() : nullptr);
        std::filesystem::remove_all(tempRoot, ec);

        if (!ttmlLyrics.line(1.004).empty() || ttmlLyrics.line(1.005) != L"HiThere") return 11;
        auto ttmlCue = ttmlLyrics.at(2.5);
        if (ttmlCue.start != 2 || ttmlCue.end != 7) return 12;
    }

    lyrics.parse("");
    return lyrics.line(10).empty() ? 0 : 4;
}
