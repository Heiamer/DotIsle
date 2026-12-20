#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include "activity.h"
#include "handles.h"
#include "music.h"

namespace island {

/// 安全边界裁剪：当 lo > hi（如极窄/负坐标/退化工作区）时自动以 hi = max(lo, hi) 兜底，
/// 杜绝 std::clamp 触发未定义行为或 MSVC 调试断言。
template <typename T> [[nodiscard]] constexpr T clampBound(T val, T lo, T hi) noexcept {
    return std::clamp(val, lo, (hi < lo) ? lo : hi);
}

/// 任务栏停靠边（数值与 Win32 ABE_LEFT / ABE_TOP / ABE_RIGHT / ABE_BOTTOM 保持一致）。
enum class TaskbarEdge : uint8_t {
    Left = 0,
    Top = 1,
    Right = 2,
    Bottom = 3,
};

constexpr float taskbarCanvasWidth = 720.f;
constexpr float taskbarCanvasHeight = 260.f;
constexpr float taskbarStripHeight = 38.f;

/// 任务栏空白区三级自适应策略（PRD §3.2）。
enum class TaskbarSpaceTier {
    Full,    // >= 260dp：封面 + 歌词/曲目 + 右侧微控制按钮
    Compact, // 150..259dp：折叠微控制按钮，压缩宽度并滚动歌词
    Hidden   // < 150dp：自动暂隐防止与任务栏图标重叠
};

/// 比较两个 Win32 RECT 是否完全一致。
inline bool rectEquals(const RECT& a, const RECT& b) noexcept {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

inline bool optionalRectEquals(const std::optional<RECT>& a, const std::optional<RECT>& b) noexcept {
    if (a.has_value() != b.has_value()) return false;
    return !a.has_value() || rectEquals(*a, *b);
}

/// 任务栏探测结果（补充探测应用图标区边界与可用空白宽度）。
struct TaskbarProbe {
    HWND hwnd{};
    RECT taskbar{};
    std::optional<RECT> tray;
    bool centered = true;
    std::optional<RECT> appIcons;

    bool operator==(const TaskbarProbe& other) const noexcept {
        return hwnd == other.hwnd && rectEquals(taskbar, other.taskbar) && optionalRectEquals(tray, other.tray) &&
               centered == other.centered && optionalRectEquals(appIcons, other.appIcons);
    }
};

/// 任务栏停靠与展开定位结果。
struct DockPlacement {
    int winX = 0;
    int winBottom = 0;
    double taskbarHeightDp = 48.;
    double capsuleCenterDp = 360.;
    double cardCenterDp = 360.;
    double availableWidthDp = 480.;
    TaskbarSpaceTier spaceTier = TaskbarSpaceTier::Full;
    double effectiveCapsuleWidthDp = 340.;
};

/// 任务栏画布内的微条与展开卡共用几何（视觉 capsule 与 0px 贴边命中 capsuleHit 分离）。
struct TaskbarGeometry {
    Box capsule{};
    Box capsuleHit{};
    Box card{};
    bool topDock = false;
    bool showControls = true;
    float taskbarHeightDp = 48.f;
    TaskbarSpaceTier spaceTier = TaskbarSpaceTier::Full;
};

/// 判断任务栏是否仅剩自动隐藏的细条（<= 4px）。
bool revealStrip(RECT taskbar, RECT monitor);

/// 检测任务栏所在显示器边缘（ABE_LEFT / ABE_TOP / ABE_RIGHT / ABE_BOTTOM）。
TaskbarEdge detectTaskbarEdge(RECT taskbar, RECT monitor) noexcept;

/// 判断任务栏是否为竖向停靠（高 > 宽）。
bool isVerticalTaskbar(RECT taskbar) noexcept;

/// 判断任务栏是否为竖向停靠（左侧 ABE_LEFT 或右侧 ABE_RIGHT）。
bool isVerticalTaskbar(RECT taskbar, RECT monitor) noexcept;

/// 计算两个 RECT 的交集面积（无交集返回 0）。
int64_t rectIntersectionArea(RECT a, RECT b) noexcept;

/// 在多个显示器矩形中选择与任务栏交集面积最大的显示器索引（用于上下堆叠多屏共享边归属，无交集返回 -1）。
int selectMonitorByIntersectionArea(RECT taskbar, const RECT* monitors, size_t count) noexcept;

/// 判断任务栏是否停靠在显示器顶部。
bool topDock(RECT taskbar, RECT monitor);

/// 判断窗口矩形是否覆盖整个显示器（容差 2px）。
bool coversMonitor(RECT window, RECT monitor);

/// 判断窗口是否属于无边框全屏（排除带标题栏的普通最大化窗口）。
bool fullscreenFrame(RECT bounds, RECT monitor, bool captionedMaximized);

/// 根据可用空白宽度分级（>=260 Full / 150..259 Compact / <150 Hidden）。
TaskbarSpaceTier classifyTaskbarSpace(double availableWidthDp);

/// 计算任务栏微条与展开卡的停靠位置、空间分级与画布内水平中心。
DockPlacement computeDockPlacement(const TaskbarProbe& probe, std::wstring_view alignMode, double positionPct,
                                   double hostWidthDp, double capsuleWidthDp, double cardWidthDp, double scale,
                                   bool autoAvoidIcons = true);

/// 根据停靠参数生成画布内微条（含 0px 贴边命中盒）和展开卡矩形。
TaskbarGeometry computeTaskbarGeometry(const DockPlacement& dock, bool isTopDock, float capsuleWidthDp,
                                       float cardWidthDp = 404.f, float cardHeightDp = 168.f);

/// 任务栏悬停展开/离开收起默认延时（与侧边停靠保持一致：150ms 展开 / 380ms 收起）。
inline constexpr auto kTaskbarHoverExpandDelay = std::chrono::milliseconds(150);
inline constexpr auto kTaskbarHoverCollapseDelay = std::chrono::milliseconds(380);

enum class TaskbarHoverAction { None, Expand, Collapse };

/// 纯 C++ 可单测的任务栏悬停计时控制器（150ms 展开、380ms 离开收起、指针重入取消、Click/按压/键盘聚焦保护）。
struct TaskbarHoverState {
    bool hoverEntering = false;
    bool hoverLeaving = false;
    std::chrono::steady_clock::time_point hoverEnterAt{};
    std::chrono::steady_clock::time_point hoverLeaveAt{};

    void reset() noexcept {
        hoverEntering = false;
        hoverLeaving = false;
        hoverEnterAt = {};
        hoverLeaveAt = {};
    }

    void onPointerEnter(bool inCapsule, bool expanded, std::wstring_view expandTrigger,
                        std::chrono::steady_clock::time_point now) noexcept {
        hoverLeaving = false;
        if (inCapsule && !expanded && expandTrigger == L"Hover") {
            hoverEntering = true;
            hoverEnterAt = now;
        }
    }

    void onPointerLeave(bool expanded, std::wstring_view expandTrigger, bool pointerPressed, bool keyboardFocused,
                        std::chrono::steady_clock::time_point now) noexcept {
        hoverEntering = false;
        if (expanded && expandTrigger == L"Hover" && !pointerPressed && !keyboardFocused) {
            hoverLeaving = true;
            hoverLeaveAt = now;
        } else {
            hoverLeaving = false;
        }
    }

    [[nodiscard]] TaskbarHoverAction poll(std::chrono::steady_clock::time_point now, bool hovered, unsigned currentTier,
                                          std::wstring_view expandTrigger, bool pointerPressed,
                                          bool keyboardFocused) noexcept {
        if (hoverEntering && now - hoverEnterAt >= kTaskbarHoverExpandDelay) {
            hoverEntering = false;
            if (hovered && currentTier == 0 && expandTrigger == L"Hover") {
                return TaskbarHoverAction::Expand;
            }
        }
        if (hoverLeaving && now - hoverLeaveAt >= kTaskbarHoverCollapseDelay) {
            hoverLeaving = false;
            if (!hovered && currentTier != 0 && expandTrigger == L"Hover" && !pointerPressed && !keyboardFocused) {
                return TaskbarHoverAction::Collapse;
            }
        }
        return TaskbarHoverAction::None;
    }

    [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> nextDeadline() const noexcept {
        std::optional<std::chrono::steady_clock::time_point> earliest;
        if (hoverEntering) {
            earliest = hoverEnterAt + kTaskbarHoverExpandDelay;
        }
        if (hoverLeaving) {
            const auto leaveDue = hoverLeaveAt + kTaskbarHoverCollapseDelay;
            if (!earliest || leaveDue < *earliest) earliest = leaveDue;
        }
        return earliest;
    }
};

/// 将 DIP 坐标的 TaskbarGeometry 按目标 DPI 转换为物理像素 WindowRegionKey（供 SetWindowRgn 去重与单测）。
[[nodiscard]] inline WindowRegionKey buildTaskbarInputRegionKey(const TaskbarGeometry& geom, UINT dpi,
                                                                bool isExpanded) noexcept {
    constexpr int guard = 2;
    const UINT safeDpi = dpi ? dpi : 96u;
    const float scale = static_cast<float>(safeDpi) / 96.f;
    // 费茨定律修复：底部任务栏命中区下沿延伸至任务栏最底边 0px（顶部任务栏上沿延伸至 0px）
    const Box hitCapsule = geom.capsuleHit.width > 0.f ? geom.capsuleHit : geom.capsule;
    WindowRegionKey key{};
    key.valid = true;
    key.l1 = static_cast<int>(std::floor(hitCapsule.left * scale)) - guard;
    key.t1 = geom.topDock ? 0 : (static_cast<int>(std::floor(hitCapsule.top * scale)) - guard);
    key.r1 = static_cast<int>(std::ceil((hitCapsule.left + hitCapsule.width) * scale)) + guard;
    key.b1 = geom.topDock ? (static_cast<int>(std::ceil((hitCapsule.top + hitCapsule.height) * scale)) + guard)
                          : static_cast<int>(std::ceil(taskbarCanvasHeight * scale));
    key.d1 = static_cast<int>(std::lround(6.f * 2.f * scale)) + 2 * guard;
    if (isExpanded) {
        key.hasSecond = true;
        key.secondElliptic = false;
        key.l2 = static_cast<int>(std::floor(geom.card.left * scale)) - guard;
        key.t2 = static_cast<int>(std::floor(geom.card.top * scale)) - guard;
        key.r2 = static_cast<int>(std::ceil((geom.card.left + geom.card.width) * scale)) + guard;
        key.b2 = static_cast<int>(std::ceil((geom.card.top + geom.card.height) * scale)) + guard;
        key.d2 = static_cast<int>(std::lround(24.f * 2.f * scale)) + 2 * guard;
    }
    return key;
}

/// 返回任务栏微条右侧三枚媒体微控制按钮（上一首、播放/暂停、下一首）的局部坐标盒。
std::array<std::pair<Control, Box>, 3> taskbarWidgetButtons(const Box& capsule);

/// 读取 Windows 11 任务栏是否居中对齐（TaskbarAl，默认 true）。
bool isTaskbarCentered();

/// 读取 Windows 任务栏是否为浅色主题（SystemUsesLightTheme）。
bool isSystemLightTaskbar();

/// 探测指定显示器上的主/副屏任务栏窗口、托盘矩形与应用图标区矩形。
std::optional<TaskbarProbe> probeTaskbarForMonitor(HMONITOR monitor,
                                                   std::optional<bool> centeredOverride = std::nullopt);

/// 检查任务栏模式下是否应抑制显示（自动隐藏仅剩窄条或前台全屏覆盖）。
bool shouldSuppressTaskbar(HMONITOR monitor, const std::optional<TaskbarProbe>& probe, HWND selfWindow);

/// 检查窗口是否被任务栏压在更低的 Z-Order 层级。
bool isBehindTaskbar(HWND win, HWND tbHwnd);

} // namespace island
