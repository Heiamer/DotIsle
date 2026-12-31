// DotIsle WASAPI 音波采样可见性门控、热路径源解析、设备失效防抖重建与包络光晕联动单元测试。
// 纯 C++23，支持 Linux GCC ASan/UBSan 与 Windows MSVC Release/ASan CTest。

#include "music_pulse_core.h"
#include "host_anim_gate.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

island::music_pulse::VisibilityInput makeBaseVisibleInput() {
    island::music_pulse::VisibilityInput in{};
    in.mediaAvailable = true;
    in.cardEnabled = true;
    in.manualHidden = false;
    in.sessionPaused = false;
    in.fullscreenSuppressed = false;
    in.playing = true;
    in.hasLiveTrackKey = true;
    in.animationEnabled = true;
    in.reducedMotion = false;
    in.isMusicCardOrDualMusic = true;
    in.miniMode = false;
    in.hiddenStrip = false;
    in.stopMediaAnimation = false;
    in.secondaryMusicVisible = false;
    in.taskbarMusicVisible = false;
    return in;
}

void testVisibilityGateMiniHiddenIdleFullscreen() {
    using namespace island::music_pulse;

    // 1. 主岛正常播放态：允许采样
    {
        const auto in = makeBaseVisibleInput();
        CHECK(shouldSampleMusicPulse(in));
    }

    // 2. 迷你态（miniMode）：关闭 40Hz WASAPI 采样
    {
        auto in = makeBaseVisibleInput();
        in.miniMode = true;
        CHECK(!shouldSampleMusicPulse(in));
    }

    // 3. 靠边隐藏态（hiddenStrip）：关闭 40Hz WASAPI 采样
    {
        auto in = makeBaseVisibleInput();
        in.hiddenStrip = true;
        CHECK(!shouldSampleMusicPulse(in));
    }

    // 4. 空闲省电停动画态（stopMediaAnimation）：即便副屏/任务栏标志为真也一律关闭采样
    {
        auto in = makeBaseVisibleInput();
        in.stopMediaAnimation = true;
        CHECK(!shouldSampleMusicPulse(in));
        in.secondaryMusicVisible = true;
        in.taskbarMusicVisible = true;
        CHECK(!shouldSampleMusicPulse(in));
    }

    // 5. 全屏避让态：无副屏/任务栏可见音波时关闭采样；副屏可见时按副屏标志放行
    {
        auto in = makeBaseVisibleInput();
        in.fullscreenSuppressed = true;
        CHECK(!shouldSampleMusicPulse(in));
        in.secondaryMusicVisible = true;
        CHECK(shouldSampleMusicPulse(in));
    }

    // 6. 任务栏展开可见音波时按任务栏标志放行（即使主岛迷你或隐藏）
    {
        auto in = makeBaseVisibleInput();
        in.miniMode = true;
        in.hiddenStrip = true;
        in.taskbarMusicVisible = true;
        CHECK(shouldSampleMusicPulse(in));
    }

    // 7. 暂停、锁屏、减弱动态效果、非音乐卡片、手动隐藏均关闭采样
    {
        auto paused = makeBaseVisibleInput();
        paused.playing = false;
        CHECK(!shouldSampleMusicPulse(paused));

        auto locked = makeBaseVisibleInput();
        locked.sessionPaused = true;
        CHECK(!shouldSampleMusicPulse(locked));

        auto reduced = makeBaseVisibleInput();
        reduced.reducedMotion = true;
        CHECK(!shouldSampleMusicPulse(reduced));

        auto nonMusic = makeBaseVisibleInput();
        nonMusic.isMusicCardOrDualMusic = false;
        CHECK(!shouldSampleMusicPulse(nonMusic));

        auto manual = makeBaseVisibleInput();
        manual.manualHidden = true;
        CHECK(!shouldSampleMusicPulse(manual));
    }

    std::printf("[PASS] testVisibilityGateMiniHiddenIdleFullscreen\n");
}

void testAudioSourceShortCircuitAndPreparse() {
    using namespace island::music_pulse;

    // 1. 空源与通配源 "*" 直接短路绑定系统默认端点
    CHECK(shouldShortCircuitDefaultEndpoint(L""));
    CHECK(shouldShortCircuitDefaultEndpoint(L"   "));
    CHECK(shouldShortCircuitDefaultEndpoint(L"*"));
    CHECK(shouldShortCircuitDefaultEndpoint(L" * "));
    CHECK(!shouldShortCircuitDefaultEndpoint(L"spotify.exe"));

    const auto starTarget = parseAudioSourceTarget(L"*");
    CHECK(starTarget.isWildcardOrEmpty);
    CHECK(!starTarget.matchByExe);

    const auto emptyTarget = parseAudioSourceTarget(L"");
    CHECK(emptyTarget.isWildcardOrEmpty);

    // 2. 网易云音乐任意变体统一预解析为 cloudmusic.exe
    const auto ncmTarget = parseAudioSourceTarget(L"C:\\Program Files\\Netease\\CloudMusic\\CloudMusic.exe");
    CHECK(!ncmTarget.isWildcardOrEmpty);
    CHECK(ncmTarget.isCloudMusic);
    CHECK(ncmTarget.matchByExe);
    CHECK(ncmTarget.exeLower == L"cloudmusic.exe");
    CHECK(matchesParsedAudioSourceExe(ncmTarget, L"cloudmusic.exe"));
    CHECK(!matchesParsedAudioSourceExe(ncmTarget, L"qqmusic.exe"));

    // 3. 普通完整路径 .exe 源仅在外部解析一次基名并规范化小写
    const auto spotifyTarget = parseAudioSourceTarget(L"C:/Users/Test/AppData/Roaming/Spotify/Spotify.EXE");
    CHECK(!spotifyTarget.isWildcardOrEmpty);
    CHECK(!spotifyTarget.isCloudMusic);
    CHECK(spotifyTarget.matchByExe);
    CHECK(spotifyTarget.exeLower == L"spotify.exe");
    CHECK(matchesParsedAudioSourceExe(spotifyTarget, L"spotify.exe"));
    CHECK(!matchesParsedAudioSourceExe(spotifyTarget, L"chrome.exe"));
    CHECK(!matchesParsedAudioSourceExe(spotifyTarget, L""));

    // 4. UWP AUMID 源（不以 .exe 结尾）走 AUMID 匹配分支而非 exe 匹配
    const auto aumidTarget = parseAudioSourceTarget(L"AppleInc.AppleMusicWin_nzyj5cx40ttqa!App");
    CHECK(!aumidTarget.isWildcardOrEmpty);
    CHECK(!aumidTarget.matchByExe);
    CHECK(aumidTarget.rawLower == L"appleinc.applemusicwin_nzyj5cx40ttqa!app");
    CHECK(!matchesParsedAudioSourceExe(aumidTarget, L"applemusic.exe"));

    // 5. 路径基名零分配截取边界（反斜杠、正斜杠、纯文件名）
    CHECK(extractFileNameView(L"C:\\Music\\Foobar2000.exe") == L"Foobar2000.exe");
    CHECK(extractFileNameView(L"/opt/player/qqmusic.exe") == L"qqmusic.exe");
    CHECK(extractFileNameView(L"chrome.exe") == L"chrome.exe");

    std::printf("[PASS] testAudioSourceShortCircuitAndPreparse\n");
}

void testDeviceInvalidationAndRecoveryStateMachine() {
    using namespace island::music_pulse;

    // 1. 遇到 AUDCLNT_E_DEVICE_INVALIDATED 立即清空计量器、重置枚举器并应用 150ms 防抖重建
    {
        const std::array<PeakSampleResult, 2> samples{{
            {0, 0.35f},
            {kHrDeviceInvalidated, 0.0f},
        }};
        const auto outcome = evaluatePeakPoll(samples);
        CHECK(outcome.deviceInvalidated);
        CHECK(!outcome.allFailed);
        CHECK(std::fabs(outcome.peak - 0.35f) < 1e-6f);

        const auto action = decidePostPollRefresh(outcome, true);
        CHECK(action.clearMeters);
        CHECK(action.resetEnumerator);
        CHECK(action.nextRefreshDelayMs == kDeviceInvalidatedDebounceMs);
    }

    // 2. 全部计量器返回一般失败错误码（如 E_FAIL）时也立即清空并 150ms 防抖重建
    {
        const std::array<PeakSampleResult, 2> samples{{
            {static_cast<std::int32_t>(0x80004005u), 0.0f},
            {static_cast<std::int32_t>(0x80070005u), 0.0f},
        }};
        const auto outcome = evaluatePeakPoll(samples);
        CHECK(!outcome.deviceInvalidated);
        CHECK(outcome.allFailed);
        CHECK(outcome.succeededCount == 0);
        CHECK(outcome.peak == 0.0f);

        const auto action = decidePostPollRefresh(outcome, true);
        CHECK(action.clearMeters);
        CHECK(!action.resetEnumerator);
        CHECK(action.nextRefreshDelayMs == kDeviceInvalidatedDebounceMs);
    }

    // 3. 部分计量器成功且无设备失效：保留计量器并维持 3000ms 稳态周期
    {
        const std::array<PeakSampleResult, 2> samples{{
            {static_cast<std::int32_t>(0x80004005u), 0.0f},
            {0, 0.62f},
        }};
        const auto outcome = evaluatePeakPoll(samples);
        CHECK(!outcome.deviceInvalidated);
        CHECK(!outcome.allFailed);
        CHECK(outcome.succeededCount == 1);
        CHECK(std::fabs(outcome.peak - 0.62f) < 1e-6f);

        const auto action = decidePostPollRefresh(outcome, true);
        CHECK(!action.clearMeters);
        CHECK(!action.resetEnumerator);
        CHECK(action.nextRefreshDelayMs == kSteadyMetersRefreshMs);
    }

    // 4. 空计量器列表：维持 1000ms 重试周期
    {
        const std::vector<PeakSampleResult> empty;
        const auto outcome = evaluatePeakPoll(empty);
        CHECK(!outcome.deviceInvalidated);
        CHECK(!outcome.allFailed);
        const auto action = decidePostPollRefresh(outcome, false);
        CHECK(!action.clearMeters);
        CHECK(action.nextRefreshDelayMs == kEmptyMetersRefreshMs);
    }

    std::printf("[PASS] testDeviceInvalidationAndRecoveryStateMachine\n");
}

void testPulseEnvelopeFilterAndRhythmGlowCoupling() {
    using namespace island::music_pulse;

    PulseEnvelopeFilter filter;

    // 1. 持续静音或底噪（<= 0.0001f）严格保持全零，律动光晕停留在基底强度 0.26f
    for (int i = 0; i < 10; ++i) {
        const auto bars = filter.step(0.00005f);
        for (float v : bars) {
            CHECK(v == 0.0f);
        }
        CHECK(std::fabs(computeRhythmGlowPulse(bars) - 0.26f) < 1e-6f);
    }

    // 2. 突然出现音乐峰值起音：中间柱（bars[2]）迅速跃升，随后传播至两侧柱，且光晕脉冲显著高于静音基底
    const auto impulse = filter.step(0.45f);
    CHECK(impulse[2] > 0.7f);
    CHECK(impulse[2] <= 1.0f);
    CHECK(computeRhythmGlowPulse(impulse) > 0.75f);

    // 后续 6 帧采样后，历史波纹传播到全部 5 根柱
    std::array<float, 5> wave{};
    for (int i = 0; i < 6; ++i) {
        wave = filter.step(0.35f);
    }
    for (float v : wave) {
        CHECK(v > 0.05f && v <= 1.0f);
    }

    // 3. 切回静音后包络平滑衰减并最终精确归零（不残留拖尾）
    std::array<float, 5> decayed{};
    for (int i = 0; i < 30; ++i) {
        decayed = filter.step(0.0f);
    }
    for (float v : decayed) {
        CHECK(v == 0.0f);
    }
    CHECK(std::fabs(computeRhythmGlowPulse(decayed) - 0.26f) < 1e-6f);

    // 4. 设备失效 reset 后内部状态归零，避免旧歌高 crest 压制新歌轻声起音
    filter.reset();
    CHECK(filter.baseline() == 0.0f);
    CHECK(filter.envelope() == 0.0f);
    CHECK(std::fabs(filter.crest() - 0.003f) < 1e-6f);
    const auto quietAfterReset = filter.step(0.01f);
    CHECK(quietAfterReset[2] > 0.5f);

    std::printf("[PASS] testPulseEnvelopeFilterAndRhythmGlowCoupling\n");
}

void testTaskbarSideVisibilityWaitBackoffAndHostAnimGate() {
    using namespace island::music_pulse;
    using namespace island::host_anim;

    // 1. 任务栏模式收起态与侧边停靠隐藏态不得唤醒 40Hz 采样
    VisibilityInput vis{};
    vis.mediaAvailable = true;
    vis.cardEnabled = true;
    vis.playing = true;
    vis.hasLiveTrackKey = true;
    vis.animationEnabled = true;
    vis.isMusicCardOrDualMusic = true;
    CHECK(shouldSampleMusicPulse(vis));

    vis.taskbarEnabled = true;
    vis.taskbarMusicVisible = false;
    CHECK(!shouldSampleMusicPulse(vis));
    vis.taskbarMusicVisible = true;
    CHECK(shouldSampleMusicPulse(vis));

    vis.taskbarEnabled = false;
    vis.taskbarMusicVisible = false;
    vis.sideDockActive = true;
    vis.sideMusicVisible = false;
    CHECK(!shouldSampleMusicPulse(vis));
    vis.sideMusicVisible = true;
    CHECK(shouldSampleMusicPulse(vis));

    // 2. 无计量器时等待间隔退避至 1000ms（或设备失效防抖 150ms），消除 40Hz 空醒
    CHECK(computeSampleWaitMs(true, kSteadyMetersRefreshMs) == kActiveSampleIntervalMs);
    CHECK(computeSampleWaitMs(false, kEmptyMetersRefreshMs) == kEmptyMetersRefreshMs);
    CHECK(computeSampleWaitMs(false, kDeviceInvalidatedDebounceMs) == kDeviceInvalidatedDebounceMs);

    // 3. 隐藏微条/矮壳态必须彻底关闭流光、音波与跑马灯动画，允许零功耗休眠
    HostAnimGateInput hiddenIn{};
    hiddenIn.effectiveAnim = true;
    hiddenIn.cardAnimation = true;
    hiddenIn.hiddenStrip = true;
    hiddenIn.height = 6.f;
    hiddenIn.updateGlow = true;
    hiddenIn.glowFading = true;
    hiddenIn.isMusicCard = true;
    hiddenIn.musicGlow = true;
    hiddenIn.playing = true;
    hiddenIn.musicDualCard = true;
    hiddenIn.musicLyricMarqueeActive = true;
    hiddenIn.presented = true;
    hiddenIn.frameAge = 1.f;
    const auto hiddenOut = evaluateHostAnimGate(hiddenIn);
    CHECK(hiddenOut.shellHidden);
    CHECK(!hiddenOut.updateGlowAnim);
    CHECK(!hiddenOut.glowAnim);
    CHECK(!hiddenOut.waveAnim);
    CHECK(!hiddenOut.lyricScroll60);
    CHECK(!hiddenOut.animate);

    // 4. 可见双栏音乐卡：短歌词不触发 60FPS 跑马灯；超长溢出歌词触发 60FPS
    HostAnimGateInput visibleIn{};
    visibleIn.effectiveAnim = true;
    visibleIn.cardAnimation = true;
    visibleIn.height = 192.f;
    visibleIn.isMusicCard = true;
    visibleIn.playing = true;
    visibleIn.musicDualCard = true;
    visibleIn.musicLyricMarqueeActive = false;
    visibleIn.presented = true;
    const auto shortOut = evaluateHostAnimGate(visibleIn);
    CHECK(!shortOut.lyricScroll60);
    CHECK(shortOut.intervalNs == kInterval30HzNs);

    visibleIn.musicLyricMarqueeActive = true;
    const auto longOut = evaluateHostAnimGate(visibleIn);
    CHECK(longOut.lyricScroll60);
    CHECK(longOut.intervalNs == kInterval60HzNs);
    CHECK(longOut.animate);

    std::printf("[PASS] testTaskbarSideVisibilityWaitBackoffAndHostAnimGate\n");
}

} // namespace

int main() {
    testVisibilityGateMiniHiddenIdleFullscreen();
    testAudioSourceShortCircuitAndPreparse();
    testDeviceInvalidationAndRecoveryStateMachine();
    testPulseEnvelopeFilterAndRhythmGlowCoupling();
    testTaskbarSideVisibilityWaitBackoffAndHostAnimGate();

    std::printf("music_pulse_core_test: passed=%d failed=%d\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
