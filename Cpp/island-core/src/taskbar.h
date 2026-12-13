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

/// 任务栏探测结果（对应原版 taskbar::TaskbarProbe）。
struct TaskbarProbe {
    HWND hwnd{};
    RECT taskbar{};
    std::optional<RECT> tray;
    bool centered = true;
};

/// 任务栏停靠与展开定位结果（对应原版 taskbar::DockPlacement）。
struct DockPlacement {
    int winX = 0;
    int winBottom = 0;
    double taskbarHeightDp = 48.;
    double capsuleCenterDp = 360.;
    double cardCenterDp = 360.;
};

/// 任务栏画布内的微条与展开卡共用几何（绘制、命中与输入区域共用）。
struct TaskbarGeometry {
    Box capsule{};
    Box card{};
    bool topDock = false;
    float taskbarHeightDp = 48.f;
};

/// 判断任务栏是否仅剩自动隐藏的细条（<= 4px）。
bool revealStrip(RECT taskbar, RECT monitor);

/// 判断任务栏是否停靠在显示器顶部。
bool topDock(RECT taskbar, RECT monitor);

/// 判断窗口矩形是否覆盖整个显示器（容差 2px）。
bool coversMonitor(RECT window, RECT monitor);

/// 判断窗口是否属于无边框全屏（排除带标题栏的普通最大化窗口）。
bool fullscreenFrame(RECT bounds, RECT monitor, bool captionedMaximized);

/// 计算任务栏微条与展开卡的停靠位置与画布内水平中心。
DockPlacement computeDockPlacement(
    const TaskbarProbe& probe,
    std::wstring_view alignMode,
    double positionPct,
    double hostWidthDp,
    double capsuleWidthDp,
    double cardWidthDp,
    double scale);

/// 根据停靠参数生成画布内微条和展开卡矩形（底部任务栏向上展开，顶部任务栏向下展开）。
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

/// 读取 Windows 任务栏是否为浅色主题（SystemUsesLightTheme）。
bool isSystemLightTaskbar();

/// 探测指定显示器上的主/副屏任务栏窗口与托盘矩形。
std::optional<TaskbarProbe> probeTaskbarForMonitor(HMONITOR monitor);

/// 检查任务栏模式下是否应抑制显示（自动隐藏仅剩窄条或前台全屏覆盖）。
bool shouldSuppressTaskbar(HMONITOR monitor, const std::optional<TaskbarProbe>& probe, HWND selfWindow);

/// 检查窗口是否被任务栏压在更低的 Z-Order 层级。
bool isBehindTaskbar(HWND win, HWND tbHwnd);

} // namespace island
