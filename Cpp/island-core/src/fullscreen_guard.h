#pragma once
#include <cstdint>

namespace island::fullscreen {

using WindowHandle = std::uint64_t;
using MonitorId = std::uint64_t;

/// 抽象屏幕矩形（纯 C++23，无 Win32 头文件依赖）。
struct Rect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    constexpr bool valid() const noexcept {
        return right > left && bottom > top;
    }
};

/// 窗口身份分类，用于区分全屏目标窗口与允许临时抢焦而不退出免打扰的窗口。
enum class WindowRole : std::uint8_t {
    NormalApp = 0,    ///< 常规第三方应用窗口（全屏游戏/视频或普通非全屏窗口）
    DotIsleSelf,      ///< DotIsle 自身窗口（主岛、副屏岛、任务栏微条、侧边停靠、快捷面板等）
    ControlCenter,    ///< DotIsle 控制中心窗口
    SystemTransient,  ///< 系统临时浮层、托盘弹窗、任务栏/开始菜单等
    DesktopShell,     ///< 桌面背景壳层（不可触发全屏免打扰）
};

/// 单个窗口的采集快照（由 Win32 壳层或跨平台单元测试提供）。
struct WindowSnapshot {
    WindowHandle handle = 0;          ///< 抽象窗口句柄（0 表示无效或无前景窗口）
    MonitorId monitor = 0;            ///< 窗口所在显示器标识（0 表示未知）
    bool exists = false;              ///< 窗口是否仍存在（IsWindow）
    bool visible = false;             ///< 窗口是否可见（IsWindowVisible）
    bool minimized = false;           ///< 窗口是否最小化（IsIconic）
    bool captionedMaximized = false;  ///< 是否为带标题栏的普通最大化窗口
    Rect bounds{};                    ///< 窗口屏幕坐标矩形
    WindowRole role = WindowRole::NormalApp;
};

/// 单次全屏免打扰状态评估输入。
struct EvaluationInput {
    bool enabled = true;               ///< 全屏免打扰开关（如 HideIslandWhenFullscreen）
    MonitorId islandMonitor = 0;       ///< 小岛当前所在显示器标识
    Rect islandMonitorBounds{};        ///< 小岛所在显示器的完整屏幕矩形
    std::int32_t coverTolerancePx = 2; ///< 全屏覆盖判定容差（像素，默认 2px）
    WindowSnapshot foreground{};       ///< 当前前台窗口实时快照
    WindowSnapshot remembered{};       ///< 已记忆触发窗口的实时状态快照
};

/// 状态机迁移与维持原因（用于诊断日志与单元测试精确断言）。
enum class TransitionReason : std::uint8_t {
    Inactive = 0,                 ///< 未处于全屏免打扰
    DisabledByConfig,             ///< 配置关闭全屏免打扰，立即清空记忆状态
    EnteredFromForeground,        ///< 前台窗口触发全屏免打扰并记录句柄
    SwitchedFullscreenTarget,     ///< 切换到同显示器另一全屏窗口，平滑更新记忆句柄
    HeldSameTarget,               ///< 前台仍是同一记忆全屏窗口，维持免打扰
    HeldTransientFocus,           ///< 焦点短暂切至小岛/控制中心/系统临时弹窗，记忆窗口仍全屏，维持免打扰
    HeldOtherMonitorFocus,        ///< 焦点切至其他显示器，本显示器记忆窗口仍全屏，维持免打扰
    ExitedTargetInvalid,          ///< 记忆窗口已最小化、隐藏或销毁，退出免打扰
    ExitedTargetNotFullscreen,    ///< 记忆窗口退出全屏尺寸或移离目标显示器，退出免打扰
    ExitedReplacedByNormalWindow, ///< 同显示器被常规非全屏前台窗口替代，退出免打扰
};

/// 单次评估结果。
struct EvaluationResult {
    bool active = false;
    WindowHandle triggerWindow = 0;
    MonitorId triggerMonitor = 0;
    TransitionReason reason = TransitionReason::Inactive;
};

/// 判断窗口矩形是否覆盖目标显示器矩形（支持容差像素）。
constexpr bool coversMonitor(Rect bounds, Rect monitor, std::int32_t tolerancePx = 2) noexcept {
    if (!bounds.valid() || !monitor.valid()) return false;
    const std::int32_t tol = tolerancePx < 0 ? 0 : tolerancePx;
    return bounds.left <= monitor.left + tol &&
           bounds.top <= monitor.top + tol &&
           bounds.right >= monitor.right - tol &&
           bounds.bottom >= monitor.bottom - tol;
}

/// 判断窗口角色是否属于允许短暂抢焦而不打断全屏免打扰的临时/自身窗口。
constexpr bool isTransientFocusRole(WindowRole role) noexcept {
    return role == WindowRole::DotIsleSelf ||
           role == WindowRole::ControlCenter ||
           role == WindowRole::SystemTransient;
}

/// 判断给定窗口快照是否在目标显示器上满足全屏免打扰触发/维持条件。
constexpr bool isEligibleFullscreenWindow(
    const WindowSnapshot& win,
    MonitorId targetMonitor,
    Rect targetMonitorBounds,
    std::int32_t tolerancePx = 2) noexcept {
    if (win.handle == 0 || !win.exists || !win.visible || win.minimized) return false;
    if (win.role != WindowRole::NormalApp || win.captionedMaximized) return false;
    if (targetMonitor != 0 && win.monitor != targetMonitor) return false;
    return coversMonitor(win.bounds, targetMonitorBounds, tolerancePx);
}

/// 全屏/游戏免打扰触发窗口记忆状态机（纯 C++23，无平台依赖）。
class FullscreenGuard {
public:
    constexpr void reset() noexcept {
        triggerWindow_ = 0;
        triggerMonitor_ = 0;
    }

    constexpr bool active() const noexcept {
        return triggerWindow_ != 0;
    }

    constexpr WindowHandle triggerWindow() const noexcept {
        return triggerWindow_;
    }

    constexpr MonitorId triggerMonitor() const noexcept {
        return triggerMonitor_;
    }

    constexpr EvaluationResult evaluate(const EvaluationInput& in) noexcept {
        if (!in.enabled) {
            reset();
            return EvaluationResult{false, 0, 0, TransitionReason::DisabledByConfig};
        }

        // 1. 优先检查当前前台窗口是否满足本显示器全屏条件
        if (isEligibleFullscreenWindow(in.foreground, in.islandMonitor, in.islandMonitorBounds, in.coverTolerancePx)) {
            const WindowHandle prev = triggerWindow_;
            triggerWindow_ = in.foreground.handle;
            triggerMonitor_ = in.islandMonitor != 0 ? in.islandMonitor : in.foreground.monitor;
            const TransitionReason reason = (prev == 0)
                ? TransitionReason::EnteredFromForeground
                : (prev == triggerWindow_ ? TransitionReason::HeldSameTarget : TransitionReason::SwitchedFullscreenTarget);
            return EvaluationResult{true, triggerWindow_, triggerMonitor_, reason};
        }

        // 2. 当前未记忆任何全屏窗口，且前台也不是全屏窗口 -> 保持非免打扰
        if (triggerWindow_ == 0) {
            return EvaluationResult{false, 0, 0, TransitionReason::Inactive};
        }

        // 3. 持续校验已记忆触发窗口的实时存活与全屏状态
        if (in.remembered.handle != triggerWindow_ ||
            !in.remembered.exists ||
            !in.remembered.visible ||
            in.remembered.minimized) {
            reset();
            return EvaluationResult{false, 0, 0, TransitionReason::ExitedTargetInvalid};
        }

        if (!isEligibleFullscreenWindow(in.remembered, in.islandMonitor, in.islandMonitorBounds, in.coverTolerancePx)) {
            reset();
            return EvaluationResult{false, 0, 0, TransitionReason::ExitedTargetNotFullscreen};
        }

        // 同步更新记录的显示器标识
        if (in.islandMonitor != 0) {
            triggerMonitor_ = in.islandMonitor;
        }

        // 4. 记忆窗口依然处于全屏状态，根据当前前台窗口决定维持或退出
        if (in.foreground.handle == 0 || isTransientFocusRole(in.foreground.role)) {
            return EvaluationResult{true, triggerWindow_, triggerMonitor_, TransitionReason::HeldTransientFocus};
        }

        // 前台焦点位于另一台显示器上时，本显示器的全屏窗口并未被遮挡，继续维持免打扰
        if (in.islandMonitor != 0 && in.foreground.monitor != 0 && in.foreground.monitor != in.islandMonitor) {
            return EvaluationResult{true, triggerWindow_, triggerMonitor_, TransitionReason::HeldOtherMonitorFocus};
        }

        // 同显示器被其他常规非全屏窗口或桌面壳层替代 -> 退出全屏免打扰并清空记忆
        reset();
        return EvaluationResult{false, 0, 0, TransitionReason::ExitedReplacedByNormalWindow};
    }

private:
    WindowHandle triggerWindow_ = 0;
    MonitorId triggerMonitor_ = 0;
};

} // namespace island::fullscreen
