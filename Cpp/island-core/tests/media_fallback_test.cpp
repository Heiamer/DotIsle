#include "media_fallback.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void check(bool cond, const char* expr, int line) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __LINE__)

void testPermanentAndTransientGsmtcErrors() {
    // 1. 4 个永久性 COM/WinRT 缺失错误码均立即切入降级通道并按 30s 低频重探
    const int32_t permanentCodes[] = {
        island::kHrRegdbClassNotReg,
        island::kHrClassNotAvailable,
        island::kHrCoClassString,
        island::kHrNoInterface,
    };
    for (int32_t code : permanentCodes) {
        CHECK(island::GsmtcFallbackTracker::isPermanentError(code));
        island::GsmtcFallbackTracker tracker(3, 30000);
        CHECK(tracker.gsmtcAvailable());
        CHECK(!tracker.fallbackActive());
        CHECK(tracker.shouldProbeGsmtc(1000));

        tracker.onFailure(code, 1000);
        CHECK(!tracker.gsmtcAvailable());
        CHECK(tracker.fallbackActive());
        CHECK(tracker.permanentFailure());
        CHECK(tracker.consecutiveFailures() == 1);
        CHECK(tracker.lastError() == code);
        CHECK(!tracker.shouldProbeGsmtc(1000));
        CHECK(!tracker.shouldProbeGsmtc(30999));
        CHECK(tracker.shouldProbeGsmtc(31000));

        // 30s 重探失败后推迟到下一个 30s
        tracker.onFailure(code, 31000);
        CHECK(tracker.fallbackActive());
        CHECK(!tracker.shouldProbeGsmtc(60999));
        CHECK(tracker.shouldProbeGsmtc(61000));

        // 重探成功后自动恢复 GSMTC
        tracker.onSuccess();
        CHECK(tracker.gsmtcAvailable());
        CHECK(!tracker.fallbackActive());
        CHECK(!tracker.permanentFailure());
        CHECK(tracker.consecutiveFailures() == 0);
        CHECK(tracker.shouldProbeGsmtc(61001));
    }

    // 2. 瞬态错误需连续达到阈值（3 次）再切入降级
    const int32_t hrTimeout = static_cast<int32_t>(0x800705B4u);
    CHECK(!island::GsmtcFallbackTracker::isPermanentError(hrTimeout));
    island::GsmtcFallbackTracker transient(3, 30000);
    transient.onFailure(hrTimeout, 100);
    CHECK(transient.gsmtcAvailable());
    CHECK(!transient.fallbackActive());
    CHECK(transient.consecutiveFailures() == 1);

    transient.onFailure(hrTimeout, 200);
    CHECK(transient.gsmtcAvailable());
    CHECK(!transient.fallbackActive());
    CHECK(transient.consecutiveFailures() == 2);

    // 达到阈值前若成功则清零
    transient.onSuccess();
    CHECK(transient.consecutiveFailures() == 0);

    transient.onFailure(hrTimeout, 300);
    transient.onFailure(hrTimeout, 400);
    transient.onFailure(hrTimeout, 500);
    CHECK(!transient.gsmtcAvailable());
    CHECK(transient.fallbackActive());
    CHECK(!transient.permanentFailure());
    CHECK(!transient.shouldProbeGsmtc(30499));
    CHECK(transient.shouldProbeGsmtc(30500));
}

void testCapabilitiesExclusiveAdaptersIndependence() {
    // 默认策略（不依赖 GSMTC 可用）
    island::MediaPolicy allPolicy;
    allPolicy.selectedOnly = false;
    allPolicy.ignored = {L"Browser"};
    CHECK(island::hasExclusiveFallbackAdapters(&allPolicy));
    CHECK(island::hasExclusiveFallbackAdapters(nullptr));

    // Selected 模式含网易云
    island::MediaPolicy selectedNetease;
    selectedNetease.selectedOnly = true;
    selectedNetease.selected = {L"Netease"};
    CHECK(island::hasExclusiveFallbackAdapters(&selectedNetease));

    // Selected 模式仅含 Browser 或空列表 -> 无桌面降级适配器
    island::MediaPolicy selectedEmpty;
    selectedEmpty.selectedOnly = true;
    selectedEmpty.selected = {L"Browser"};
    CHECK(!island::hasExclusiveFallbackAdapters(&selectedEmpty));

    // Pinned 限定为非桌面降级测试源 -> false；限定为网易云 -> true
    CHECK(!island::hasExclusiveFallbackAdapters(&allPolicy, L"island_media_fixture"));
    CHECK(island::hasExclusiveFallbackAdapters(&allPolicy, L"cloudmusic.exe"));
}

void testSixteenPlusDesktopPlayerWindowTitles() {
    struct Case {
        const wchar_t* exe;
        island::DesktopPlayerKind kind;
        const wchar_t* rawTitle;
        const wchar_t* expectedTitle;
        const wchar_t* expectedArtist;
    };
    const std::vector<Case> cases = {
        {L"C:\\Program Files\\Netease\\CloudMusic\\cloudmusic.exe", island::DesktopPlayerKind::netease, L"夜曲 - 周杰伦", L"夜曲", L"周杰伦"},
        {L"QQMusic.exe", island::DesktopPlayerKind::qqmusic, L"晴天 - 周杰伦 - QQ音乐", L"晴天", L"周杰伦"},
        {L"KuGou.exe", island::DesktopPlayerKind::kugou, L"陈奕迅 - 十年 - 酷狗音乐", L"十年", L"陈奕迅"},
        {L"kwmusic.exe", island::DesktopPlayerKind::kuwo, L"林俊杰 - 江南 - 酷我音乐", L"江南", L"林俊杰"},
        {L"SodaMusic.exe", island::DesktopPlayerKind::sodamusic, L"起风了 - 买辣椒也用券 - 汽水音乐", L"起风了", L"买辣椒也用券"},
        {L"MiguMusic.exe", island::DesktopPlayerKind::migu, L"稻香 - 周杰伦 - 咪咕音乐", L"稻香", L"周杰伦"},
        {L"Spotify.exe", island::DesktopPlayerKind::spotify, L"Daft Punk - Instant Crush", L"Instant Crush", L"Daft Punk"},
        {L"AppleMusic.exe", island::DesktopPlayerKind::applemusic, L"Afterglow - DotIsle - Apple Music", L"Afterglow", L"DotIsle"},
        {L"YouTubeMusic.exe", island::DesktopPlayerKind::youtubemusic, L"Nightfall - Composer - YouTube Music", L"Nightfall", L"Composer"},
        {L"PotPlayerMini64.exe", island::DesktopPlayerKind::potplayer, L"坂本龙一 - Merry Christmas Mr. Lawrence.flac - PotPlayer", L"Merry Christmas Mr. Lawrence", L"坂本龙一"},
        {L"foobar2000.exe", island::DesktopPlayerKind::foobar2000, L"[Fantasy #01] 周杰伦 - 爱在西元前 [foobar2000]", L"爱在西元前", L"周杰伦"},
        {L"MusicBee.exe", island::DesktopPlayerKind::musicbee, L"Radiohead - Creep - MusicBee", L"Creep", L"Radiohead"},
        {L"AIMP.exe", island::DesktopPlayerKind::aimp, L"Coldplay - Yellow - AIMP", L"Yellow", L"Coldplay"},
        {L"SaltPlayer.exe", island::DesktopPlayerKind::saltplayer, L"青花瓷 - 周杰伦 - Salt Player", L"青花瓷", L"周杰伦"},
        {L"lx-music-desktop.exe", island::DesktopPlayerKind::lxmusic, L"富士山下 - 陈奕迅 - 洛雪音乐", L"富士山下", L"陈奕迅"},
        {L"MusicFree.exe", island::DesktopPlayerKind::musicfree, L"红豆 - 王菲 - MusicFree", L"红豆", L"王菲"},
        {L"YesPlayMusic.exe", island::DesktopPlayerKind::yesplaymusic, L"平凡之路 - 朴树 - YesPlayMusic", L"平凡之路", L"朴树"},
        {L"Cider.exe", island::DesktopPlayerKind::cider, L"Blinding Lights - The Weeknd - Cider", L"Blinding Lights", L"The Weeknd"},
    };

    for (const auto& c : cases) {
        auto matched = island::matchDesktopPlayer(c.exe);
        CHECK(matched.has_value());
        if (!matched) continue;
        CHECK(matched->kind == c.kind);
        auto parsed = island::parseDesktopWindowTitle(matched->kind, c.rawTitle);
        CHECK(parsed.has_value());
        if (!parsed) continue;
        CHECK(parsed->title == c.expectedTitle);
        CHECK(parsed->artist == c.expectedArtist);
    }

    // 未知程序不被误识别
    CHECK(!island::matchDesktopPlayer(L"notepad.exe").has_value());
    CHECK(!island::matchDesktopPlayer(L"chrome.exe").has_value());
}

void testIdleWindowTitleFiltering() {
    const wchar_t* idleTitles[] = {
        L"",
        L"   ",
        L"网易云音乐",
        L"Spotify",
        L"Spotify Free",
        L"Spotify Premium",
        L"Advertisement",
        L"桌面歌词",
        L"迷你模式",
        L"网易云音乐 - 迷你模式",
        L"QQ音乐",
        L"酷狗音乐",
        L"酷我音乐",
        L"foobar2000",
        L"foobar2000 v2.1.5",
        L"MusicBee",
        L"AIMP",
        L"PotPlayer",
        L"登录网易云音乐",
        L"设置",
        L"Desktop Lyrics",
        L"Mini Player",
    };
    for (const wchar_t* t : idleTitles) {
        CHECK(island::isIdleWindowTitle(t));
        CHECK(!island::parseDesktopWindowTitle(island::DesktopPlayerKind::netease, t).has_value());
        CHECK(!island::parseDesktopWindowTitle(island::DesktopPlayerKind::spotify, t).has_value());
        CHECK(!island::parseDesktopWindowTitle(island::DesktopPlayerKind::foobar2000, t).has_value());
    }
}

void testTrustedNeteaseCoverUrlValidation() {
    CHECK(island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net/abc123/456.jpg?param=200y200"));
    CHECK(island::isTrustedNeteaseCoverUrl(L"http://p2.music.126.net/cover.png"));
    CHECK(island::isTrustedNeteaseCoverUrl(L"https://music.126.net/img.jpg"));
    CHECK(island::isTrustedNeteaseCoverUrl(L"https://P3.MUSIC.126.NET:443/a.jpg"));

    // 拒绝伪造域名、非 http(s) 协议、用户信息注入与控制字符
    CHECK(!island::isTrustedNeteaseCoverUrl(L""));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"https://music.126.net.evil.com/a.jpg"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"https://evilmusic.126.net/a.jpg"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"https://music.126.net@evil.com/a.jpg"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"https://127.0.0.1/a.jpg"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"file:///C:/Windows/win.ini"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"javascript:alert(1)"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net/a\\b.jpg"));
    CHECK(!island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net/a b.jpg"));
}

void testNeteaseCdpPayloadParsing() {
    // 1. 完整有效负载（含受信任封面与时间轴）
    const std::string validJson = R"JSON({
        "songId": "186016",
        "title": "晴天",
        "artist": "周杰伦",
        "album": "叶惠美",
        "coverUrl": "https://p2.music.126.net/cover123.jpg",
        "position": 42.5,
        "duration": 269.0,
        "hasTimeline": true,
        "playing": true,
        "controlReady": true
    })JSON";
    auto parsed = island::parseNeteaseCdpTimelineJson(validJson, 9999);
    CHECK(parsed.has_value());
    if (parsed) {
        CHECK(parsed->songId == L"186016");
        CHECK(parsed->title == L"晴天");
        CHECK(parsed->artist == L"周杰伦");
        CHECK(parsed->album == L"叶惠美");
        CHECK(parsed->coverUrl == L"https://p2.music.126.net/cover123.jpg");
        CHECK(parsed->hasTimeline);
        CHECK(std::abs(parsed->position - 42.5) < 1e-6);
        CHECK(std::abs(parsed->duration - 269.0) < 1e-6);
        CHECK(parsed->playing);
        CHECK(parsed->controlReady);
        CHECK(parsed->capturedMs == 9999);
    }

    // 2. 无滑块时间轴但曲目与播放状态真实存在，且非受信任封面被剥离
    const std::string noTimelineUntrustedCover = R"JSON({
        "songId": "20001",
        "title": "夜曲",
        "artist": "周杰伦",
        "album": "十一月的萧邦",
        "coverUrl": "https://evil.example.com/fake.jpg",
        "position": 0,
        "duration": 0,
        "hasTimeline": false,
        "playing": false,
        "controlReady": false
    })JSON";
    auto parsedNoTl = island::parseNeteaseCdpTimelineJson(noTimelineUntrustedCover, 1234);
    CHECK(parsedNoTl.has_value());
    if (parsedNoTl) {
        CHECK(parsedNoTl->songId == L"20001");
        CHECK(parsedNoTl->title == L"夜曲");
        CHECK(parsedNoTl->coverUrl.empty());
        CHECK(!parsedNoTl->hasTimeline);
        CHECK(parsedNoTl->position == 0.0);
        CHECK(parsedNoTl->duration == 0.0);
        CHECK(!parsedNoTl->playing);
        CHECK(!parsedNoTl->controlReady);
    }

    // 3. 边界值与非法负载拒绝
    CHECK(!island::parseNeteaseCdpTimelineJson(R"({"songId":"abc","title":"x","playing":true})", 1).has_value());
    CHECK(!island::parseNeteaseCdpTimelineJson(R"({"songId":"123","title":"","playing":true})", 1).has_value());
    CHECK(!island::parseNeteaseCdpTimelineJson(R"({"songId":"123","title":"Song"})", 1).has_value()); // 缺 playing
    CHECK(!island::parseNeteaseCdpTimelineJson("{bad json", 1).has_value());

    // 超界 duration（>86400）自动降级为 hasTimeline=false 而非透传非法值
    const std::string badDuration = R"({"songId":"123","title":"Song","position":10,"duration":999999,"hasTimeline":true,"playing":true})";
    auto parsedBadDur = island::parseNeteaseCdpTimelineJson(badDuration, 1);
    CHECK(parsedBadDur.has_value());
    if (parsedBadDur) {
        CHECK(!parsedBadDur->hasTimeline);
        CHECK(parsedBadDur->duration == 0.0);
        CHECK(parsedBadDur->position == 0.0);
    }
}

void testZeroFabricationPlaybackArbitration() {
    // 1. 窗口标题降级 + 无 WASAPI 音频活跃 -> 绝不伪造 playing=true、绝不伪造时间轴与 canSeek
    auto silentWin = island::resolveFallbackPlayback({
        .channel = island::FallbackChannel::windowTitle,
        .reportedPlaying = true, // 即使传入 true 也不应采信
        .wasapiAudioActive = false,
        .hasRealTimeline = false,
        .position = 15.0,
        .duration = 200.0,
        .cdpControlReady = true,
        .neteaseUiaAvailable = true,
    });
    CHECK(!silentWin.playing);
    CHECK(!silentWin.hasTimeline);
    CHECK(silentWin.position == 0.0);
    CHECK(silentWin.duration == 0.0);
    CHECK(!silentWin.canSeek);

    // 2. 窗口标题降级 + 有 WASAPI 音频活跃但无真实时间轴 -> playing=true，但 position/duration=0 且 canSeek=false
    auto activeWin = island::resolveFallbackPlayback({
        .channel = island::FallbackChannel::windowTitle,
        .reportedPlaying = false,
        .wasapiAudioActive = true,
        .hasRealTimeline = false,
        .position = 0.0,
        .duration = 0.0,
        .cdpControlReady = false,
        .neteaseUiaAvailable = false,
    });
    CHECK(activeWin.playing);
    CHECK(!activeWin.hasTimeline);
    CHECK(activeWin.position == 0.0);
    CHECK(activeWin.duration == 0.0);
    CHECK(!activeWin.canSeek);

    // 3. 网易云 CDP：仅 controlReady && hasRealTimeline 时 canSeek=true
    auto cdpReady = island::resolveFallbackPlayback({
        .channel = island::FallbackChannel::neteaseCdp,
        .reportedPlaying = true,
        .wasapiAudioActive = false,
        .hasRealTimeline = true,
        .position = 30.0,
        .duration = 180.0,
        .cdpControlReady = true,
        .neteaseUiaAvailable = false,
    });
    CHECK(cdpReady.playing);
    CHECK(cdpReady.hasTimeline);
    CHECK(cdpReady.canSeek);

    auto cdpNotReady = island::resolveFallbackPlayback({
        .channel = island::FallbackChannel::neteaseCdp,
        .reportedPlaying = false,
        .wasapiAudioActive = false,
        .hasRealTimeline = true,
        .position = 30.0,
        .duration = 180.0,
        .cdpControlReady = false,
        .neteaseUiaAvailable = false,
    });
    CHECK(!cdpNotReady.playing);
    CHECK(cdpNotReady.hasTimeline);
    CHECK(!cdpNotReady.canSeek);

    // 4. 网易云原生只读内存 + UIA 滑块可用 -> canSeek=true；QQ 本地管道 -> canSeek=false
    auto nativeOk = island::resolveFallbackPlayback({
        .channel = island::FallbackChannel::neteaseNative,
        .reportedPlaying = true,
        .wasapiAudioActive = false,
        .hasRealTimeline = true,
        .position = 12.0,
        .duration = 210.0,
        .cdpControlReady = false,
        .neteaseUiaAvailable = true,
    });
    CHECK(nativeOk.playing);
    CHECK(nativeOk.canSeek);

    auto qqPipe = island::resolveFallbackPlayback({
        .channel = island::FallbackChannel::qqTransport,
        .reportedPlaying = true,
        .wasapiAudioActive = false,
        .hasRealTimeline = true,
        .position = 45.0,
        .duration = 220.0,
        .cdpControlReady = false,
        .neteaseUiaAvailable = false,
    });
    CHECK(qqPipe.playing);
    CHECK(qqPipe.hasTimeline);
    CHECK(!qqPipe.canSeek);
}

} // namespace

int main() {
    testPermanentAndTransientGsmtcErrors();
    testCapabilitiesExclusiveAdaptersIndependence();
    testSixteenPlusDesktopPlayerWindowTitles();
    testIdleWindowTitleFiltering();
    testTrustedNeteaseCoverUrlValidation();
    testNeteaseCdpPayloadParsing();
    testZeroFabricationPlaybackArbitration();

    std::printf("media_fallback_test: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
