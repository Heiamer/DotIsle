#pragma once
#include <windows.h>
#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include "activity.h"
#include "music.h"

namespace island {

constexpr float taskbarCanvasWidth = 720.f;
constexpr float taskbarCanvasHeight = 260.f;
constexpr float taskbarStripHeight = 38.f;

/// 任务栏空白区三级自适应策略（PRD §3.2）。
enum class TaskbarSpaceTier {
    Full,    // >= 260dp：封面 + 歌词/曲目 + 右侧微控制按钮
    Compact, // 150..259dp：折叠微控制按钮，压缩宽度并滚动歌词
    Hidden   // < 150dp：自动暂隐防止与任务栏图标重叠
};

/// 任务栏探测结果（补充探测应用图标区边界与可用空白宽度）。
struct TaskbarProbe {
    HWND hwnd{};
    RECT taskbar{};
    std::optional<RECT> tray;
    bool centered = true;
    std::optional<RECT> appIcons;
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

/// 判断任务栏是否停靠在显示器顶部。
bool topDock(RECT taskbar, RECT monitor);

/// 判断窗口矩形是否覆盖整个显示器（容差 2px）。
bool coversMonitor(RECT window, RECT monitor);

/// 判断窗口是否属于无边框全屏（排除带标题栏的普通最大化窗口）。
bool fullscreenFrame(RECT bounds, RECT monitor, bool captionedMaximized);

/// 根据可用空白宽度分级（>=260 Full / 150..259 Compact / <150 Hidden）。
TaskbarSpaceTier classifyTaskbarSpace(double availableWidthDp);

/// 计算任务栏微条与展开卡的停靠位置、空间分级与画布内水平中心。
DockPlacement computeDockPlacement(
    const TaskbarProbe& probe,
    std::wstring_view alignMode,
    double positionPct,
    double hostWidthDp,
    double capsuleWidthDp,
    double cardWidthDp,
    double scale,
    bool autoAvoidIcons = true);

/// 根据停靠参数生成画布内微条（含 0px 贴边命中盒）和展开卡矩形。
TaskbarGeometry computeTaskbarGeometry(
    const DockPlacement& dock,
    bool isTopDock,
    float capsuleWidthDp,
    float cardWidthDp = 404.f,
    float cardHeightDp = 168.f);

/// 返回任务栏微条右侧三枚媒体微控制按钮（上一首、播放/暂停、下一首）的局部坐标盒。
std::array<std::pair<Control, Box>, 3> taskbarWidgetButtons(const Box& capsule);

/// 读取 Windows 11 任务栏是否居中对齐（TaskbarAl，默认 true）。
bool isTaskbarCentered();

/// 读取 Windows 任务栏是否为浅色主题（SystemUsesLightTheme，带事件失效缓存）。
bool isSystemLightTaskbar();

/// 失效任务栏浅色主题缓存（在 WM_SETTINGCHANGE / TaskbarCreated / 设备重建时调用）。
void invalidateSystemLightTaskbarCache() noexcept;

inline bool sameRect(const RECT& a, const RECT& b) noexcept {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

inline bool sameOptionalRect(const std::optional<RECT>& a, const std::optional<RECT>& b) noexcept {
    if (a.has_value() != b.has_value()) return false;
    return !a.has_value() || sameRect(*a, *b);
}

inline bool sameTaskbarProbe(const std::optional<TaskbarProbe>& a, const std::optional<TaskbarProbe>& b) noexcept {
    if (a.has_value() != b.has_value()) return false;
    if (!a.has_value()) return true;
    return a->hwnd == b->hwnd &&
        a->centered == b->centered &&
        sameRect(a->taskbar, b->taskbar) &&
        sameOptionalRect(a->tray, b->tray) &&
        sameOptionalRect(a->appIcons, b->appIcons);
}

/// 探测指定显示器上的主/副屏任务栏窗口、托盘矩形与应用图标区矩形。
std::optional<TaskbarProbe> probeTaskbarForMonitor(HMONITOR monitor);

/// 检查任务栏模式下是否应抑制显示（自动隐藏仅剩窄条或前台全屏覆盖）。
bool shouldSuppressTaskbar(HMONITOR monitor, const std::optional<TaskbarProbe>& probe, HWND selfWindow);

/// 检查窗口是否被任务栏压在更低的 Z-Order 层级。
bool isBehindTaskbar(HWND win, HWND tbHwnd);

} // namespace island
