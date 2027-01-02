#include "media_fallback.h"
#include "media_polling.h"
#include "netease_mem_sig.h"
#include "kugou_mem_layout.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_set>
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

    // 校验网易云封面 HTTP -> HTTPS 自动安全升级与明文/非标端口拒绝
    auto upgradedDefault = island::normalizeTrustedNeteaseCoverUrl(L"http://p2.music.126.net/cover.png?param=200y200");
    CHECK(upgradedDefault.has_value());
    if (upgradedDefault) {
        CHECK(*upgradedDefault == L"https://p2.music.126.net/cover.png?param=200y200");
    }
    auto upgradedPort80 = island::normalizeTrustedNeteaseCoverUrl(L"HTTP://p1.music.126.net:80/a.jpg");
    CHECK(upgradedPort80.has_value());
    if (upgradedPort80) {
        CHECK(*upgradedPort80 == L"https://p1.music.126.net/a.jpg");
    }
    auto alreadyHttps = island::normalizeTrustedNeteaseCoverUrl(L"https://P3.MUSIC.126.NET:443/a.jpg");
    CHECK(alreadyHttps.has_value());
    if (alreadyHttps) {
        CHECK(*alreadyHttps == L"https://P3.MUSIC.126.NET:443/a.jpg");
    }
    CHECK(!island::normalizeTrustedNeteaseCoverUrl(L"http://p2.music.126.net:8080/a.jpg").has_value());
    CHECK(!island::normalizeTrustedNeteaseCoverUrl(L"https://p2.music.126.net:8443/a.jpg").has_value());
    CHECK(!island::normalizeTrustedNeteaseCoverUrl(L"http://evil.example.com/a.jpg").has_value());
    CHECK(!island::normalizeTrustedNeteaseCoverUrl(L"file:///C:/Windows/win.ini").has_value());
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

void testMediaPollAdaptiveBackoffAndReset() {
    using namespace island::media_polling;
    MediaPollScheduler sched;

    // 1. 活跃播放恒定保持 90ms，不退避
    CHECK(sched.nextDelayMs({.playing = true, .hasActiveTrack = true}) == 90);
    CHECK(sched.mode() == PollMode::ActivePlaying);
    CHECK(sched.backoffStep() == 0);
    CHECK(sched.nextDelayMs({.playing = true, .hasActiveTrack = true}) == 90);

    // 2. 暂停后指数退避并封顶于 4000ms（GSMTC 模式）
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 600);
    CHECK(sched.mode() == PollMode::Paused);
    CHECK(sched.backoffStep() == 0);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 1200);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 2400);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 4000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 4000);

    // 3. 暂停态切歌立即重置退避步阶至基础间隔 600ms
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .trackChanged = true}) == 600);
    CHECK(sched.backoffStep() == 0);

    // 4. 退避至 2400ms 后收到外部事件唤醒，立即重置至 600ms
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 1200);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true}) == 2400);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .eventWoken = true}) == 600);
    CHECK(sched.backoffStep() == 0);

    // 5. 恢复播放立即切回 90ms；Seek 成功立即返回 0ms
    CHECK(sched.nextDelayMs({.playing = true, .hasActiveTrack = true}) == 90);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .seekSucceeded = true}) == 0);
    CHECK(sched.backoffStep() == 0);

    // 6. 无活跃播放器（GSMTC 空闲）指数退避封顶于 5000ms
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false}) == 600);
    CHECK(sched.mode() == PollMode::IdleNoPlayer);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false}) == 1200);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false}) == 2400);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false}) == 4800);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false}) == 5000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false}) == 5000);

    // 7. 切入桌面降级模式时重置退避并遵循降级上界（暂停 3000ms / 空闲 4000ms）
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false, .fallbackMode = true}) == 500);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false, .fallbackMode = true}) == 1000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false, .fallbackMode = true}) == 2000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false, .fallbackMode = true}) == 4000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = false, .fallbackMode = true}) == 4000);

    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .fallbackMode = true}) == 500);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .fallbackMode = true}) == 1000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .fallbackMode = true}) == 2000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .fallbackMode = true}) == 3000);
    CHECK(sched.nextDelayMs({.playing = false, .hasActiveTrack = true, .fallbackMode = true}) == 3000);
}

void testNeteaseNativeAndCdpProbeBackoff() {
    using namespace island::media_polling;

    // 1. NeteaseNative 进程不存在门控 + 指数退避（1000 -> 2000 -> 4000 -> 8000 -> 10000）
    ProbeBackoff native({
        .activeIntervalMs = 120,
        .pausedIntervalMs = 600,
        .failBaseMs = 500,
        .failMaxMs = 5000,
        .absentBaseMs = 1000,
        .absentMaxMs = 10000,
    });
    uint64_t now = 1000;
    CHECK(native.shouldProbe(now));
    CHECK(native.record(ProbeOutcome::ProcessAbsent, now) == 1000);
    CHECK(!native.processPresent());
    CHECK(!native.shouldProbe(now + 999));
    CHECK(native.shouldProbe(now + 1000));
    CHECK(native.shouldProbe(now + 100, /*force=*/true));

    now += 1000;
    CHECK(native.record(ProbeOutcome::ProcessAbsent, now) == 2000);
    now += 2000;
    CHECK(native.record(ProbeOutcome::ProcessAbsent, now) == 4000);
    now += 4000;
    CHECK(native.record(ProbeOutcome::ProcessAbsent, now) == 8000);
    now += 8000;
    CHECK(native.record(ProbeOutcome::ProcessAbsent, now) == 10000);
    now += 10000;
    CHECK(native.record(ProbeOutcome::ProcessAbsent, now) == 10000);

    // 2. 检测到 cloudmusic.exe 进程出现时立即解除 absent 退避
    native.onProcessAppeared();
    CHECK(native.processPresent());
    CHECK(native.consecutiveFailures() == 0);
    CHECK(native.shouldProbe(now + 1));

    // 3. 进程存在但扫描失败：500 -> 1000 -> 2000 -> 4000 -> 5000
    CHECK(native.record(ProbeOutcome::FailedProcessPresent, now) == 500);
    CHECK(native.record(ProbeOutcome::FailedProcessPresent, now + 500) == 1000);
    CHECK(native.record(ProbeOutcome::FailedProcessPresent, now + 1500) == 2000);
    CHECK(native.record(ProbeOutcome::FailedProcessPresent, now + 3500) == 4000);
    CHECK(native.record(ProbeOutcome::FailedProcessPresent, now + 7500) == 5000);
    CHECK(native.record(ProbeOutcome::FailedProcessPresent, now + 12500) == 5000);

    // 4. 切歌稳定窗口与采样成功立即重置退避
    CHECK(native.record(ProbeOutcome::Settling, now + 13000) == 120);
    CHECK(native.consecutiveFailures() == 0);
    CHECK(native.record(ProbeOutcome::SuccessPlaying, now + 13120) == 120);
    CHECK(native.record(ProbeOutcome::SuccessPaused, now + 13240) == 600);

    // 5. NeteaseCdp 无监听时指数退避（2000 -> 4000 -> 8000 -> 16000 -> 30000）与 reset
    ProbeBackoff cdp({
        .activeIntervalMs = 1000,
        .pausedIntervalMs = 1500,
        .failBaseMs = 1000,
        .failMaxMs = 15000,
        .absentBaseMs = 2000,
        .absentMaxMs = 30000,
    });
    uint64_t t = 5000;
    CHECK(cdp.record(ProbeOutcome::ProcessAbsent, t) == 2000);
    CHECK(cdp.record(ProbeOutcome::ProcessAbsent, t + 2000) == 4000);
    CHECK(cdp.record(ProbeOutcome::ProcessAbsent, t + 6000) == 8000);
    CHECK(cdp.record(ProbeOutcome::ProcessAbsent, t + 14000) == 16000);
    CHECK(cdp.record(ProbeOutcome::ProcessAbsent, t + 30000) == 30000);
    CHECK(cdp.record(ProbeOutcome::ProcessAbsent, t + 60000) == 30000);
    CHECK(!cdp.shouldProbe(t + 70000));
    cdp.reset();
    CHECK(cdp.shouldProbe(t + 70000));
}

void testExpiringPidMapLongRunCleanup() {
    using namespace island::media_polling;

    ExpiringPidMap map(/*maxEntries=*/16, /*expireMs=*/5000);
    map.recordActive(101, 1000);
    CHECK(map.size() == 1);
    CHECK(map.isWithinHold(101, 2199, 1200));
    CHECK(!map.isWithinHold(101, 2200, 1200));

    // 进程销毁时立即清理，存活进程保留
    map.recordActive(102, 2000);
    std::unordered_set<uint32_t> alive = {102};
    const size_t removedDead = map.prune(2500, [&](uint32_t pid) { return alive.contains(pid); });
    CHECK(removedDead == 1);
    CHECK(map.size() == 1);
    CHECK(!map.isWithinHold(101, 2500, 5000));
    CHECK(map.isWithinHold(102, 2500, 1200));

    // 超过 expireMs（5000ms）后自动过期清理
    CHECK(map.pruneExpired(7000) == 1);
    CHECK(map.empty());

    // 时钟回拨/未来时间戳异常条目安全清理
    map.recordActive(200, 99999);
    CHECK(map.pruneExpired(10000) == 1);
    CHECK(map.empty());

    // 长时间运行 2000 个不同 PID 写入 + 周期清理：容量严格不超过 maxEntries 且退出后归零
    for (uint32_t i = 1; i <= 2000; ++i) {
        const uint64_t nowMs = 10000 + static_cast<uint64_t>(i) * 100;
        map.recordActive(i, nowMs);
        CHECK(map.size() <= map.maxEntries());
        if ((i % 20) == 0) {
            map.pruneExpired(nowMs);
        }
    }
    CHECK(map.size() <= 16);
    map.pruneExpired(10000 + 2000ULL * 100 + 6000);
    CHECK(map.empty());
}

void testAttentionGuardControllerLifecycle() {
    using namespace island::media_polling;

    AttentionGuardController ctrl;
    CHECK(!ctrl.isRunning());
    CHECK(ctrl.startCount() == 0);
    CHECK(ctrl.stopCount() == 0);

    // 幂等空 shutdown 不崩溃
    ctrl.shutdown();
    CHECK(ctrl.stopCount() == 0);

    std::mutex cvMutex;
    std::condition_variable cv;
    bool wakeStop = false;
    std::atomic<int> loopExits{0};

    auto makeLoop = [&]() {
        return [&](const std::atomic<bool>& stopFlag) {
            std::unique_lock lock(cvMutex);
            cv.wait(lock, [&] { return wakeStop || stopFlag.load(std::memory_order_acquire); });
            loopExits.fetch_add(1, std::memory_order_relaxed);
        };
    };
    auto makeStop = [&]() {
        return [&]() {
            {
                std::lock_guard lock(cvMutex);
                wakeStop = true;
            }
            cv.notify_all();
        };
    };

    // 1. 首次 arm 启动受控可 join 线程，且闪烁抑制判定准确
    ctrl.arm(0x1234, 4242, 10600, makeLoop(), makeStop());
    CHECK(ctrl.isRunning());
    CHECK(ctrl.startCount() == 1);
    CHECK(ctrl.shouldSuppressFlash(0x1234, 4242, 10000));
    CHECK(ctrl.shouldSuppressFlash(0x1234, 4242, 10600));
    CHECK(!ctrl.shouldSuppressFlash(0x1234, 4242, 10601));
    CHECK(!ctrl.shouldSuppressFlash(0x9999, 4242, 10000));
    CHECK(!ctrl.shouldSuppressFlash(0x1234, 1111, 10000));

    // 2. 重复 arm 复用现有工作线程并更新目标
    ctrl.arm(0x5678, 8888, 20600, makeLoop(), makeStop());
    CHECK(ctrl.startCount() == 1);
    CHECK(!ctrl.shouldSuppressFlash(0x1234, 4242, 10500));
    CHECK(ctrl.shouldSuppressFlash(0x5678, 8888, 20500));

    // 3. shutdown 干净回收线程并清空状态，重复 shutdown 幂等
    ctrl.shutdown();
    CHECK(!ctrl.isRunning());
    CHECK(ctrl.stopCount() == 1);
    CHECK(loopExits.load() == 1);
    CHECK(!ctrl.shouldSuppressFlash(0x5678, 8888, 20500));
    ctrl.shutdown();
    CHECK(ctrl.stopCount() == 1);

    // 4. 多轮快速 arm -> shutdown 压力验证（ASan/UBSan/TSan 下零泄漏、零死锁）
    for (int cycle = 0; cycle < 10; ++cycle) {
        {
            std::lock_guard lock(cvMutex);
            wakeStop = false;
        }
        ctrl.arm(static_cast<uint64_t>(0xA000 + cycle), static_cast<uint32_t>(5000 + cycle), 99999, makeLoop(), makeStop());
        CHECK(ctrl.isRunning());
        ctrl.shutdown();
        CHECK(!ctrl.isRunning());
    }
    CHECK(ctrl.startCount() == 11);
    CHECK(ctrl.stopCount() == 11);
    CHECK(loopExits.load() == 11);
}

void testNeteaseX64SignatureLayout() {
    using namespace island::netease_sig;
    auto buildInsn = [](std::span<const int16_t> pat, size_t dispAt, int32_t disp) {
        std::vector<uint8_t> out(pat.size(), 0u);
        for (size_t i = 0; i < pat.size(); ++i) out[i] = pat[i] < 0 ? 0u : static_cast<uint8_t>(pat[i]);
        std::memcpy(out.data() + dispAt, &disp, 4u);
        return out;
    };
    auto text = buildInsn(detail::kPlayerPattern, 3u, 1024);
    const size_t posOff = text.size();
    auto posBytes = buildInsn(detail::kPositionPattern, 4u, -16);
    text.insert(text.end(), posBytes.begin(), posBytes.end());

    const auto layout = locateX64SignatureLayout(text, 512u, 4096u);
    CHECK(layout.has_value());
    if (layout) {
        CHECK(layout->playerRva == 512u + 7u + 1024u);
        CHECK(layout->positionRva == 512u + posOff + 8u - 16u);
    }
    // 越界 imageSize 必须拒绝
    CHECK(!locateX64SignatureLayout(text, 512u, 1600u).has_value());
    // 重复签名产生歧义必须拒绝
    auto dup = buildInsn(detail::kPlayerPattern, 3u, 1024);
    text.insert(text.end(), dup.begin(), dup.end());
    CHECK(!locateX64SignatureLayout(text, 512u, 4096u).has_value());

    // PE32+ .text 节头解析与 x86 拒绝
    std::vector<uint8_t> headers(130u, 0u);
    headers[0] = 'M'; headers[1] = 'Z';
    const uint32_t pe = 64u;
    std::memcpy(headers.data() + 0x3Cu, &pe, 4u);
    headers[64] = 'P'; headers[65] = 'E';
    const uint16_t machine64 = 0x8664u, secCount = 1u, optSize = 2u, magic64 = 0x020Bu;
    std::memcpy(headers.data() + 68u, &machine64, 2u);
    std::memcpy(headers.data() + 70u, &secCount, 2u);
    std::memcpy(headers.data() + 84u, &optSize, 2u);
    std::memcpy(headers.data() + 88u, &magic64, 2u);
    std::memcpy(headers.data() + 90u, ".text\0", 6u);
    const uint32_t vlen = 400u, vstart = 1024u;
    std::memcpy(headers.data() + 98u, &vlen, 4u);
    std::memcpy(headers.data() + 102u, &vstart, 4u);
    const auto sec = locateTextSection(headers, 4096u);
    CHECK(sec.has_value() && sec->start == 1024u && sec->length == 400u);
    CHECK(!locateTextSection(headers, 1423u).has_value());
    CHECK(!locateTextSection(std::span<const uint8_t>(headers.data(), 129u), 4096u).has_value());
    const uint16_t machine32 = 0x014Cu;
    std::memcpy(headers.data() + 68u, &machine32, 2u);
    CHECK(!locateTextSection(headers, 4096u).has_value());
}

void testKuGouPeSignatureAndProfiles() {
    using namespace island::kugou_layout;
    // 1. 构建档案：指纹匹配成功，缺失指纹时绝不降级到版本号匹配
    const auto matched = matchKuGouBuildProfile(
        PeBuildFingerprint{0x6AC9EC86u, 4'587'520u},
        PeBuildFingerprint{0x6B113F64u, 39'997'440u},
        FileVersionQuad{1, 2, 0, 523},
        FileVersionQuad{20, 1, 71, 28046});
    CHECK(matched.has_value());
    if (matched) {
        CHECK(matched->positionRva == 0x3949F8u);
        CHECK(matched->durationRva == 0x02457698u);
        CHECK(matched->durationChainLen == 2u);
        CHECK(matched->graphRva == 0x3956C8u);
    }
    CHECK(!matchKuGouBuildProfile(
        std::nullopt, std::nullopt,
        FileVersionQuad{1, 2, 0, 523},
        FileVersionQuad{20, 1, 71, 28046}).has_value());

    // 2. 合成完整 x64 PE32+ 镜像验证酷狗离线签名反解
    constexpr size_t kTextRva = 0x1000u, kTextRaw = 0x200u, kTextSize = 0x400u;
    constexpr size_t kRdataRva = 0x2000u, kRdataRaw = 0x600u, kRdataSize = 0x200u;
    constexpr size_t kDataRva = 0x3000u, kDataRaw = 0x800u, kDataSize = 0x200u;
    constexpr size_t kSingletonRva = kTextRva + 0x20u;
    constexpr size_t kRootCtorRva = kTextRva + 0x100u;
    constexpr size_t kSongCtorRva = kTextRva + 0x200u;
    constexpr size_t kRootSlotRva = kDataRva + 0x40u;
    constexpr size_t kPlayerVtblRva = kRdataRva + 0x10u;
    constexpr size_t kSongVtblRva = kRdataRva + 0x80u;
    constexpr size_t kSongSecVtblRva = kRdataRva + 0xA0u;

    auto writeU16 = [](std::vector<uint8_t>& b, size_t off, uint16_t v) { std::memcpy(b.data() + off, &v, 2u); };
    auto writeU32 = [](std::vector<uint8_t>& b, size_t off, uint32_t v) { std::memcpy(b.data() + off, &v, 4u); };
    auto writePat = [](std::vector<uint8_t>& b, size_t raw, std::span<const int16_t> pat) {
        for (size_t i = 0; i < pat.size(); ++i) b[raw + i] = pat[i] < 0 ? 0x90u : static_cast<uint8_t>(pat[i]);
    };
    auto patchRip = [](std::vector<uint8_t>& b, size_t baseRaw, size_t baseRva, size_t dispOff, size_t targetRva) {
        const int64_t nextRip = static_cast<int64_t>(baseRva + dispOff + 4u);
        const int32_t disp = static_cast<int32_t>(static_cast<int64_t>(targetRva) - nextRip);
        std::memcpy(b.data() + baseRaw + dispOff, &disp, 4u);
    };

    std::vector<uint8_t> image(kDataRaw + kDataSize, 0u);
    writeU16(image, 0u, 0x5A4Du);
    writeU32(image, 0x3Cu, 0x80u);
    image[0x80] = 'P'; image[0x81] = 'E';
    writeU16(image, 0x84u, 0x8664u);
    writeU16(image, 0x86u, 3u);
    writeU16(image, 0x94u, 0x10u);
    writeU16(image, 0x98u, 0x020Bu);
    auto writeSec = [&](size_t off, const char* name, uint32_t vsz, uint32_t vrva, uint32_t rsz, uint32_t roff, uint32_t ch) {
        std::memcpy(image.data() + off, name, std::min<size_t>(8u, std::strlen(name)));
        writeU32(image, off + 8u, vsz);
        writeU32(image, off + 12u, vrva);
        writeU32(image, off + 16u, rsz);
        writeU32(image, off + 20u, roff);
        writeU32(image, off + 36u, ch);
    };
    const size_t secTable = 0x98u + 0x10u;
    writeSec(secTable + 0u, ".text", kTextSize, kTextRva, kTextSize, kTextRaw, 0x60000020u);
    writeSec(secTable + 40u, ".rdata", kRdataSize, kRdataRva, kRdataSize, kRdataRaw, 0x40000040u);
    writeSec(secTable + 80u, ".data", kDataSize, kDataRva, kDataSize, kDataRaw, 0xC0000040u);

    const size_t singletonRaw = kTextRaw + (kSingletonRva - kTextRva);
    writePat(image, singletonRaw, detail::kSingletonPattern);
    patchRip(image, singletonRaw, kSingletonRva, 3u, kRootSlotRva);
    patchRip(image, singletonRaw, kSingletonRva, 24u, kRootSlotRva);
    patchRip(image, singletonRaw, kSingletonRva, 52u, kRootCtorRva);
    patchRip(image, singletonRaw, kSingletonRva, 82u, kRootSlotRva);

    const size_t rootCtorRaw = kTextRaw + (kRootCtorRva - kTextRva);
    writePat(image, rootCtorRaw, detail::kRootCtorPattern);
    patchRip(image, rootCtorRaw, kRootCtorRva, 34u, kPlayerVtblRva);
    patchRip(image, rootCtorRaw, kRootCtorRva, 81u, kSongCtorRva);

    const size_t songCtorRaw = kTextRaw + (kSongCtorRva - kTextRva);
    writePat(image, songCtorRaw + 8u, detail::kSongVtableSetupPattern);
    patchRip(image, songCtorRaw, kSongCtorRva, 11u, kSongVtblRva);
    patchRip(image, songCtorRaw, kSongCtorRva, 21u, kSongSecVtblRva);

    const auto layout = resolveKuGouModuleLayout(image);
    CHECK(layout.has_value());
    if (layout) {
        CHECK(layout->rootRva == kRootSlotRva);
        CHECK(layout->playerVtableRva == kPlayerVtblRva);
        CHECK(layout->songVtableRva == kSongVtblRva);
    }

    // 时间轴边界校验
    CHECK(isValidKuGouTimelineMs(240000, 120000));
    CHECK(isValidKuGouTimelineMs(240000, 241000));
    CHECK(!isValidKuGouTimelineMs(0, 1000));
    CHECK(!isValidKuGouTimelineMs(240000, -1));
    CHECK(!isValidKuGouTimelineMs(240000, 245000));

    // 破坏根槽可写属性必须拒绝
    writeU32(image, secTable + 80u + 36u, 0x40000040u);
    CHECK(!resolveKuGouModuleLayout(image).has_value());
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
    testMediaPollAdaptiveBackoffAndReset();
    testNeteaseNativeAndCdpProbeBackoff();
    testExpiringPidMapLongRunCleanup();
    testAttentionGuardControllerLifecycle();
    testNeteaseX64SignatureLayout();
    testKuGouPeSignatureAndProfiles();

    std::printf("media_fallback_test: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
