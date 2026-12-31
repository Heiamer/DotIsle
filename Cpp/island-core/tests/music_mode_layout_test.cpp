#include "music.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {

int g_passed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, line, expr);
        std::fflush(stderr);
        std::abort();
    }
}

#define CHECK(expr) checkImpl((expr), #expr, __LINE__)

void testMusicCardModeCycleAndParsing() {
    using namespace island;
    CHECK(nextMusicCardMode(MusicCardMode::Split) == MusicCardMode::LyricsOnly);
    CHECK(nextMusicCardMode(MusicCardMode::LyricsOnly) == MusicCardMode::PlayerOnly);
    CHECK(nextMusicCardMode(MusicCardMode::PlayerOnly) == MusicCardMode::Split);

    CHECK(parseMusicCardMode(L"Split") == MusicCardMode::Split);
    CHECK(parseMusicCardMode(L"LyricsOnly") == MusicCardMode::LyricsOnly);
    CHECK(parseMusicCardMode(L"lyricsOnly") == MusicCardMode::LyricsOnly);
    CHECK(parseMusicCardMode(L"Lyrics") == MusicCardMode::LyricsOnly);
    CHECK(parseMusicCardMode(L"PlayerOnly") == MusicCardMode::PlayerOnly);
    CHECK(parseMusicCardMode(L"playerOnly") == MusicCardMode::PlayerOnly);
    CHECK(parseMusicCardMode(L"Player") == MusicCardMode::PlayerOnly);
    CHECK(parseMusicCardMode(L"") == MusicCardMode::Split);
    CHECK(parseMusicCardMode(L"UnknownMode") == MusicCardMode::Split);

    CHECK(std::wstring_view(musicCardModeKey(MusicCardMode::Split)) == L"Split");
    CHECK(std::wstring_view(musicCardModeKey(MusicCardMode::LyricsOnly)) == L"LyricsOnly");
    CHECK(std::wstring_view(musicCardModeKey(MusicCardMode::PlayerOnly)) == L"PlayerOnly");

    CHECK(MusicLayout::expandedWidthFor(MusicCardMode::Split) == 560.f);
    CHECK(MusicLayout::expandedHeightFor(MusicCardMode::Split) == 192.f);
    CHECK(MusicLayout::expandedWidthFor(MusicCardMode::LyricsOnly) == 464.f);
    CHECK(MusicLayout::expandedHeightFor(MusicCardMode::LyricsOnly) == 192.f);
    CHECK(MusicLayout::expandedWidthFor(MusicCardMode::PlayerOnly) == 356.f);
    CHECK(MusicLayout::expandedHeightFor(MusicCardMode::PlayerOnly) == 184.f);
    ++g_passed;
}

void testThreeModeGeometryAndHitTesting() {
    using namespace island;
    const float scales[] = {1.0f, 1.25f, 1.5f, 2.0f};
    for (float scale : scales) {
        // 1) Split 模式（560x192）
        {
            const float w = MusicLayout::expandedWidthFor(MusicCardMode::Split);
            const float h = MusicLayout::expandedHeightFor(MusicCardMode::Split);
            MusicLayout lay(w, scale, MusicCardMode::Split);
            CHECK(lay.dualPane);
            CHECK(lay.hasModeBar);
            CHECK(lay.hasButtons);
            CHECK(lay.hasRail);
            CHECK(lay.hasSessionTarget);
            CHECK(lay.hasLyrics);
            CHECK(lay.buttonCount == 5u);
            CHECK(std::abs(lay.splitX - w * 0.5f) <= 1.0f);

            const Box modeBox = MusicLayout::modeSwitchBox(w);
            CHECK(lay.hit(modeBox.left + modeBox.width * 0.5f, modeBox.top + modeBox.height * 0.5f) == Control::musicModeSwitch);
            const Box sessBox = MusicLayout::sessionHitBox(w, MusicCardMode::Split);
            CHECK(sessBox.width >= 24.f && sessBox.height >= 24.f);
            CHECK(lay.hit(sessBox.left + sessBox.width * 0.5f, sessBox.top + sessBox.height * 0.5f) == Control::sessionSwitch);
            CHECK(lay.hit(lay.railLeft + lay.railWidth * 0.5f, lay.railY) == Control::seek);

            for (size_t i = 0; i < lay.buttonCount; ++i) {
                CHECK(lay.hit(lay.buttons[i].center, lay.row) == lay.buttons[i].control);
                if (i + 1 < lay.buttonCount) {
                    const float rightEdge = lay.buttons[i].center + lay.buttons[i].size * 0.5f;
                    const float nextLeft = lay.buttons[i + 1].center - lay.buttons[i + 1].size * 0.5f;
                    CHECK(rightEdge <= nextLeft + 0.5f);
                }
            }
            const Box lyr = MusicLayout::lyricBox(w, MusicCardMode::Split);
            CHECK(lyr.left > lay.splitX && lyr.left + lyr.width <= w && lyr.top + lyr.height <= h);
        }

        // 2) LyricsOnly 模式（464x192）
        {
            const float w = MusicLayout::expandedWidthFor(MusicCardMode::LyricsOnly);
            const float h = MusicLayout::expandedHeightFor(MusicCardMode::LyricsOnly);
            MusicLayout lay(w, scale, MusicCardMode::LyricsOnly);
            CHECK(!lay.dualPane);
            CHECK(lay.hasModeBar);
            CHECK(lay.hasButtons);
            CHECK(!lay.hasRail);
            CHECK(!lay.hasSessionTarget);
            CHECK(lay.hasLyrics);
            CHECK(lay.buttonCount == 3u);
            CHECK(lay.buttons[0].control == Control::previous);
            CHECK(lay.buttons[1].control == Control::play);
            CHECK(lay.buttons[2].control == Control::next);

            const Box modeBox = MusicLayout::modeSwitchBox(w);
            CHECK(lay.hit(modeBox.left + modeBox.width * 0.5f, modeBox.top + modeBox.height * 0.5f) == Control::musicModeSwitch);
            const Box sessBox = MusicLayout::sessionHitBox(w, MusicCardMode::LyricsOnly);
            CHECK(lay.hit(sessBox.left + sessBox.width * 0.5f, sessBox.top + sessBox.height * 0.5f) != Control::sessionSwitch);
            for (size_t i = 0; i < lay.buttonCount; ++i) {
                CHECK(lay.hit(lay.buttons[i].center, lay.row) == lay.buttons[i].control);
            }
            const Box lyr = MusicLayout::lyricBox(w, MusicCardMode::LyricsOnly);
            CHECK(lyr.left >= 16.f && lyr.width >= 300.f && lyr.left + lyr.width <= w && lyr.top + lyr.height <= h);
        }

        // 3) PlayerOnly 模式（356x184）
        {
            const float w = MusicLayout::expandedWidthFor(MusicCardMode::PlayerOnly);
            MusicLayout lay(w, scale, MusicCardMode::PlayerOnly);
            CHECK(!lay.dualPane);
            CHECK(lay.hasModeBar);
            CHECK(lay.hasButtons);
            CHECK(lay.hasRail);
            CHECK(lay.hasSessionTarget);
            CHECK(!lay.hasLyrics);
            CHECK(lay.buttonCount == 5u);

            const Box modeBox = MusicLayout::modeSwitchBox(w);
            CHECK(lay.hit(modeBox.left + modeBox.width * 0.5f, modeBox.top + modeBox.height * 0.5f) == Control::musicModeSwitch);
            const Box sessBox = MusicLayout::sessionHitBox(w, MusicCardMode::PlayerOnly);
            CHECK(lay.hit(sessBox.left + sessBox.width * 0.5f, sessBox.top + sessBox.height * 0.5f) == Control::sessionSwitch);
            CHECK(lay.hit(lay.railLeft + lay.railWidth * 0.5f, lay.railY) == Control::seek);
            for (size_t i = 0; i < lay.buttonCount; ++i) {
                CHECK(lay.hit(lay.buttons[i].center, lay.row) == lay.buttons[i].control);
            }
        }

        // 4) 窄卡兜底模式（width < 480，不显示模式切换栏，WCAG 最小 24x24 命中区仍成立）
        {
            const float w = 404.f;
            MusicLayout lay(w, scale, MusicCardMode::Split);
            CHECK(!lay.dualPane);
            CHECK(!lay.hasModeBar);
            CHECK(!lay.hasLyrics);
            CHECK(lay.buttonCount == 5u);
            const Box sessBox = MusicLayout::sessionHitBox(w, MusicCardMode::Split);
            CHECK(sessBox.width >= 24.f && sessBox.height >= 24.f);
            CHECK(lay.hit(sessBox.left + sessBox.width * 0.5f, sessBox.top + sessBox.height * 0.5f) == Control::sessionSwitch);
            const Box modeBox = MusicLayout::modeSwitchBox(w);
            CHECK(lay.hit(modeBox.left + modeBox.width * 0.5f, modeBox.top + modeBox.height * 0.5f) != Control::musicModeSwitch);
        }
    }
    ++g_passed;
}

} // namespace

int main() {
    testMusicCardModeCycleAndParsing();
    testThreeModeGeometryAndHitTesting();
    std::printf("music_mode_layout_test: %d/%d groups PASSED\n", g_passed, g_passed);
    return 0;
}
