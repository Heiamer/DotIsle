#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace island::host_idle {

/// 表示无限期阻塞等待（映射至 Win32 MsgWaitForMultipleObjectsEx 的 INFINITE）。
inline constexpr std::uint32_t kInfiniteWaitMs = 0xFFFFFFFFu;

/// 活跃外部文件拖拽期间的高响应热区探测节拍（仅在用户按住左键且 SysDragImage 存在时启用）。
inline constexpr std::int64_t kActiveDragPollIntervalNs = 33'333'333; // ~30Hz

/// 底部提示窗悬停暂停时的有界低频退出检测周期（WS_EX_TRANSPARENT 窗口不投递 WM_MOUSELEAVE）。
inline constexpr std::int64_t kBottomHintHoverPollIntervalNs = 160'000'000; // 160ms

/// 底部提示自动隐藏定时器安全余量（避免时钟取整导致提前唤醒空转）。
inline constexpr std::int64_t kBottomHintDeadlineMarginNs = 5'000'000; // 5ms

struct BottomHintWaitInput {
    bool visible = false;
    bool policyActive = false;
    bool pausedByHover = false;
    bool pausedByFocus = false;
    std::uint64_t remainingMs = 0;
    std::int64_t nowNs = 0;
};

struct BottomHintWaitSchedule {
    bool pending = false;
    std::int64_t deadlineNs = 0;
};

/// 纯 C++23 底部提示休眠截止时间计算：
/// - 不可见或暂停策略未激活：不武装定时器；
/// - 鼠标悬停暂停：因 WS_EX_TRANSPARENT 不收 WM_MOUSELEAVE，按有界低频 160ms 周期探测离开，杜绝 100ns 忙等；
/// - 仅主窗聚焦暂停：不武装定时器，完全由 Win32 失焦消息事件驱动唤醒（零轮询）；
/// - 正常倒计时：按真实剩余时长 + 5ms 精确设点；已归零待隐藏时按 +5ms 余量避免过期钳位 100ns。
constexpr BottomHintWaitSchedule computeBottomHintWaitSchedule(const BottomHintWaitInput& in) noexcept {
    if (!in.visible || !in.policyActive) {
        return {};
    }
    if (in.pausedByHover) {
        return {true, in.nowNs + kBottomHintHoverPollIntervalNs};
    }
    if (in.pausedByFocus) {
        return {false, 0};
    }
    if (in.remainingMs == 0) {
        return {true, in.nowNs + kBottomHintDeadlineMarginNs};
    }
    constexpr std::uint64_t kMaxSafeMs =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() / 2'000'000);
    const std::int64_t remNs = static_cast<std::int64_t>(std::min(in.remainingMs, kMaxSafeMs)) * 1'000'000LL;
    return {true, in.nowNs + remNs + kBottomHintDeadlineMarginNs};
}

/// 卡片展开态外部点击收起探测节拍（毫秒）。
inline constexpr std::int64_t kExpandedClickPollIntervalMs = 45;

/// 展开态外部点击轮询资格输入（纯 C++23，无 Win32 依赖）。
struct ExpandedPollInput {
    bool expanded = false;
    bool paused = false;
    bool locked = false;
    bool fullscreenSuppressed = false;
    bool manualHidden = false;
    bool cardEnabled = false;
};

/// 仅当卡片真实处于可见展开态且未被暂停、锁屏、全屏抑制、手动隐藏或禁用时，
/// 才允许武装 45ms 外部点击收起轮询。
[[nodiscard]] constexpr bool isExpandedClickPollEligible(const ExpandedPollInput& in) noexcept {
    return in.expanded &&
           !in.paused &&
           !in.locked &&
           !in.fullscreenSuppressed &&
           !in.manualHidden &&
           in.cardEnabled;
}

/// 主宿主单轮事件循环的全部活跃定时源快照（纯 C++23，无 Win32 头文件依赖）。
/// 所有时间均使用同一单调时钟的纳秒时间戳（nowNs）。
struct LoopWaitInput {
    std::int64_t nowNs = 0;

    // 动画 / 渲染节拍
    bool animationPaced = false;
    std::int64_t animationNextNs = 0;

    // 渲染失败退避重试
    bool hasRenderRetry = false;
    std::int64_t renderRetryNs = 0;

    // Explorer 重启后的托盘图标恢复重试（GetTickCount64 毫秒差值）
    bool trayRecoveryPending = false;
    std::int64_t trayRecoveryRemainingNs = 0;

    // 顶部主岛悬停展开 / 收起防抖
    bool hoverEntering = false;
    std::int64_t hoverEnterDeadlineNs = 0;
    bool hoverLeaving = false;
    std::int64_t hoverLeaveDeadlineNs = 0;

    // 隐藏微光条边缘悬停唤出 / 收回
    bool edgeEntering = false;
    std::int64_t edgeEnterDeadlineNs = 0;
    bool edgeLeaving = false;
    std::int64_t edgeLeaveDeadlineNs = 0;

    // 任务栏模式悬停展开
    bool taskbarHoverEntering = false;
    std::int64_t taskbarHoverEnterDeadlineNs = 0;

    // 侧边吸附模式悬停展开 / 收起
    bool sideHoverEntering = false;
    std::int64_t sideHoverEnterDeadlineNs = 0;
    bool sideHoverLeaving = false;
    std::int64_t sideHoverLeaveDeadlineNs = 0;

    // 音乐暂停 3 秒后自动隐藏倒计时
    bool quietHidePending = false;
    std::int64_t quietHideDeadlineNs = 0;

    // 底部 OSD 自动隐藏 (1600ms) 与隐藏后资源释放 (30s)
    bool bottomHidePending = false;
    std::int64_t bottomHideDeadlineNs = 0;
    bool bottomCleanupPending = false;
    std::int64_t bottomCleanupDeadlineNs = 0;

    // 用户正按住左键进行外部 OLE 文件拖拽（仅在 SysDragImage 活跃期间置 true）
    bool activeExternalDrag = false;
};

struct LoopWaitPlan {
    bool armWaitableTimer = false;
    /// 需要武装高分辨率 WaitableTimer 时，距离当前时间的正纳秒延迟（>= 100ns）。
    std::int64_t timerDelayNs = 0;
    /// 传入 MsgWaitForMultipleObjectsEx 的超时（毫秒）。
    /// 无论是否武装 WaitableTimer，在事件驱动模式下均为 kInfiniteWaitMs（由 WaitableTimer 或消息队列唤醒）。
    std::uint32_t msgWaitTimeoutMs = kInfiniteWaitMs;
};

namespace detail {
constexpr void considerDeadline(std::optional<std::int64_t>& earliest, bool active, std::int64_t deadlineNs) noexcept {
    if (!active) return;
    if (!earliest.has_value() || deadlineNs < *earliest) {
        earliest = deadlineNs;
    }
}
} // namespace detail

/// 纯 C++23 调度计算：根据所有真实活跃到期时间计算下次唤醒计划。
/// 空闲稳态（无动画、无防抖、无重试、无活跃拖拽）时返回 armWaitableTimer=false, msgWaitTimeoutMs=kInfiniteWaitMs，
/// 实现 0 轮询、0 CPU 闲置睡眠。
constexpr LoopWaitPlan computeLoopWaitPlan(const LoopWaitInput& in) noexcept {
    std::optional<std::int64_t> earliest;

    detail::considerDeadline(earliest, in.animationPaced, in.animationNextNs);
    detail::considerDeadline(earliest, in.hasRenderRetry, in.renderRetryNs);
    if (in.trayRecoveryPending) {
        const std::int64_t rem = std::max<std::int64_t>(0, in.trayRecoveryRemainingNs);
        detail::considerDeadline(earliest, true, in.nowNs + rem);
    }
    detail::considerDeadline(earliest, in.hoverEntering, in.hoverEnterDeadlineNs);
    detail::considerDeadline(earliest, in.hoverLeaving, in.hoverLeaveDeadlineNs);
    detail::considerDeadline(earliest, in.edgeEntering, in.edgeEnterDeadlineNs);
    detail::considerDeadline(earliest, in.edgeLeaving, in.edgeLeaveDeadlineNs);
    detail::considerDeadline(earliest, in.taskbarHoverEntering, in.taskbarHoverEnterDeadlineNs);
    detail::considerDeadline(earliest, in.sideHoverEntering, in.sideHoverEnterDeadlineNs);
    detail::considerDeadline(earliest, in.sideHoverLeaving, in.sideHoverLeaveDeadlineNs);
    detail::considerDeadline(earliest, in.quietHidePending, in.quietHideDeadlineNs);
    detail::considerDeadline(earliest, in.bottomHidePending, in.bottomHideDeadlineNs);
    detail::considerDeadline(earliest, in.bottomCleanupPending, in.bottomCleanupDeadlineNs);
    if (in.activeExternalDrag) {
        detail::considerDeadline(earliest, true, in.nowNs + kActiveDragPollIntervalNs);
    }

    LoopWaitPlan plan{};
    if (!earliest.has_value()) {
        plan.armWaitableTimer = false;
        plan.timerDelayNs = 0;
        plan.msgWaitTimeoutMs = kInfiniteWaitMs;
        return plan;
    }

    plan.armWaitableTimer = true;
    const std::int64_t deltaNs = *earliest - in.nowNs;
    // WaitableTimer 粒度为 100ns，负值表示相对时间，至少 100ns（1 tick）避免立即忙等。
    plan.timerDelayNs = std::max<std::int64_t>(100, deltaNs);
    plan.msgWaitTimeoutMs = kInfiniteWaitMs;
    return plan;
}

/// WinEvent 过滤策略：判断全屏目标窗口位置/销毁/隐藏事件是否应当唤醒全屏状态评估。
/// 仅接受 OBJID_WINDOW (0) + CHILDID_SELF (0) 且句柄严格匹配当前前台窗口或已记忆全屏触发窗口的事件，
/// 屏蔽所有无关子控件与无关进程噪声。
constexpr bool shouldAcceptScopedFullscreenEvent(
    std::uint64_t eventHwnd,
    std::int32_t idObject,
    std::int32_t idChild,
    std::uint64_t watchedForegroundHwnd,
    std::uint64_t watchedTriggerHwnd) noexcept {
    if (eventHwnd == 0 || idObject != 0 || idChild != 0) return false;
    return (watchedForegroundHwnd != 0 && eventHwnd == watchedForegroundHwnd) ||
           (watchedTriggerHwnd != 0 && eventHwnd == watchedTriggerHwnd);
}

/// 多触发窗版本：接受匹配监听窗口集合中任一有效句柄的 OBJID_WINDOW / CHILDID_SELF 事件。
constexpr bool shouldAcceptScopedFullscreenEvent(
    std::uint64_t eventHwnd,
    std::int32_t idObject,
    std::int32_t idChild,
    std::span<const std::uint64_t> watchedHwnds) noexcept {
    if (eventHwnd == 0 || idObject != 0 || idChild != 0) return false;
    for (const auto h : watchedHwnds) {
        if (h != 0 && h == eventHwnd) return true;
    }
    return false;
}

/// WinEvent 过滤策略：判断外部文件拖拽进程级钩子是否应当启用。
/// 仅在开启文件暂存架、非锁屏且当前存在外部鼠标捕获会话时才允许挂载目标进程级 SHOW/HIDE 钩子。
constexpr bool shouldMonitorDragProcess(
    bool fileShelfEnabled,
    bool sessionLocked,
    std::uint32_t capturePid,
    std::uint32_t selfPid) noexcept {
    return fileShelfEnabled && !sessionLocked && capturePid != 0 && capturePid != selfPid;
}

} // namespace island::host_idle
