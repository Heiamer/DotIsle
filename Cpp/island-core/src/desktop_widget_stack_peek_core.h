#pragma once

// 纯 C++23 桌面小组件「顶层速览（Quick Peek）」与「智能叠放（Smart Stack）」核心引擎（零 Win32 依赖）。

#include "desktop_widget_sync.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::desktop_widget {

/// 顶层速览退出原因（便于日志与诊断追踪）。
enum class QuickPeekExitReason : std::uint8_t {
    None = 0,
    ToggleHotkey,
    EscapeKey,
    BackdropClick,
    SessionSuspended,
    Disabled,
    FocusLost,
};

/// 顶层速览单帧对账结果：由桌面宿主在每轮快照同步末尾统一执行，避免状态机与窗口可见性脱节。
struct QuickPeekReconcilePlan {
    bool changed = false;
    bool backdropVisible = false;
    bool restoreBottomZOrder = false;
    bool promoteVisibleWidgetsTopmost = false;
};

/// 顶层速览状态机：控制所有桌面小组件在桌面底层（HWND_BOTTOM）与全窗口顶层速览（HWND_TOPMOST）之间切换。
class QuickPeekState {
public:
    static constexpr float kActiveBackdropAlpha = 0.28f;
    static constexpr std::uint64_t kToggleDebounceMs = 120ULL;

    [[nodiscard]] bool isActive() const noexcept { return active_; }
    [[nodiscard]] bool wantsTopmost() const noexcept { return active_; }
    [[nodiscard]] bool bypassOcclusionSleep() const noexcept { return active_; }
    [[nodiscard]] float backdropAlpha() const noexcept { return active_ ? kActiveBackdropAlpha : 0.0f; }
    [[nodiscard]] QuickPeekExitReason lastExitReason() const noexcept { return lastExitReason_; }
    [[nodiscard]] std::uint64_t seenPulseSeq() const noexcept { return seenPulseSeq_; }
    [[nodiscard]] bool pulseBaselineInitialized() const noexcept { return pulseBaselineInitialized_; }

    /// 显式记录启动/重连首帧的脉冲基线，避免把历史已触发过的脉冲误判为新按下的热键。
    void seedExternalPulse(std::uint64_t pulseSeq) noexcept {
        seenPulseSeq_ = pulseSeq;
        pulseBaselineInitialized_ = true;
    }

    bool enter(std::uint64_t nowMs) noexcept {
        if (active_) return false;
        active_ = true;
        enteredAtMs_ = nowMs;
        lastTransitionMs_ = nowMs;
        lastExitReason_ = QuickPeekExitReason::None;
        return true;
    }

    bool exit(QuickPeekExitReason reason, std::uint64_t nowMs) noexcept {
        if (!active_) return false;
        active_ = false;
        lastTransitionMs_ = nowMs;
        lastExitReason_ = reason;
        return true;
    }

    bool toggle(std::uint64_t nowMs) noexcept {
        if (lastTransitionMs_ > 0ULL && nowMs >= lastTransitionMs_ &&
            (nowMs - lastTransitionMs_) < kToggleDebounceMs) {
            return false;
        }
        if (active_) {
            return exit(QuickPeekExitReason::ToggleHotkey, nowMs);
        }
        return enter(nowMs);
    }

    /// 消费来自内核快照的顶层速览脉冲序号，保证每次热键或 IPC 触发只翻转一次状态。
    /// 首帧仅吸收快照中的历史脉冲基线而不误弹全屏遮罩。
    bool applyExternalPulse(std::uint64_t pulseSeq, std::uint64_t nowMs) noexcept {
        if (!pulseBaselineInitialized_) {
            seenPulseSeq_ = pulseSeq;
            pulseBaselineInitialized_ = true;
            return false;
        }
        if (pulseSeq == 0ULL || pulseSeq == seenPulseSeq_) return false;
        seenPulseSeq_ = pulseSeq;
        if (active_) {
            return exit(QuickPeekExitReason::ToggleHotkey, nowMs);
        }
        return enter(nowMs);
    }

    bool onEscapeKey(std::uint64_t nowMs) noexcept {
        return exit(QuickPeekExitReason::EscapeKey, nowMs);
    }

    bool onBackdropClick(std::uint64_t nowMs) noexcept {
        return exit(QuickPeekExitReason::BackdropClick, nowMs);
    }

    bool onSessionSuspended(std::uint64_t nowMs) noexcept {
        return exit(QuickPeekExitReason::SessionSuspended, nowMs);
    }

    bool onFocusLost(std::uint64_t nowMs) noexcept {
        return exit(QuickPeekExitReason::FocusLost, nowMs);
    }

    bool onWidgetSystemDisabled(std::uint64_t nowMs) noexcept {
        return exit(QuickPeekExitReason::Disabled, nowMs);
    }

private:
    bool active_ = false;
    bool pulseBaselineInitialized_ = false;
    std::uint64_t enteredAtMs_ = 0ULL;
    std::uint64_t lastTransitionMs_ = 0ULL;
    std::uint64_t seenPulseSeq_ = 0ULL;
    QuickPeekExitReason lastExitReason_ = QuickPeekExitReason::None;
};

/// 单帧对账函数：在禁用小组件系统、无可见组件、历史脉冲基线吸收、或速览态叠放翻页/新组件出现时统一收口遮罩与 Z 序。
[[nodiscard]] inline QuickPeekReconcilePlan reconcileQuickPeekFrame(
    QuickPeekState& state,
    bool widgetSystemEnabled,
    std::size_t visibleWidgetCount,
    std::uint64_t pulseSeq,
    std::uint64_t nowMs,
    bool hasNewlyVisibleWidget = false) noexcept {
    QuickPeekReconcilePlan plan{};
    if (!widgetSystemEnabled || visibleWidgetCount == 0u) {
        // 即使当前关闭/无组件，也更新脉冲基线，避免重新开启后被旧脉冲误触发
        if (!state.pulseBaselineInitialized()) {
            state.seedExternalPulse(pulseSeq);
        } else if (pulseSeq > state.seenPulseSeq()) {
            state.seedExternalPulse(pulseSeq);
        }
        if (state.onWidgetSystemDisabled(nowMs)) {
            plan.changed = true;
            plan.backdropVisible = false;
            plan.restoreBottomZOrder = true;
        }
        return plan;
    }

    const bool toggled = state.applyExternalPulse(pulseSeq, nowMs);
    if (toggled) {
        plan.changed = true;
        plan.backdropVisible = state.isActive();
        plan.restoreBottomZOrder = !state.isActive();
        plan.promoteVisibleWidgetsTopmost = state.isActive();
        return plan;
    }

    plan.backdropVisible = state.isActive();
    if (state.isActive() && hasNewlyVisibleWidget) {
        plan.promoteVisibleWidgetsTopmost = true;
    }
    return plan;
}

/// 拖动叠放候选组件描述。
struct StackDragCandidate {
    std::string id;
    std::string size;
    std::string stackId;
    int stackOrder = 0;
    RectInt bounds{};
    bool visible = true;
    bool locked = false;
};

/// 拖动叠放命中结果。
struct StackDropMatch {
    std::string targetId;
    std::string stackId;
    int targetOrder = 0;
    int nextOrder = 1;
    RectInt targetBounds{};
    float overlapRatio = 0.0f;
    bool creatingNewStack = false;
};

/// 计算两个矩形相交面积。
[[nodiscard]] constexpr std::int64_t rectIntersectionArea(const RectInt& a, const RectInt& b) noexcept {
    if (!a.valid() || !b.valid()) return 0;
    const int ix0 = std::max(a.left, b.left);
    const int iy0 = std::max(a.top, b.top);
    const int ix1 = std::min(a.right, b.right);
    const int iy1 = std::min(a.bottom, b.bottom);
    if (ix1 <= ix0 || iy1 <= iy0) return 0;
    return static_cast<std::int64_t>(ix1 - ix0) * static_cast<std::int64_t>(iy1 - iy0);
}

/// 判定拖动中的小组件是否应当与某个同尺寸可见组件合并为智能叠放组。
/// 规则：
/// - 仅匹配同尺寸（size 一致）、可见、未锁定且非自身的目标组件；
/// - 重叠面积占拖动组件面积比例 >= minOverlapRatio（默认 42%），或拖动中心落入目标核心 65% 区域内；
/// - 优先选择重叠比例最高的候选组件，并自动分配复用/新建的 stackId 与递增 stackOrder。
[[nodiscard]] inline std::optional<StackDropMatch> findStackDropTarget(
    std::string_view draggedId,
    std::string_view draggedSize,
    const RectInt& draggedBounds,
    const std::vector<StackDragCandidate>& candidates,
    float minOverlapRatio = 0.42f) {
    if (draggedId.empty() || draggedSize.empty() || !draggedBounds.valid()) {
        return std::nullopt;
    }
    const std::int64_t draggedArea =
        static_cast<std::int64_t>(draggedBounds.width()) * static_cast<std::int64_t>(draggedBounds.height());
    if (draggedArea <= 0) return std::nullopt;

    const int centerX = draggedBounds.left + draggedBounds.width() / 2;
    const int centerY = draggedBounds.top + draggedBounds.height() / 2;

    std::unordered_map<std::string, int> maxOrderByStack;
    for (const auto& c : candidates) {
        if (!c.stackId.empty()) {
            auto it = maxOrderByStack.find(c.stackId);
            if (it == maxOrderByStack.end() || c.stackOrder > it->second) {
                maxOrderByStack[c.stackId] = c.stackOrder;
            }
        }
    }

    std::optional<StackDropMatch> best;
    for (const auto& c : candidates) {
        if (!c.visible || c.locked || c.id.empty() || c.id == draggedId) continue;
        if (c.size != draggedSize || !c.bounds.valid()) continue;

        const std::int64_t inter = rectIntersectionArea(draggedBounds, c.bounds);
        if (inter <= 0) continue;
        const float ratio = static_cast<float>(inter) / static_cast<float>(draggedArea);

        const int marginX = std::max(1, c.bounds.width() / 6);
        const int marginY = std::max(1, c.bounds.height() / 6);
        const RectInt coreRect{
            c.bounds.left + marginX,
            c.bounds.top + marginY,
            c.bounds.right - marginX,
            c.bounds.bottom - marginY,
        };
        const bool centerInCore = coreRect.valid() && coreRect.containsPoint(centerX, centerY);

        if (ratio < minOverlapRatio && !centerInCore) continue;
        if (best && ratio <= best->overlapRatio) continue;

        StackDropMatch m{};
        m.targetId = c.id;
        m.targetBounds = c.bounds;
        m.overlapRatio = ratio;
        if (c.stackId.empty()) {
            m.stackId = "stack-" + c.id;
            m.targetOrder = 0;
            m.nextOrder = 1;
            m.creatingNewStack = true;
        } else {
            m.stackId = c.stackId;
            m.targetOrder = c.stackOrder;
            const auto it = maxOrderByStack.find(c.stackId);
            m.nextOrder = (it != maxOrderByStack.end() ? it->second : c.stackOrder) + 1;
            m.creatingNewStack = false;
        }
        best = std::move(m);
    }
    return best;
}

/// 叠放翻页步进结果。
struct StackStepResult {
    bool changed = false;
    std::string nextActiveId;
    int nextIndex = 0;
    int stackSize = 0;
};

/// 在有序叠放成员列表中按方向（+1 下一张，-1 上一张）循环切换当前可见卡片。
[[nodiscard]] inline StackStepResult stepSmartStackActive(
    const std::vector<std::string>& orderedMemberIds,
    std::string_view currentActiveId,
    int stepDelta) {
    StackStepResult res{};
    res.stackSize = static_cast<int>(orderedMemberIds.size());
    if (res.stackSize < 2 || stepDelta == 0) {
        if (!orderedMemberIds.empty()) {
            res.nextActiveId = orderedMemberIds.front();
        }
        return res;
    }

    int curIdx = 0;
    for (int i = 0; i < res.stackSize; ++i) {
        if (orderedMemberIds[static_cast<std::size_t>(i)] == currentActiveId) {
            curIdx = i;
            break;
        }
    }
    const int dir = stepDelta > 0 ? 1 : -1;
    const int nextIdx = (curIdx + dir + res.stackSize) % res.stackSize;
    res.changed = (nextIdx != curIdx);
    res.nextIndex = nextIdx;
    res.nextActiveId = orderedMemberIds[static_cast<std::size_t>(nextIdx)];
    return res;
}

/// 滚轮防抖与高精度触控板累加器（每个叠放组独立维护，防止轻滑一次连跳多页）。
class SmartStackWheelController {
public:
    static constexpr int kWheelNotch = 120;
    static constexpr std::uint64_t kCooldownMs = 110ULL;

    /// 消费一次 WM_MOUSEWHEEL delta（向上为正，向下为负）。
    /// 返回 -1（上一张）、+1（下一张）或 0（尚未达阈值或仍在冷却期内）。
    int consumeWheel(const std::string& stackId, int wheelDelta, std::uint64_t nowMs) {
        if (stackId.empty() || wheelDelta == 0) return 0;
        auto& st = states_[stackId];
        if (st.lastStepMs > 0ULL && nowMs >= st.lastStepMs && (nowMs - st.lastStepMs) < kCooldownMs) {
            return 0;
        }
        // 反向滚动时清空残留小数累积量，提高转向跟手度
        if ((st.accumDelta > 0 && wheelDelta < 0) || (st.accumDelta < 0 && wheelDelta > 0)) {
            st.accumDelta = 0;
        }
        st.accumDelta += wheelDelta;
        if (std::abs(st.accumDelta) < kWheelNotch) {
            return 0;
        }
        // 向下滚（wheelDelta < 0）切换下一张（+1），向上滚（wheelDelta > 0）切换上一张（-1）
        const int step = st.accumDelta < 0 ? 1 : -1;
        st.accumDelta = 0;
        st.lastStepMs = nowMs;
        return step;
    }

    void clear(const std::string& stackId) {
        states_.erase(stackId);
    }

private:
    struct State {
        int accumDelta = 0;
        std::uint64_t lastStepMs = 0ULL;
    };
    std::unordered_map<std::string, State> states_;
};

/// 智能叠放上下文信号（全部来自真实系统/会话快照，严禁虚构读数）。
struct SmartStackContext {
    bool musicPlaying = false;
    bool aiWaitingApproval = false;
    bool aiActive = false;
    bool focusRunning = false;
    int meetingSoonMinutes = -1; ///< < 0 表示无即将开始的会议；0..15 表示会议临近或进行中
    bool weatherAlert = false;   ///< 雷暴/大雨/暴雪等恶劣天气码
};

/// 叠放成员候选（用于上下文智能轮换打分）。
struct SmartStackAutoCandidate {
    std::string id;
    std::string kind;
    int stackOrder = 0;
};

/// 计算单个组件种类在当前实时上下文中的相关性得分（0 表示无特定上下文触发）。
[[nodiscard]] constexpr int scoreWidgetKindForContext(
    std::string_view kind,
    const SmartStackContext& ctx) noexcept {
    if (ctx.aiWaitingApproval && (kind == "aiAgentBoard" || kind == "aiQuota")) {
        return 100;
    }
    if (ctx.meetingSoonMinutes >= 0 && ctx.meetingSoonMinutes <= 15 &&
        (kind == "schedule" || kind == "calendar" || kind == "today" || kind == "miniCalendar")) {
        return 92;
    }
    if (ctx.focusRunning && (kind == "focus" || kind == "pomodoro" || kind == "focusStats")) {
        return 84;
    }
    if (ctx.musicPlaying && (kind == "music" || kind == "vinylRecord")) {
        return 76;
    }
    if (ctx.aiActive && (kind == "aiAgentBoard" || kind == "aiQuota")) {
        return 72;
    }
    if (ctx.weatherAlert && (kind == "weather" || kind == "weatherForecast")) {
        return 68;
    }
    return 0;
}

/// 智能叠放上下文自动轮换决策器：
/// - 若用户在 manualOverrideHoldMs（默认 120 秒）内手动滚轮切换过该叠放组，则保持用户选择不被抢占；
/// - 否则选取相关性得分最高的成员；若得分均为 0，返回 std::nullopt（沿用默认/上次激活项）。
[[nodiscard]] inline std::optional<std::string> selectSmartStackAutoActive(
    const std::vector<SmartStackAutoCandidate>& members,
    const SmartStackContext& ctx,
    std::uint64_t nowMs,
    std::uint64_t lastManualSwitchMs = 0ULL,
    std::uint64_t manualOverrideHoldMs = 120'000ULL) {
    if (members.size() < 2) return std::nullopt;
    if (lastManualSwitchMs > 0ULL && nowMs >= lastManualSwitchMs &&
        (nowMs - lastManualSwitchMs) < manualOverrideHoldMs) {
        return std::nullopt;
    }

    int bestScore = 0;
    int bestOrder = 0;
    std::string bestId;
    for (const auto& m : members) {
        const int score = scoreWidgetKindForContext(m.kind, ctx);
        if (score <= 0) continue;
        if (score > bestScore ||
            (score == bestScore && (m.stackOrder < bestOrder || (m.stackOrder == bestOrder && m.id < bestId)))) {
            bestScore = score;
            bestOrder = m.stackOrder;
            bestId = m.id;
        }
    }
    if (bestScore <= 0 || bestId.empty()) return std::nullopt;
    return bestId;
}

/// 叠放感知整理输入项。
struct StackArrangeItem {
    std::string id;
    std::string stackId;
    bool visible = true;
    bool locked = false;
    int widthPx = 0;
    int heightPx = 0;
};

/// 叠放感知整理规划：
/// - 独立组件与每个叠放组的代表项（优先取当前可见成员）各占 1 个碰撞槽；
/// - 叠放组内所有非代表成员统一跟随代表项的最终坐标（followTargetId），避免整理把同组拆散或错位。
struct StackArrangePlan {
    std::vector<std::string> lockedRepresentativeIds;
    std::vector<std::string> movableRepresentativeIds;
    std::unordered_map<std::string, std::string> followerToRepresentative;
};

[[nodiscard]] inline StackArrangePlan planStackAwareArrange(
    const std::vector<StackArrangeItem>& items) {
    StackArrangePlan plan{};
    std::unordered_map<std::string, std::vector<std::size_t>> byStack;
    std::vector<std::string> stackOrderKeys;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        if (it.id.empty()) continue;
        if (it.stackId.empty()) {
            if (it.locked) {
                plan.lockedRepresentativeIds.push_back(it.id);
            } else {
                plan.movableRepresentativeIds.push_back(it.id);
            }
        } else {
            if (!byStack.contains(it.stackId)) {
                stackOrderKeys.push_back(it.stackId);
            }
            byStack[it.stackId].push_back(i);
        }
    }

    for (const auto& sid : stackOrderKeys) {
        const auto& indices = byStack[sid];
        if (indices.empty()) continue;
        std::size_t repIdx = indices.front();
        bool anyLocked = false;
        for (std::size_t idx : indices) {
            if (items[idx].locked) anyLocked = true;
            if (items[idx].visible) {
                repIdx = idx;
                break;
            }
        }
        // 确保检查所有成员的 locked 状态（即使提前命中了 visible 成员）
        for (std::size_t idx : indices) {
            if (items[idx].locked) {
                anyLocked = true;
                break;
            }
        }
        const std::string& repId = items[repIdx].id;
        if (anyLocked) {
            plan.lockedRepresentativeIds.push_back(repId);
        } else {
            plan.movableRepresentativeIds.push_back(repId);
        }
        for (std::size_t idx : indices) {
            if (idx != repIdx) {
                plan.followerToRepresentative[items[idx].id] = repId;
            }
        }
    }
    return plan;
}

/// 纯 C++23 判定指定小组件种类是否支持目标尺寸（与 desktop_bridge::supportsLargeWidget 同源）。
[[nodiscard]] constexpr bool widgetKindSupportsSize(
    std::string_view kind,
    std::string_view targetSize) noexcept {
    if (targetSize != "large" && targetSize != "4x4" && targetSize != "Large") {
        return true;
    }
    return kind == "clock" || kind == "calendar" || kind == "weather" || kind == "music" ||
           kind == "system" || kind == "systemPro" || kind == "todos" || kind == "note" ||
           kind == "worldClock" || kind == "aiQuota" || kind == "photoFrame" ||
           kind == "appFolder" || kind == "plugin" || kind == "glassClock" ||
           kind == "lunarCalendar" || kind == "moonPhase" || kind == "vinylRecord" ||
           kind == "weatherForecast" || kind == "polaroidMemories" ||
           kind == "aiAgentBoard" || kind == "flipClock" || kind == "declarative";
}

struct StackSizeMember {
    std::string id;
    std::string kind;
    std::string stackId;
};

struct StackSizeChangePlan {
    bool syncAllMembers = false;
    bool ungroupTarget = false;
    std::vector<std::string> syncedMemberIds;
};

/// 叠放组成员修改尺寸时的同尺寸一致性规划：
/// - 若同叠放组内所有成员均支持 targetSize，则整组同步切换尺寸，保持叠放几何一致；
/// - 若存在成员不支持 targetSize（例如不支持 large），则自动将目标组件移出当前叠放（清空 stackId/stackOrder），避免大小卡混叠。
[[nodiscard]] inline StackSizeChangePlan planStackSizeChange(
    const std::vector<StackSizeMember>& allWidgets,
    std::string_view targetId,
    std::string_view targetStackId,
    std::string_view targetSize) {
    StackSizeChangePlan plan{};
    if (targetId.empty() || targetStackId.empty() || targetSize.empty()) {
        return plan;
    }
    std::vector<std::string> groupIds;
    bool allSupport = true;
    for (const auto& w : allWidgets) {
        if (w.stackId != targetStackId) continue;
        groupIds.push_back(w.id);
        if (!widgetKindSupportsSize(w.kind, targetSize)) {
            allSupport = false;
        }
    }
    if (groupIds.size() <= 1u) {
        return plan;
    }
    if (allSupport) {
        plan.syncAllMembers = true;
        plan.syncedMemberIds = std::move(groupIds);
    } else {
        plan.ungroupTarget = true;
    }
    return plan;
}

/// 隐藏或叠放切页时统一复位组件悬停追光状态，防止再次切回时残留悬停高亮。
struct WidgetHoverState {
    bool hovered = false;
    bool trackingMouse = false;
    float cursorNormX = 0.5f;
    float cursorNormY = 0.5f;
};

constexpr void resetWidgetHoverState(WidgetHoverState& st) noexcept {
    st.hovered = false;
    st.trackingMouse = false;
    st.cursorNormX = 0.5f;
    st.cursorNormY = 0.5f;
}

} // namespace island::desktop_widget
