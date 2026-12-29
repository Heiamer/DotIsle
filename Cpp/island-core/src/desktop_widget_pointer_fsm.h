#pragma once

#include "desktop_widget_action.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::desktop_widget {

/// 原生窗口光标决议（供 WM_SETCURSOR 映射至 IDC_ARROW / IDC_HAND）。
enum class PointerCursor : std::uint8_t {
    Arrow = 0,
    Hand = 1,
};

/// 指针交互命中目标类型。
enum class PointerTargetKind : std::uint8_t {
    None = 0,
    Action,         ///< 小组件内置动作按钮（action:<id>）
    Todo,           ///< 小组件待办勾选热区（todo:<id>）
    PluginButton,   ///< 插件扩展按钮（plugin:<id>）
    SurfaceControl, ///< 灵动岛/任务栏/侧边栏控件热区
};

/// 指针交互命中目标标识（纯 C++23，无 Win32 依赖）。
struct PointerTarget {
    PointerTargetKind kind = PointerTargetKind::None;
    int actionId = 0;
    std::string id;
    bool enabled = true;

    constexpr bool isNone() const noexcept {
        return kind == PointerTargetKind::None;
    }

    constexpr bool isInteractive() const noexcept {
        return kind != PointerTargetKind::None && enabled;
    }

    static PointerTarget none() noexcept {
        return {};
    }

    static PointerTarget action(WidgetActionId act) {
        PointerTarget t{};
        if (isValidWidgetActionId(toWidgetActionInt(act))) {
            t.kind = PointerTargetKind::Action;
            t.actionId = toWidgetActionInt(act);
            t.enabled = true;
        }
        return t;
    }

    static PointerTarget actionFromRaw(int raw) {
        if (const auto parsed = widgetActionFromInt(raw)) {
            return action(*parsed);
        }
        return {};
    }

    static PointerTarget todo(std::string todoId) {
        PointerTarget t{};
        if (!todoId.empty()) {
            t.kind = PointerTargetKind::Todo;
            t.id = std::move(todoId);
            t.enabled = true;
        }
        return t;
    }

    static PointerTarget pluginButton(std::string buttonId, bool isEnabled) {
        PointerTarget t{};
        if (!buttonId.empty()) {
            t.kind = PointerTargetKind::PluginButton;
            t.id = std::move(buttonId);
            t.enabled = isEnabled;
        }
        return t;
    }

    static PointerTarget surfaceControl(int controlId, bool isEnabled = true) {
        PointerTarget t{};
        t.kind = PointerTargetKind::SurfaceControl;
        t.actionId = controlId;
        t.enabled = isEnabled;
        return t;
    }

    /// 转为声明式渲染层使用的命中标签字符串（用于悬停/按压视觉反馈匹配）。
    std::string toHitTag() const {
        if (!isInteractive()) return {};
        switch (kind) {
        case PointerTargetKind::Action:
            if (const auto act = widgetActionFromInt(actionId)) {
                return makeWidgetActionHitTag(*act);
            }
            return {};
        case PointerTargetKind::Todo:
            return "todo:" + id;
        case PointerTargetKind::PluginButton:
            return "plugin:" + id;
        case PointerTargetKind::SurfaceControl:
        case PointerTargetKind::None:
        default:
            return {};
        }
    }

    bool operator==(const PointerTarget& other) const noexcept = default;
};

/// 桌面小组件左键交互阶段。
enum class PointerPhase : std::uint8_t {
    Idle = 0,
    PressedPendingAction, ///< 命中交互热区按下，等待释放触发或位移超阈值转拖拽
    Dragging,             ///< 正在拖拽小组件窗口（屏蔽按钮点击与按压反馈）
};

/// 系统拖拽位移阈值（对应 Win32 SM_CXDRAG / SM_CYDRAG）。
struct DragThreshold {
    int cx = 4;
    int cy = 4;

    static constexpr DragThreshold fromSystemMetrics(int smCxDrag, int smCyDrag) noexcept {
        return {
            smCxDrag > 0 ? smCxDrag : 4,
            smCyDrag > 0 ? smCyDrag : 4,
        };
    }

    constexpr bool exceeded(int startX, int startY, int curX, int curY) const noexcept {
        const std::int64_t dx = static_cast<std::int64_t>(curX) - static_cast<std::int64_t>(startX);
        const std::int64_t dy = static_cast<std::int64_t>(curY) - static_cast<std::int64_t>(startY);
        const std::int64_t absDx = dx < 0 ? -dx : dx;
        const std::int64_t absDy = dy < 0 ? -dy : dy;
        const std::int64_t tx = cx > 0 ? static_cast<std::int64_t>(cx) : 1;
        const std::int64_t ty = cy > 0 ? static_cast<std::int64_t>(cy) : 1;
        return absDx >= tx || absDy >= ty;
    }
};

/// 单次指针事件的状态机输出决议。
struct PointerStepResult {
    PointerCursor cursor = PointerCursor::Arrow;
    bool needsRepaint = false;
    bool needsTrackMouseEvent = false;
    bool shouldStartCapture = false;
    bool shouldReleaseCapture = false;
    bool beganDragging = false;
    bool finishedDragging = false;
    bool canceledDragging = false;
    std::optional<PointerTarget> triggeredTarget;
};

/// 灵动岛主窗/任务栏/侧边栏统一 WM_SETCURSOR 光标决议辅助。
constexpr PointerCursor resolveHostSurfaceCursor(bool inClientArea, bool hitInteractiveControl) noexcept {
    if (!inClientArea) {
        return PointerCursor::Arrow;
    }
    return hitInteractiveControl ? PointerCursor::Hand : PointerCursor::Arrow;
}

/// 纯 C++23 桌面小组件指针交互与拖拽阈值状态机。
/// 统一负责：
/// 1) 全表面热区组件（quickToggle / clipboard / 小号 pomodoro）轻点触发与超阈值转拖拽；
/// 2) WM_SETCURSOR 手型光标决议；
/// 3) TrackMouseEvent / WM_MOUSELEAVE / WM_CAPTURECHANGED 悬停按压状态追踪与按需置脏（同热区微移 0 唤醒）。
class DesktopWidgetPointerFsm {
public:
    PointerPhase phase() const noexcept { return phase_; }
    const PointerTarget& hoveredTarget() const noexcept { return hovered_; }
    const PointerTarget& pressedTarget() const noexcept { return pressed_; }
    bool isTrackingMouse() const noexcept { return trackingMouse_; }
    bool isDragging() const noexcept { return phase_ == PointerPhase::Dragging; }

    /// 当前应呈现悬停视觉反馈的目标（拖拽态屏蔽按钮反馈）。
    PointerTarget activeHoverVisual() const noexcept {
        if (phase_ == PointerPhase::Dragging) return {};
        return hovered_.isInteractive() ? hovered_ : PointerTarget{};
    }

    /// 当前应呈现按压视觉反馈的目标（仅在按下且光标仍位于同一目标内时激活）。
    PointerTarget activePressedVisual() const noexcept {
        if (phase_ == PointerPhase::PressedPendingAction && pressed_.isInteractive() && hovered_ == pressed_) {
            return pressed_;
        }
        return {};
    }

    /// 处理 WM_SETCURSOR 光标查询。
    PointerCursor resolveCursor(bool inClientArea, const PointerTarget& hit) const noexcept {
        if (!inClientArea || phase_ == PointerPhase::Dragging) {
            return PointerCursor::Arrow;
        }
        return hit.isInteractive() ? PointerCursor::Hand : PointerCursor::Arrow;
    }

    /// 处理 WM_LBUTTONDOWN。
    PointerStepResult onLeftButtonDown(const PointerTarget& hit, int screenX, int screenY, bool locked) {
        PointerStepResult res{};
        const PointerTarget prevHover = activeHoverVisual();
        const PointerTarget prevPressed = activePressedVisual();

        if (hit.isInteractive()) {
            phase_ = PointerPhase::PressedPendingAction;
            downScreenX_ = screenX;
            downScreenY_ = screenY;
            pressAllowedDrag_ = !locked;
            pressed_ = hit;
            hovered_ = hit;
            res.shouldStartCapture = true;
            res.cursor = PointerCursor::Hand;
        } else if (hit.isNone()) {
            // 空白背景区域：未锁定时立即进入窗口拖拽；锁定时保持 Idle
            hovered_ = {};
            pressed_ = {};
            if (!locked) {
                phase_ = PointerPhase::Dragging;
                downScreenX_ = screenX;
                downScreenY_ = screenY;
                pressAllowedDrag_ = false;
                res.beganDragging = true;
                res.shouldStartCapture = true;
            } else {
                phase_ = PointerPhase::Idle;
            }
            res.cursor = PointerCursor::Arrow;
        } else {
            // 禁用状态的插件按钮（enabled == false）：既不触发按压也不意外拖走窗口
            phase_ = PointerPhase::Idle;
            hovered_ = {};
            pressed_ = {};
            res.cursor = PointerCursor::Arrow;
        }

        res.needsRepaint = (activeHoverVisual() != prevHover) || (activePressedVisual() != prevPressed);
        return res;
    }

    /// 处理 WM_MOUSEMOVE。
    PointerStepResult onMouseMove(
        const PointerTarget& hit,
        int screenX,
        int screenY,
        bool leftButtonDown,
        bool locked,
        DragThreshold threshold) {
        PointerStepResult res{};
        const PointerTarget prevHover = activeHoverVisual();
        const PointerTarget prevPressed = activePressedVisual();

        if (!trackingMouse_) {
            trackingMouse_ = true;
            res.needsTrackMouseEvent = true;
        }

        const PointerTarget effectiveHit = hit.isInteractive() ? hit : PointerTarget{};

        if (phase_ == PointerPhase::PressedPendingAction) {
            if (!leftButtonDown) {
                // 异常场景：左键已在窗口外释放但未收到 WM_LBUTTONUP
                phase_ = PointerPhase::Idle;
                pressed_ = {};
                hovered_ = effectiveHit;
                res.shouldReleaseCapture = true;
            } else if (!locked && pressAllowedDrag_ && threshold.exceeded(downScreenX_, downScreenY_, screenX, screenY)) {
                // 达到或超过系统拖拽阈值：取消待触发动作并平滑转入窗口拖拽
                phase_ = PointerPhase::Dragging;
                pressed_ = {};
                hovered_ = {};
                pressAllowedDrag_ = false;
                res.beganDragging = true;
            } else {
                hovered_ = effectiveHit;
            }
        } else if (phase_ == PointerPhase::Dragging) {
            hovered_ = {};
            pressed_ = {};
        } else {
            hovered_ = effectiveHit;
        }

        res.cursor = resolveCursor(true, effectiveHit);
        res.needsRepaint = (activeHoverVisual() != prevHover) || (activePressedVisual() != prevPressed);
        return res;
    }

    /// 处理 WM_LBUTTONUP。
    PointerStepResult onLeftButtonUp(const PointerTarget& hit) {
        PointerStepResult res{};
        const PointerTarget prevHover = activeHoverVisual();
        const PointerTarget prevPressed = activePressedVisual();
        const PointerTarget effectiveHit = hit.isInteractive() ? hit : PointerTarget{};

        if (phase_ == PointerPhase::PressedPendingAction) {
            const PointerTarget pending = pressed_;
            phase_ = PointerPhase::Idle;
            pressed_ = {};
            hovered_ = effectiveHit;
            res.shouldReleaseCapture = true;
            if (pending.isInteractive() && effectiveHit == pending) {
                res.triggeredTarget = pending;
            }
        } else if (phase_ == PointerPhase::Dragging) {
            phase_ = PointerPhase::Idle;
            pressed_ = {};
            hovered_ = effectiveHit;
            res.shouldReleaseCapture = true;
            res.finishedDragging = true;
        } else {
            hovered_ = effectiveHit;
        }

        res.cursor = resolveCursor(true, effectiveHit);
        res.needsRepaint = (activeHoverVisual() != prevHover) || (activePressedVisual() != prevPressed);
        return res;
    }

    /// 处理 WM_MOUSELEAVE。
    PointerStepResult onMouseLeave() {
        PointerStepResult res{};
        const PointerTarget prevHover = activeHoverVisual();
        const PointerTarget prevPressed = activePressedVisual();

        trackingMouse_ = false;
        if (phase_ != PointerPhase::Dragging) {
            hovered_ = {};
        }
        res.cursor = PointerCursor::Arrow;
        res.needsRepaint = (activeHoverVisual() != prevHover) || (activePressedVisual() != prevPressed);
        return res;
    }

    /// 处理 WM_CAPTURECHANGED（焦点丢失 / Alt-Tab / 弹窗抢占捕获）。
    PointerStepResult onCaptureChanged() {
        PointerStepResult res{};
        const PointerTarget prevHover = activeHoverVisual();
        const PointerTarget prevPressed = activePressedVisual();
        const bool wasDragging = (phase_ == PointerPhase::Dragging);

        phase_ = PointerPhase::Idle;
        hovered_ = {};
        pressed_ = {};
        pressAllowedDrag_ = false;

        res.canceledDragging = wasDragging;
        res.cursor = PointerCursor::Arrow;
        res.needsRepaint = (activeHoverVisual() != prevHover) || (activePressedVisual() != prevPressed);
        return res;
    }

    /// 显式强制进入拖拽态（供外部同步状态使用）。
    PointerStepResult onForceStartDrag(int screenX, int screenY) {
        PointerStepResult res{};
        const PointerTarget prevHover = activeHoverVisual();
        const PointerTarget prevPressed = activePressedVisual();

        phase_ = PointerPhase::Dragging;
        downScreenX_ = screenX;
        downScreenY_ = screenY;
        hovered_ = {};
        pressed_ = {};
        pressAllowedDrag_ = false;

        res.beganDragging = true;
        res.cursor = PointerCursor::Arrow;
        res.needsRepaint = (activeHoverVisual() != prevHover) || (activePressedVisual() != prevPressed);
        return res;
    }

private:
    PointerPhase phase_ = PointerPhase::Idle;
    PointerTarget hovered_{};
    PointerTarget pressed_{};
    bool trackingMouse_ = false;
    int downScreenX_ = 0;
    int downScreenY_ = 0;
    bool pressAllowedDrag_ = false;
};

} // namespace island::desktop_widget
