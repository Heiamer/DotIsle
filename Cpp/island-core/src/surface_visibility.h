#pragma once
#include "activity.h"
#include "multi_monitor.h"
#include <cstddef>
#include <string_view>

namespace island {

/// 判断当前卡片是否属于可随空闲自动隐藏的被动/媒体面（非真实活跃前台任务）。
/// - Card::music：无活跃媒体会话或暂停隐藏时可自动隐藏；
/// - Card::clock：非 practice:* 教程态（即 L"resident" 常驻时钟兜底面）在关闭常驻或 ActiveOnly 时可自动隐藏；
/// - Card::clipboard：当已收起（tier == 0）时视为被动面，允许自动隐藏；显式展开（tier > 0）时保留；
/// - 其余卡片（timer/todo/notice/quota/extension/inbox/shelf/aiSession/im）均为真实活跃任务，绝不空闲隐藏。
[[nodiscard]] constexpr bool isIdleHideEligibleCard(Card card, std::wstring_view cardId, unsigned tier) noexcept {
    if (card == Card::music) return true;
    if (card == Card::clock) return !cardId.starts_with(L"practice:");
    if (card == Card::clipboard) return tier == 0;
    return false;
}

/// 顶岛、任务栏、侧边停靠与副屏顶岛的统一可见性判定输入（纯 C++，无 Win32 HWND 依赖）。
struct SurfaceVisibilityInputs {
    // 活动与配置状态
    Card card = Card::music;
    std::wstring_view cardId{};
    unsigned tier = 0;
    bool keepVisible = false;
    persistent::Mode persistentMode = persistent::Mode::ActiveOnly;
    bool hidePaused = true;

    // 媒体与空闲引擎状态
    bool hasMediaService = false;
    bool liveReady = false;
    bool liveHasTrack = false;
    bool playing = false;
    bool pauseGraceElapsed = false; // elapsed(missing) > 3.0s
    idle::Phase idlePhase = idle::Phase::Playing;
    idle::Source idleActiveSource = idle::Source::None;
    bool idleHideCapsule = false;

    // 停靠与全局暂停状态
    bool taskbarEnabled = false;
    bool taskbarAlwaysShow = true;
    bool taskbarShown = false;
    bool taskbarSuppressed = false;
    bool taskbarSpaceHidden = false;

    bool sideDockActive = false; // card.dockMode == L"Side" && card.dragToSideDock && !card.floating
    bool sideStripMode = false;
    bool sideModeActive = false;
    bool sideShown = false;
    bool snapPreviewTop = false;

    bool suspended = false;
    bool primaryFullscreenSuspended = false;
    bool reset = false;
    bool renderBreakerTripped = false;
};

/// 统一可见性策略计算结果。
struct SurfaceVisibilityDecision {
    bool residentEnabled = false;
    bool idleEligibleCard = false;
    bool topQuiet = false;
    bool noTrackQuiet = false;
    bool islandQuietHidden = false;
    bool tbIdleHidden = false;
    bool tbQuiet = false;
    bool sideIdleHidden = false;
    bool mainHiddenForTaskbar = false;
    bool mainHiddenForSide = false;
    bool paused = false;
    bool renderPaused = false;
    bool secondarySuspended = false;
};

/// 计算顶部主岛、任务栏胶囊、侧边停靠岛与副屏顶岛的统一可见性与暂停策略。
[[nodiscard]] constexpr SurfaceVisibilityDecision
evaluateSurfaceVisibility(const SurfaceVisibilityInputs& in) noexcept {
    SurfaceVisibilityDecision out{};
    out.residentEnabled = in.keepVisible && (in.persistentMode != persistent::Mode::ActiveOnly);
    out.idleEligibleCard = isIdleHideEligibleCard(in.card, in.cardId, in.tier);

    const bool hasActiveMedia = (in.card == Card::music) && in.liveHasTrack && (in.playing || !in.hidePaused);

    // 1. 顶部空闲自动隐藏（统一媒体与被动兜底面，不限定仅 Card::music）
    if (!out.residentEnabled && out.idleEligibleCard) {
        if (in.card == Card::music) {
            out.topQuiet = in.hasMediaService && in.liveReady && (!in.liveHasTrack || (!in.playing && in.hidePaused));
            out.noTrackQuiet = out.topQuiet && !in.liveHasTrack;
        } else {
            out.topQuiet = true;
            out.noTrackQuiet = true;
        }
    }
    out.islandQuietHidden = out.topQuiet && in.tier == 0 && (out.noTrackQuiet || in.pauseGraceElapsed);

    // 2. 任务栏空闲静默隐藏
    out.tbIdleHidden = out.idleEligibleCard && (in.idlePhase == idle::Phase::Idle && in.idleHideCapsule);
    const bool tbIdleNoSource = in.hasMediaService && out.idleEligibleCard && !in.taskbarAlwaysShow &&
                                (in.idlePhase == idle::Phase::Idle) && (in.idleActiveSource == idle::Source::None);
    const bool tbPassiveNoMedia = !out.residentEnabled && !in.taskbarAlwaysShow && out.topQuiet && !hasActiveMedia;
    out.tbQuiet = out.tbIdleHidden || tbIdleNoSource || tbPassiveNoMedia;

    // 3. 侧边停靠空闲隐藏
    out.sideIdleHidden =
        in.sideModeActive && !in.sideStripMode && out.idleEligibleCard &&
        (!out.residentEnabled ? !hasActiveMedia : (in.idlePhase == idle::Phase::Idle && in.idleHideCapsule));

    // 4. 顶部主岛受停靠隐藏（将 tbQuiet 纳入 mainHiddenForTaskbar，保留 Card::notice 穿透）
    out.mainHiddenForTaskbar =
        in.taskbarEnabled && in.card != Card::notice &&
        (in.taskbarShown || in.taskbarSuppressed || in.taskbarSpaceHidden || out.tbIdleHidden || out.tbQuiet);
    out.mainHiddenForSide = in.sideDockActive && in.card != Card::notice && !in.snapPreviewTop &&
                            (in.sideShown || out.sideIdleHidden || out.islandQuietHidden);

    // 5. 主岛与副屏统一暂停态（仅主屏全屏挂起不影响副屏灵动岛，副屏由 MultiMonitorCoordinator 逐屏独立隐藏）
    const bool dockedOrQuietPaused =
        out.mainHiddenForTaskbar || out.mainHiddenForSide || (!in.snapPreviewTop && out.islandQuietHidden);
    const bool globalPaused = in.suspended || dockedOrQuietPaused;
    out.paused = globalPaused || in.primaryFullscreenSuspended;
    out.renderPaused = out.paused || in.renderBreakerTripped;
    out.secondarySuspended = in.reset || globalPaused || in.renderBreakerTripped;
    return out;
}

[[nodiscard]] constexpr bool equalsAsciiWide(std::string_view narrow, std::wstring_view wide) noexcept {
    if (narrow.size() != wide.size()) return false;
    for (std::size_t i = 0; i < narrow.size(); ++i) {
        if (static_cast<unsigned long>(static_cast<unsigned char>(narrow[i])) != static_cast<unsigned long>(wide[i])) {
            return false;
        }
    }
    return true;
}

/// 检查多屏独立模式下是否存在至少一个非全屏且可见的副屏灵动岛槽位。
[[nodiscard]] inline bool hasVisibleSecondaryIsland(const multi_monitor::MonitorIslandPlan* plan,
                                                    std::string_view primaryMonitorId = {}) noexcept {
    if (!plan || plan->mode != multi_monitor::MultiMonitorMode::IndependentPerMonitor) return false;
    const std::string_view primaryId =
        primaryMonitorId.empty() ? std::string_view(plan->primaryMonitorId) : primaryMonitorId;
    for (const auto& inst : plan->instances) {
        if (!inst.visible || inst.hiddenByFullscreen) continue;
        if (!primaryId.empty() && inst.monitorId == primaryId) continue;
        return true;
    }
    return false;
}

/// 宽字符主屏 ID 重载，避免调用点产生窄化转换告警。
[[nodiscard]] inline bool hasVisibleSecondaryIsland(const multi_monitor::MonitorIslandPlan* plan,
                                                    std::wstring_view primaryMonitorId) noexcept {
    if (!plan || plan->mode != multi_monitor::MultiMonitorMode::IndependentPerMonitor) return false;
    for (const auto& inst : plan->instances) {
        if (!inst.visible || inst.hiddenByFullscreen) continue;
        if (!primaryMonitorId.empty()) {
            if (equalsAsciiWide(inst.monitorId, primaryMonitorId)) continue;
        } else if (!plan->primaryMonitorId.empty() && inst.monitorId == plan->primaryMonitorId) {
            continue;
        }
        return true;
    }
    return false;
}

/// 判定媒体与歌词轮询是否应挂起：当存在非全屏可见副屏灵动岛时，仅主屏全屏不得挂起媒体服务。
[[nodiscard]] constexpr bool shouldSuspendMedia(bool globalSuspended, bool primaryFullscreenSuspended,
                                                bool secondarySuspended, bool hasVisibleSecondary) noexcept {
    if (globalSuspended) return true;
    if (!primaryFullscreenSuspended) return false;
    return secondarySuspended || !hasVisibleSecondary;
}

/// 判定系统遥测表面是否可见：仅在锁屏或全部可见表面均被全屏遮挡/隐藏时暂停遥测。
[[nodiscard]] constexpr bool isTelemetrySurfaceVisible(bool locked, bool primaryFullscreen, bool hasVisibleSecondary,
                                                       bool hasVisibleDesktopWidget) noexcept {
    if (locked) return false;
    if (!primaryFullscreen) return true;
    return hasVisibleSecondary || hasVisibleDesktopWidget;
}

} // namespace island
