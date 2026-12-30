#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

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
    NormalApp = 0,    ///< 常规第三方应用窗口（全屏游戏/视频、UWP 应用或普通非全屏窗口）
    DotIsleSelf,      ///< DotIsle 自身窗口（主岛、副屏岛、任务栏微条、侧边停靠、快捷面板等）
    ControlCenter,    ///< DotIsle 控制中心窗口
    SystemTransient,  ///< 系统临时浮层、托盘弹窗、任务栏/开始菜单/搜索浮层等
    DesktopShell,     ///< 桌面背景壳层（不可触发全屏免打扰）
};

/// 单个窗口的采集快照（由 Win32 壳层或跨平台单元测试提供）。
struct WindowSnapshot {
    WindowHandle handle = 0;          ///< 抽象窗口句柄（0 表示无效或无前景窗口）
    MonitorId monitor = 0;            ///< 窗口所在显示器标识（0 表示未知）
    std::uint32_t processId = 0;      ///< 窗口所属进程 PID（0 表示未知，用于防 HWND 复用）
    std::uint64_t processCreateTime = 0; ///< 进程创建时间（FILETIME 64位值，0 表示未知，用于防 HWND 复用）
    bool exists = false;              ///< 窗口是否仍存在（IsWindow）
    bool visible = false;             ///< 窗口是否可见（IsWindowVisible）
    bool minimized = false;           ///< 窗口是否最小化（IsIconic）
    bool cloaked = false;             ///< 窗口是否被 DWM 隐藏（DWMWA_CLOAKED != 0，如另一虚拟桌面或挂起 UWP）
    bool captionedMaximized = false;  ///< 是否为带标题栏的普通最大化窗口
    Rect bounds{};                    ///< 窗口屏幕坐标矩形
    WindowRole role = WindowRole::NormalApp;
    std::wstring processFileName;     ///< 窗口所属进程文件名（如 "msedge.exe"，用于全屏白名单）
};

/// 单次全屏免打扰状态评估输入。
struct EvaluationInput {
    bool enabled = true;               ///< 全屏免打扰开关（如 HideIslandWhenFullscreen）
    MonitorId islandMonitor = 0;       ///< 小岛当前所在显示器标识
    Rect islandMonitorBounds{};        ///< 小岛所在显示器的完整屏幕矩形
    std::int32_t coverTolerancePx = 2; ///< 全屏覆盖判定容差（像素，默认 2px）
    WindowSnapshot foreground{};       ///< 当前前台窗口实时快照
    WindowSnapshot remembered{};       ///< 已记忆触发窗口的实时状态快照
    std::span<const std::wstring> allowedProcesses{}; ///< 全屏免打扰白名单进程（命中时保持灵动岛可见）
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
    ExitedTargetInvalid,          ///< 记忆窗口已最小化、隐藏、被 DWM cloak、销毁或句柄被其他进程复用，退出免打扰
    ExitedTargetNotFullscreen,    ///< 记忆窗口退出全屏尺寸或移离目标显示器，退出免打扰
    ExitedReplacedByNormalWindow, ///< 同显示器被常规非全屏前台窗口替代，退出免打扰
    EnteredFromZOrderBaseline,    ///< 冷启动/重置 Z 序基线扫描发现非前台全屏窗口并建立记忆
};

/// 单次评估结果（分离“是否应隐藏/免打扰”与“是否检测到全屏”，避免关闭免打扰时改写全屏探测语义）。
struct EvaluationResult {
    bool active = false;             ///< 是否应隐藏/免打扰（仅在 enabled=true 且命中全屏或记忆维持时为 true）
    bool fullscreenDetected = false; ///< 目标显示器是否检测到全屏（enabled=false 时仍反映前台全屏状态，但不记忆）
    WindowHandle triggerWindow = 0;
    MonitorId triggerMonitor = 0;
    TransitionReason reason = TransitionReason::Inactive;
};

namespace detail {
constexpr wchar_t toLowerAscii(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

constexpr bool equalsAsciiIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) return false;
    }
    return true;
}
} // namespace detail

/// 纯 C++23 窗口身份分类器：按确切进程名与专用壳层类名判定角色，不把通用 Windows.UI.Core.CoreWindow 归为 SystemTransient。
constexpr WindowRole classifyWindowRoleByIdentity(
    std::wstring_view className,
    std::wstring_view processFileName,
    bool isCurrentProcess,
    bool isShellWindow) noexcept {
    if (isCurrentProcess) return WindowRole::DotIsleSelf;
    if (isShellWindow || className == L"Progman" || className == L"WorkerW") {
        return WindowRole::DesktopShell;
    }
    if (!processFileName.empty()) {
        if (detail::equalsAsciiIgnoreCase(processFileName, L"LyricIsland.Center.exe")) {
            return WindowRole::ControlCenter;
        }
        // 仅按确切的 Windows Shell 临时浮层宿主进程识别开始菜单/搜索/操作中心/输入法浮层
        if (detail::equalsAsciiIgnoreCase(processFileName, L"StartMenuExperienceHost.exe") ||
            detail::equalsAsciiIgnoreCase(processFileName, L"ShellExperienceHost.exe") ||
            detail::equalsAsciiIgnoreCase(processFileName, L"SearchHost.exe") ||
            detail::equalsAsciiIgnoreCase(processFileName, L"SearchApp.exe") ||
            detail::equalsAsciiIgnoreCase(processFileName, L"SearchUI.exe") ||
            detail::equalsAsciiIgnoreCase(processFileName, L"TextInputHost.exe")) {
            return WindowRole::SystemTransient;
        }
    }
    if (className == L"Shell_TrayWnd" ||
        className == L"Shell_SecondaryTrayWnd" ||
        className == L"NotifyIconOverflowWindow" ||
        className == L"TopLevelWindowForOverflowXamlIsland" ||
        className == L"XamlExplorerHostIslandWindow" ||
        className == L"MultitaskingViewFrame" ||
        className == L"TaskListThumbnailWnd" ||
        className == L"Shell_InputSwitchTopLevelWindow" ||
        className == L"Shell_Dim" ||
        className == L"PopupHost" ||
        className == L"#32768" ||
        className == L"tooltips_class32") {
        return WindowRole::SystemTransient;
    }
    return WindowRole::NormalApp;
}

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

constexpr std::wstring_view extractProcessBasename(std::wstring_view raw) noexcept {
    while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t' || raw.front() == L'\r' || raw.front() == L'\n')) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() && (raw.back() == L' ' || raw.back() == L'\t' || raw.back() == L'\r' || raw.back() == L'\n')) {
        raw.remove_suffix(1);
    }
    const auto slash = raw.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) {
        raw.remove_prefix(slash + 1);
    }
    return raw;
}

/// 规范化进程文件名（去路径、去控制符、修剪空白、转小写，最长 128 字符）。
inline std::wstring normalizeProcessFileName(std::wstring_view raw) {
    std::wstring_view base = extractProcessBasename(raw);
    std::wstring out;
    out.reserve(base.size() < 128 ? base.size() : 128);
    for (wchar_t ch : base) {
        if (ch < 0x20 || ch == 0x7F) continue;
        out.push_back(detail::toLowerAscii(ch));
        if (out.size() >= 128) break;
    }
    return out;
}

/// 判定进程名是否命中全屏白名单（大小写不敏感，支持带路径或纯文件名）。
inline bool isProcessAllowedForFullscreen(
    std::wstring_view processFileName,
    std::span<const std::wstring> allowedProcesses) noexcept {
    if (processFileName.empty() || allowedProcesses.empty()) return false;
    const std::wstring_view target = extractProcessBasename(processFileName);
    if (target.empty()) return false;
    for (const auto& entry : allowedProcesses) {
        const std::wstring_view cand = extractProcessBasename(entry);
        if (!cand.empty() && detail::equalsAsciiIgnoreCase(target, cand)) {
            return true;
        }
    }
    return false;
}

/// 判断给定窗口快照是否在目标显示器上满足全屏免打扰触发/维持条件。
inline bool isEligibleFullscreenWindow(
    const WindowSnapshot& win,
    MonitorId targetMonitor,
    Rect targetMonitorBounds,
    std::int32_t tolerancePx = 2,
    std::span<const std::wstring> allowedProcesses = {}) noexcept {
    if (win.handle == 0 || !win.exists || !win.visible || win.minimized || win.cloaked) return false;
    if (win.role != WindowRole::NormalApp || win.captionedMaximized) return false;
    if (isProcessAllowedForFullscreen(win.processFileName, allowedProcesses)) return false;
    if (targetMonitor != 0 && win.monitor != targetMonitor) return false;
    return coversMonitor(win.bounds, targetMonitorBounds, tolerancePx);
}

/// 全屏/游戏免打扰触发窗口记忆状态机（纯 C++23，无平台依赖）。
class FullscreenGuard {
public:
    constexpr void reset() noexcept {
        triggerWindow_ = 0;
        triggerMonitor_ = 0;
        triggerProcessId_ = 0;
        triggerProcessCreateTime_ = 0;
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

    constexpr std::uint32_t triggerProcessId() const noexcept {
        return triggerProcessId_;
    }

    constexpr std::uint64_t triggerProcessCreateTime() const noexcept {
        return triggerProcessCreateTime_;
    }

    /// 冷启动/重置后由 Z 序基线扫描发现的非前台全屏窗口建立记忆基线（绝不伪造无效窗口状态）。
    EvaluationResult seedFromBaseline(
        const WindowSnapshot& baseline,
        MonitorId islandMonitor,
        Rect islandMonitorBounds,
        std::int32_t coverTolerancePx = 2,
        std::span<const std::wstring> allowedProcesses = {}) noexcept {
        if (!isEligibleFullscreenWindow(baseline, islandMonitor, islandMonitorBounds, coverTolerancePx, allowedProcesses)) {
            return EvaluationResult{false, false, 0, 0, TransitionReason::Inactive};
        }
        triggerWindow_ = baseline.handle;
        triggerMonitor_ = islandMonitor != 0 ? islandMonitor : baseline.monitor;
        triggerProcessId_ = baseline.processId;
        triggerProcessCreateTime_ = baseline.processCreateTime;
        return EvaluationResult{true, true, triggerWindow_, triggerMonitor_, TransitionReason::EnteredFromZOrderBaseline};
    }

    EvaluationResult evaluate(const EvaluationInput& in) noexcept {
        const bool fgFullscreen = isEligibleFullscreenWindow(
            in.foreground, in.islandMonitor, in.islandMonitorBounds, in.coverTolerancePx, in.allowedProcesses);

        if (!in.enabled) {
            reset();
            return EvaluationResult{false, fgFullscreen, 0, 0, TransitionReason::DisabledByConfig};
        }

        // 1. 优先检查当前前台窗口是否满足本显示器全屏条件
        if (fgFullscreen) {
            const WindowHandle prev = triggerWindow_;
            const bool sameIdentity = (prev == in.foreground.handle) &&
                (triggerProcessId_ == 0 || in.foreground.processId == triggerProcessId_) &&
                (triggerProcessCreateTime_ == 0 || in.foreground.processCreateTime == triggerProcessCreateTime_);
            triggerWindow_ = in.foreground.handle;
            triggerMonitor_ = in.islandMonitor != 0 ? in.islandMonitor : in.foreground.monitor;
            triggerProcessId_ = in.foreground.processId;
            triggerProcessCreateTime_ = in.foreground.processCreateTime;
            const TransitionReason reason = (prev == 0)
                ? TransitionReason::EnteredFromForeground
                : (sameIdentity ? TransitionReason::HeldSameTarget : TransitionReason::SwitchedFullscreenTarget);
            return EvaluationResult{true, true, triggerWindow_, triggerMonitor_, reason};
        }

        // 2. 当前未记忆任何全屏窗口，且前台也不是全屏窗口 -> 保持非免打扰
        if (triggerWindow_ == 0) {
            return EvaluationResult{false, false, 0, 0, TransitionReason::Inactive};
        }

        // 3. 持续校验已记忆触发窗口的实时存活、进程身份（防 HWND 复用）、可见性与 DWM cloak 状态
        const bool pidMismatch = (triggerProcessId_ != 0 && in.remembered.processId != triggerProcessId_);
        const bool createTimeMismatch = (triggerProcessCreateTime_ != 0 &&
            in.remembered.processCreateTime != triggerProcessCreateTime_);
        if (in.remembered.handle != triggerWindow_ ||
            pidMismatch ||
            createTimeMismatch ||
            !in.remembered.exists ||
            !in.remembered.visible ||
            in.remembered.minimized ||
            in.remembered.cloaked) {
            reset();
            return EvaluationResult{false, false, 0, 0, TransitionReason::ExitedTargetInvalid};
        }

        if (!isEligibleFullscreenWindow(in.remembered, in.islandMonitor, in.islandMonitorBounds, in.coverTolerancePx, in.allowedProcesses)) {
            reset();
            return EvaluationResult{false, false, 0, 0, TransitionReason::ExitedTargetNotFullscreen};
        }

        // 同步更新记录的显示器标识
        if (in.islandMonitor != 0) {
            triggerMonitor_ = in.islandMonitor;
        }

        // 4. 记忆窗口依然处于全屏状态，根据当前前台窗口决定维持或退出
        if (in.foreground.handle == 0 || isTransientFocusRole(in.foreground.role)) {
            return EvaluationResult{true, true, triggerWindow_, triggerMonitor_, TransitionReason::HeldTransientFocus};
        }

        // 前台焦点位于另一台显示器上时，本显示器的全屏窗口并未被遮挡，继续维持免打扰
        if (in.islandMonitor != 0 && in.foreground.monitor != 0 && in.foreground.monitor != in.islandMonitor) {
            return EvaluationResult{true, true, triggerWindow_, triggerMonitor_, TransitionReason::HeldOtherMonitorFocus};
        }

        // 同显示器被其他常规非全屏窗口或桌面壳层替代 -> 退出全屏免打扰并清空记忆
        reset();
        return EvaluationResult{false, false, 0, 0, TransitionReason::ExitedReplacedByNormalWindow};
    }

private:
    WindowHandle triggerWindow_ = 0;
    MonitorId triggerMonitor_ = 0;
    std::uint32_t triggerProcessId_ = 0;
    std::uint64_t triggerProcessCreateTime_ = 0;
};

/// 运行时门控输入：显式分离用户主开关（enabled）、全屏实际抑制（suppressedByFullscreen）与其他暂停条件。
/// 当 HideIslandWhenFullscreen=false（opt-out）时，suppressedByFullscreen 恒为 false，不受裸全屏探测误拦。
struct RuntimeGateInput {
    bool enabled = true;                 ///< 用户主开关（与全屏临时抑制解耦）
    bool manualHidden = false;           ///< 用户手动临时隐藏
    bool sessionLocked = false;          ///< 系统锁屏状态
    bool suppressedByFullscreen = false; ///< 全屏免打扰实际抑制状态（EvaluationResult::active）
    bool osdEnabled = true;              ///< 系统状态提示开关
    bool pauseNotifications = false;     ///< 暂停通知开关
};

/// 是否允许告警/通知弹窗、预览与提示音投递。
constexpr bool allowAlerts(const RuntimeGateInput& in) noexcept {
    return in.enabled && !in.manualHidden && !in.sessionLocked &&
           !in.suppressedByFullscreen && !in.pauseNotifications;
}

/// 是否允许系统状态提示（OSD）监控、展示与预览。
constexpr bool allowOsd(const RuntimeGateInput& in) noexcept {
    return in.enabled && !in.manualHidden && !in.sessionLocked &&
           !in.suppressedByFullscreen && in.osdEnabled;
}

/// 是否允许 Quick Open 快捷提醒热键打开与内容提交。
constexpr bool allowQuickOpen(const RuntimeGateInput& in) noexcept {
    return !in.sessionLocked && !in.suppressedByFullscreen && !in.manualHidden;
}

/// 是否允许实时预览与投递回执等活动态更新。
constexpr bool allowLiveUpdates(const RuntimeGateInput& in) noexcept {
    return !in.manualHidden && !in.sessionLocked && !in.suppressedByFullscreen;
}

} // namespace island::fullscreen
