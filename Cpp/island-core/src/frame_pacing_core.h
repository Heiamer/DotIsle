#pragma once
#include <cstdint>

namespace island::frame_pacing {

/// 主岛渲染循环帧率门控输入（纯 C++23，无 Win32 依赖）。
struct PrimaryFramePacingInput {
    bool presented = true;
    bool hiddenStrip = false;
    bool cardMini = false;
    unsigned tier = 0; // 0=收起胶囊, 1=弹窗/通知, 2=展开大卡
    float frameHeight = 36.f;
    float frameAgeSec = 8.f;
    float rippleAgeSec = 1.f;
    float pagerDotsAlpha = 0.f;
    bool isPureIdleStandby = false;
    bool isMusicCard = false;
    bool isTimerCard = false;
    bool isExtensionCard = false;
    bool musicDualCard = false;
    bool dualMusicSatellite = false;
    bool framePlaying = false;
    bool timerRunning = false;
    bool timerIndefinite = false;
    bool displayIndeterminate = false;
    bool cardAnimation = true;
    bool effectiveAnim = true;
    bool updateGlow = false;
    bool musicGlow = false;
    bool timerGlow = false;
    bool glowFading = false;
    bool lyricParticlesActive = false;
    bool lyricTransitionActive = false;
    bool karaokeActive = false;
    bool lyricScroll60Eligible = false;
    bool ticking = false;
    bool moving = false;
    bool pending = false;
    bool needs1Hz = false;
};

struct PrimaryFramePacingDecision {
    bool updateGlowAnim = false;
    bool glowAnim = false;
    bool waveAnim = false;
    bool fastAnim = false;
    bool lyricScroll60 = false;
    bool animate = false;
    std::int64_t intervalNs = 33333333;
};

inline constexpr std::int64_t kInterval120HzNs = 8333333;
inline constexpr std::int64_t kInterval60HzNs = 16666667;
inline constexpr std::int64_t kInterval30HzNs = 33333333;
inline constexpr std::int64_t kInterval1HzNs = 1000000000;

/// 评估主岛单帧的动画唤醒与刷新间隔：
/// - 顶部 5px 隐藏微条（hiddenStrip）：光效、音波律动、逐字卡拉OK与歌词滚动全部不可见，严格门控为 false，禁止空转 30FPS；
/// - 14px 迷你胶囊收起态（cardMini && tier == 0）：不可见的 glowAnim 与 waveAnim 同样严格门控，避免后台空转 30FPS；
/// - 常规态/展开态以及真实可见动画（ticking/moving/pending/歌词/光效）保持原有平滑帧率。
[[nodiscard]] constexpr PrimaryFramePacingDecision evaluatePrimaryFramePacing(
    const PrimaryFramePacingInput& in) noexcept {
    PrimaryFramePacingDecision out{};
    const bool miniCollapsed = in.cardMini && in.tier == 0;
    const bool visualAnimSuppressed = in.hiddenStrip;

    const bool karaoke = !visualAnimSuppressed && !miniCollapsed && in.karaokeActive;
    out.updateGlowAnim = !visualAnimSuppressed && in.effectiveAnim && in.updateGlow && in.frameHeight >= 36.f;
    out.glowAnim = !visualAnimSuppressed && !miniCollapsed && in.effectiveAnim && (
        in.glowFading ||
        (in.isMusicCard && in.musicGlow && in.framePlaying) ||
        (in.isTimerCard && in.timerGlow && in.timerRunning));

    const bool extIndeterminateAnim = in.cardAnimation && in.isExtensionCard && in.displayIndeterminate && in.tier == 2;
    out.waveAnim = !visualAnimSuppressed && (
        (!miniCollapsed && in.lyricParticlesActive) ||
        (in.cardAnimation && (
            (in.isMusicCard && in.framePlaying && !in.cardMini && in.effectiveAnim) ||
            (in.dualMusicSatellite && in.framePlaying && in.tier == 0 && !in.cardMini && in.effectiveAnim) ||
            (in.isTimerCard && in.timerIndefinite && in.timerRunning && !miniCollapsed) ||
            extIndeterminateAnim)));

    out.fastAnim = in.ticking || in.moving || in.pending || karaoke ||
        (extIndeterminateAnim && in.effectiveAnim) ||
        (!visualAnimSuppressed && !miniCollapsed && in.isMusicCard && in.effectiveAnim && in.lyricTransitionActive) ||
        (!visualAnimSuppressed && in.rippleAgeSec < 0.820f) ||
        (!visualAnimSuppressed && in.pagerDotsAlpha > 0.01f);

    out.lyricScroll60 = !visualAnimSuppressed && !miniCollapsed && in.musicDualCard &&
        in.framePlaying && in.effectiveAnim && in.lyricScroll60Eligible;

    if (out.fastAnim || out.updateGlowAnim || out.lyricScroll60) {
        out.intervalNs = (out.fastAnim && in.effectiveAnim) ? kInterval120HzNs : kInterval60HzNs;
    } else if (in.needs1Hz && !out.glowAnim && !out.waveAnim) {
        out.intervalNs = kInterval1HzNs;
    } else {
        out.intervalNs = kInterval30HzNs;
    }

    const bool ageTailAnimate = !visualAnimSuppressed && !miniCollapsed && (in.frameAgeSec < 8.f && !in.isPureIdleStandby);
    out.animate = !in.presented || out.updateGlowAnim || out.fastAnim || out.glowAnim ||
        out.waveAnim || (in.needs1Hz && in.isPureIdleStandby) || ageTailAnimate;
    return out;
}

} // namespace island::frame_pacing
