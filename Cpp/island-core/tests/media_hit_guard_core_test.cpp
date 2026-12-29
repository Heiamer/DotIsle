#include "media_hit_guard_core.h"

#include <cstdio>

namespace mg = island::media_guard;
using island::Control;

namespace {

int gChecks = 0;
int gFailures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    ++gChecks;
    if (!cond) {
        ++gFailures;
        std::fprintf(stderr, "[FAIL] media_hit_guard_core_test.cpp:%d: %s\n", line, expr);
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testNeteaseSourceMatching() {
    CHECK(mg::isNeteaseMediaSource(L"cloudmusic.exe"));
    CHECK(mg::isNeteaseMediaSource(L"CloudMusic"));
    CHECK(mg::isNeteaseMediaSource(L"NetEase.CloudMusic"));
    CHECK(!mg::isNeteaseMediaSource(L"Spotify.exe"));
    CHECK(!mg::isNeteaseMediaSource(L"QQMusic.exe"));
    CHECK(!mg::isNeteaseMediaSource(L""));
}

void testLiveMediaHitGuardFiltering() {
    // 1. Live 模式无活跃曲目（live == nullptr 或 key 为空）：阻断全部媒体按钮，透传非媒体控件
    {
        mg::LiveMediaGuardContext noTrack{};
        noTrack.isMusicCard = true;
        noTrack.hasLiveMediaController = true;
        noTrack.hasLiveTrack = false;
        noTrack.liveTrackKeyEmpty = true;
        CHECK(mg::filterLiveMediaControlHit(Control::like, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::previous, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::next, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::play, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::seek, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::audio, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::sessionSwitch, noTrack) == Control::none);
        // 非媒体控件保留透传
        CHECK(mg::filterLiveMediaControlHit(Control::surface, noTrack) == Control::surface);
        CHECK(mg::filterLiveMediaControlHit(Control::cycle, noTrack) == Control::cycle);
        CHECK(mg::filterLiveMediaControlHit(Control::settings, noTrack) == Control::settings);
        CHECK(mg::filterLiveMediaControlHit(Control::translation, noTrack) == Control::translation);

        // live 非空但 key 为空：同样严格阻断
        noTrack.hasLiveTrack = true;
        noTrack.liveTrackKeyEmpty = true;
        CHECK(mg::filterLiveMediaControlHit(Control::play, noTrack) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::like, noTrack) == Control::none);
    }

    // 2. Live 网易云活跃曲目：允许 like / transport，seek 兼容 canSeek || duration > 0
    {
        mg::LiveMediaGuardContext netease{};
        netease.isMusicCard = true;
        netease.hasLiveMediaController = true;
        netease.hasLiveTrack = true;
        netease.liveTrackKeyEmpty = false;
        netease.liveSource = L"cloudmusic.exe";
        netease.liveCanSeek = false;
        netease.durationSec = 215.f;
        CHECK(mg::filterLiveMediaControlHit(Control::like, netease) == Control::like);
        CHECK(mg::filterLiveMediaControlHit(Control::previous, netease) == Control::previous);
        CHECK(mg::filterLiveMediaControlHit(Control::next, netease) == Control::next);
        CHECK(mg::filterLiveMediaControlHit(Control::play, netease) == Control::play);
        CHECK(mg::filterLiveMediaControlHit(Control::seek, netease) == Control::seek);

        // !canSeek 且 duration <= 0 -> 阻断 seek
        netease.durationSec = 0.f;
        CHECK(mg::filterLiveMediaControlHit(Control::seek, netease) == Control::none);

        // canSeek == true 即使 duration == 0 也允许 seek
        netease.liveCanSeek = true;
        CHECK(mg::filterLiveMediaControlHit(Control::seek, netease) == Control::seek);
    }

    // 3. Live 非网易云活跃曲目（如 Spotify）：阻断 like，允许 transport
    {
        mg::LiveMediaGuardContext spotify{};
        spotify.isMusicCard = true;
        spotify.hasLiveMediaController = true;
        spotify.hasLiveTrack = true;
        spotify.liveTrackKeyEmpty = false;
        spotify.liveSource = L"Spotify.exe";
        spotify.liveCanSeek = true;
        spotify.durationSec = 180.f;
        CHECK(mg::filterLiveMediaControlHit(Control::like, spotify) == Control::none);
        CHECK(mg::filterLiveMediaControlHit(Control::play, spotify) == Control::play);
        CHECK(mg::filterLiveMediaControlHit(Control::next, spotify) == Control::next);
        CHECK(mg::filterLiveMediaControlHit(Control::seek, spotify) == Control::seek);
    }

    // 4. 演示模式（hasLiveMediaController == false）：不阻断任何媒体按钮
    {
        mg::LiveMediaGuardContext demo{};
        demo.isMusicCard = true;
        demo.hasLiveMediaController = false;
        demo.hasLiveTrack = false;
        CHECK(mg::filterLiveMediaControlHit(Control::like, demo) == Control::like);
        CHECK(mg::filterLiveMediaControlHit(Control::play, demo) == Control::play);
        CHECK(mg::filterLiveMediaControlHit(Control::seek, demo) == Control::seek);
    }
}

void testMediaReleaseActionResolution() {
    // 1. Live 网易云点击红心 -> SendFavoriteTrack（绝不误落入 DemoActionLike）
    {
        mg::LiveMediaGuardContext netease{};
        netease.isMusicCard = true;
        netease.hasLiveMediaController = true;
        netease.hasLiveTrack = true;
        netease.liveTrackKeyEmpty = false;
        netease.liveSource = L"CloudMusic.exe";
        netease.liveCanSeek = false;
        netease.durationSec = 200.f;
        CHECK(mg::resolveMediaReleaseAction(Control::like, Control::like, netease) == mg::MediaReleaseAction::SendFavoriteTrack);
        CHECK(mg::resolveMediaReleaseAction(Control::play, Control::play, netease) == mg::MediaReleaseAction::EnqueueTransport);
        CHECK(mg::resolveMediaReleaseAction(Control::previous, Control::previous, netease) == mg::MediaReleaseAction::EnqueueTransport);
        CHECK(mg::resolveMediaReleaseAction(Control::next, Control::next, netease) == mg::MediaReleaseAction::EnqueueTransport);
        // 拖动进度条松手即使光标移出进度条（hit != seek），仍应提交 EnqueueSeek
        CHECK(mg::resolveMediaReleaseAction(Control::seek, Control::surface, netease) == mg::MediaReleaseAction::EnqueueSeek);
        // 非 seek 按钮按下与松手不一致 -> None
        CHECK(mg::resolveMediaReleaseAction(Control::like, Control::surface, netease) == mg::MediaReleaseAction::None);
    }

    // 2. Live 非网易云点击红心 -> None（绝不落入 DemoActionLike）
    {
        mg::LiveMediaGuardContext spotify{};
        spotify.isMusicCard = true;
        spotify.hasLiveMediaController = true;
        spotify.hasLiveTrack = true;
        spotify.liveTrackKeyEmpty = false;
        spotify.liveSource = L"Spotify.exe";
        CHECK(mg::resolveMediaReleaseAction(Control::like, Control::like, spotify) == mg::MediaReleaseAction::None);
    }

    // 3. 按下与松手之间曲目消失（hasLiveTrack 变为 false）：所有媒体动作安全返回 None，杜绝空指针解引用
    {
        mg::LiveMediaGuardContext vanished{};
        vanished.isMusicCard = true;
        vanished.hasLiveMediaController = true;
        vanished.hasLiveTrack = false;
        vanished.liveTrackKeyEmpty = true;
        vanished.liveSource = L"cloudmusic.exe";
        vanished.durationSec = 200.f;
        CHECK(mg::resolveMediaReleaseAction(Control::seek, Control::seek, vanished) == mg::MediaReleaseAction::None);
        CHECK(mg::resolveMediaReleaseAction(Control::like, Control::like, vanished) == mg::MediaReleaseAction::None);
        CHECK(mg::resolveMediaReleaseAction(Control::play, Control::play, vanished) == mg::MediaReleaseAction::None);
    }

    // 4. 演示模式完整回退
    {
        mg::LiveMediaGuardContext demo{};
        demo.isMusicCard = true;
        demo.hasLiveMediaController = false;
        CHECK(mg::resolveMediaReleaseAction(Control::like, Control::like, demo) == mg::MediaReleaseAction::DemoActionLike);
        CHECK(mg::resolveMediaReleaseAction(Control::previous, Control::previous, demo) == mg::MediaReleaseAction::DemoActionTrackSwitch);
        CHECK(mg::resolveMediaReleaseAction(Control::next, Control::next, demo) == mg::MediaReleaseAction::DemoActionTrackSwitch);
        CHECK(mg::resolveMediaReleaseAction(Control::play, Control::play, demo) == mg::MediaReleaseAction::DemoActionPlayToggle);
        CHECK(mg::resolveMediaReleaseAction(Control::seek, Control::none, demo) == mg::MediaReleaseAction::None);
        CHECK(mg::resolveMediaReleaseAction(Control::settings, Control::settings, demo) == mg::MediaReleaseAction::None);
    }
}

} // namespace

int main() {
    testNeteaseSourceMatching();
    testLiveMediaHitGuardFiltering();
    testMediaReleaseActionResolution();

    if (gFailures != 0) {
        std::fprintf(stderr, "media_hit_guard_core_test: %d/%d checks FAILED\n", gFailures, gChecks);
        return 1;
    }
    std::printf("media_hit_guard_core_test: all %d checks passed\n", gChecks);
    return 0;
}
