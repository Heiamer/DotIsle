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
    bool applyExternalPulse(std::uint64_t pulseSeq, std::uint64_t nowMs) noexcept {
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

private:
    bool active_ = false;
    std::uint64_t enteredAtMs_ = 0ULL;
    std::uint64_t lastTransitionMs_ = 0ULL;
    std::uint64_t seenPulseSeq_ = 0ULL;
    QuickPeekExitReason lastExitReason_ = QuickPeekExitReason::None;
};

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

/// 校验两个组件是否允许合并为同尺寸智能叠放。
[[nodiscard]] inline bool canMergeIntoStack(
    std::string_view sourceId,
    std::string_view sourceSize,
    std::string_view targetId,
    std::string_view targetSize,
    bool targetLocked = false) noexcept {
    if (sourceId.empty() || targetId.empty() || sourceId == targetId) return false;
    if (sourceSize.empty() || targetSize.empty() || sourceSize != targetSize) return false;
    if (targetLocked) return false;
    return true;
}

/// 叠放成员顺序更新项。
struct StackOrderUpdate {
    std::string id;
    int stackOrder = 0;
};

/// 在同叠放组成员列表中上移（delta < 0）或下移（delta > 0）指定成员顺序，返回规范化后的连续顺序。
[[nodiscard]] inline std::vector<StackOrderUpdate> reorderStackMembers(
    std::vector<SmartStackAutoCandidate> members,
    std::string_view memberId,
    int delta) {
    if (members.size() < 2 || memberId.empty() || delta == 0) return {};
    std::sort(members.begin(), members.end(), [](const SmartStackAutoCandidate& a, const SmartStackAutoCandidate& b) {
        if (a.stackOrder != b.stackOrder) return a.stackOrder < b.stackOrder;
        return a.id < b.id;
    });
    int idx = -1;
    for (int i = 0; i < static_cast<int>(members.size()); ++i) {
        if (members[static_cast<std::size_t>(i)].id == memberId) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return {};
    const int nextIdx = std::clamp(idx + (delta > 0 ? 1 : -1), 0, static_cast<int>(members.size()) - 1);
    if (nextIdx == idx) return {};
    std::swap(members[static_cast<std::size_t>(idx)], members[static_cast<std::size_t>(nextIdx)]);
    std::vector<StackOrderUpdate> out;
    out.reserve(members.size());
    for (int i = 0; i < static_cast<int>(members.size()); ++i) {
        out.push_back(StackOrderUpdate{members[static_cast<std::size_t>(i)].id, i});
    }
    return out;
}

/// 智能叠放上下文自动轮换决策器：
/// - 当 smartRotateEnabled 为 false（组级或全局关闭智能轮换）时直接返回 std::nullopt；
/// - 若用户在 manualOverrideHoldMs（默认 120 秒）内手动滚轮切换过该叠放组，则保持用户选择不被抢占；
/// - 否则选取相关性得分最高的成员；若得分均为 0，返回 std::nullopt（沿用默认/上次激活项）。
[[nodiscard]] inline std::optional<std::string> selectSmartStackAutoActive(
    const std::vector<SmartStackAutoCandidate>& members,
    const SmartStackContext& ctx,
    std::uint64_t nowMs,
    std::uint64_t lastManualSwitchMs = 0ULL,
    std::uint64_t manualOverrideHoldMs = 120'000ULL,
    bool smartRotateEnabled = true) {
    if (!smartRotateEnabled) return std::nullopt;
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

} // namespace island::desktop_widget
