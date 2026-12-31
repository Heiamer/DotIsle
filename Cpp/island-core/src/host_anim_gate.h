#pragma once

// 纯 C++23 主岛动画帧率与休眠门控核心（零 Win32 依赖，支持跨平台 CTest）。
// 确保隐藏微条/迷你隐藏态彻底关闭流光、音波与歌词跑马灯动画，并仅在歌词实际溢出视窗时启用 60FPS 跑马灯。

#include <cstdint>

namespace island::host_anim {

inline constexpr std::int64_t kInterval120HzNs = 8333333;
inline constexpr std::int64_t kInterval60HzNs = 16666667;
inline constexpr std::int64_t kInterval30HzNs = 33333333;
inline constexpr std::int64_t kInterval1HzNs = 1000000000;

struct HostAnimGateInput {
    bool effectiveAnim = false;
    bool cardAnimation = false;
    bool hiddenStrip = false;
    bool hiddenMini = false;
    float height = 42.f;

    bool updateGlow = false;
    bool glowFading = false;
    bool isMusicCard = false;
    bool musicGlow = false;
    bool playing = false;
    bool isTimerCard = false;
    bool timerGlow = false;
    bool timerRunning = false;
    bool timerIndefinite = false;
    bool cardMini = false;
    bool dualMusicTier0 = false;
    bool extIndeterminateAnim = false;

    bool lyricParticlesActive = false;
    bool lyricTransitionActive = false;
    bool musicDualCard = false;
    bool musicLyricMarqueeActive = false;

    bool ticking = false;
    bool moving = false;
    bool pending = false;
    bool karaoke = false;
    float rippleAge = 2.f;
    float pagerDotsAlpha = 0.f;

    bool needs1Hz = false;
    bool isPureIdleStandby = false;
    bool presented = true;
    float frameAge = 10.f;
};

struct HostAnimGateOutput {
    bool shellHidden = false;
    bool updateGlowAnim = false;
    bool glowAnim = false;
    bool waveAnim = false;
    bool fastAnim = false;
    bool lyricScroll60 = false;
    std::int64_t intervalNs = kInterval30HzNs;
    bool animate = false;
};

/// 计算当前主岛帧是否需要持续动画以及精确的帧间隔（纳秒）。
inline HostAnimGateOutput evaluateHostAnimGate(const HostAnimGateInput& in) noexcept {
    HostAnimGateOutput out{};
    out.shellHidden = in.hiddenStrip || in.hiddenMini || in.height < 36.f;

    if (!out.shellHidden) {
        out.updateGlowAnim = in.effectiveAnim && in.updateGlow;
        out.glowAnim = in.effectiveAnim && (
            in.glowFading ||
            (in.isMusicCard && in.musicGlow && in.playing) ||
            (in.isTimerCard && in.timerGlow && in.timerRunning));
        out.waveAnim = in.lyricParticlesActive || (in.cardAnimation && (
            (in.isMusicCard && in.playing && !in.cardMini && in.effectiveAnim) ||
            (in.dualMusicTier0 && in.playing && in.effectiveAnim) ||
            (in.isTimerCard && in.timerIndefinite && in.timerRunning) ||
            in.extIndeterminateAnim));
        out.lyricScroll60 = in.musicDualCard && in.playing && in.effectiveAnim && in.musicLyricMarqueeActive;
    }

    const bool karaokeActive = !out.shellHidden && in.karaoke;
    out.fastAnim = in.ticking || in.moving || in.pending || karaokeActive ||
        (!out.shellHidden && in.extIndeterminateAnim && in.effectiveAnim) ||
        (!out.shellHidden && in.isMusicCard && in.effectiveAnim && in.lyricTransitionActive) ||
        in.rippleAge < 0.820f || in.pagerDotsAlpha > 0.01f;

    if (out.fastAnim || out.updateGlowAnim || out.lyricScroll60) {
        out.intervalNs = (out.fastAnim && in.effectiveAnim) ? kInterval120HzNs : kInterval60HzNs;
    } else if (in.needs1Hz && !out.glowAnim && !out.waveAnim) {
        out.intervalNs = kInterval1HzNs;
    } else {
        out.intervalNs = kInterval30HzNs;
    }

    out.animate = !in.presented || out.updateGlowAnim || out.fastAnim || out.glowAnim ||
        out.waveAnim || out.lyricScroll60 ||
        (in.needs1Hz && in.isPureIdleStandby) ||
        (!out.shellHidden && in.frameAge < 8.f && !in.isPureIdleStandby);
    return out;
}

} // namespace island::host_anim
