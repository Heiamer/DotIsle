#include "taskbar.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cwchar>

#pragma comment(lib, "dwmapi.lib")

namespace island {

bool revealStrip(RECT taskbar, RECT monitor) {
    long width = std::min(taskbar.right, monitor.right) - std::max(taskbar.left, monitor.left);
    long height = std::min(taskbar.bottom, monitor.bottom) - std::max(taskbar.top, monitor.top);
    return std::min(width, height) <= 4;
}

bool topDock(RECT taskbar, RECT monitor) {
    return (taskbar.bottom - taskbar.top) < (taskbar.right - taskbar.left) &&
        std::abs(taskbar.top - monitor.top) < std::abs(taskbar.bottom - monitor.bottom);
}

bool coversMonitor(RECT window, RECT monitor) {
    return window.left <= monitor.left + 2 && window.top <= monitor.top + 2 &&
        window.right >= monitor.right - 2 && window.bottom >= monitor.bottom - 2;
}

bool fullscreenFrame(RECT bounds, RECT monitor, bool captionedMaximized) {
    return !captionedMaximized && coversMonitor(bounds, monitor);
}

DockPlacement computeDockPlacement(
    const TaskbarProbe& probe,
    std::wstring_view alignMode,
    double positionPct,
    double hostWidthDp,
    double capsuleWidthDp,
    double cardWidthDp,
    double scale) {
    scale = std::max(1.0, scale);
    const auto& tb = probe.taskbar;
    double tbW = static_cast<double>(std::max<long>(320, tb.right - tb.left));
    double tbHDp = std::clamp(static_cast<double>(tb.bottom - tb.top) / scale, 36.0, 76.0);
    double capPx = capsuleWidthDp * scale;
    double cardPx = cardWidthDp * scale;
    double hostPx = hostWidthDp * scale;
    double padPx = 12.0 * scale;

    double trayLeft = static_cast<double>(tb.right) - 180.0 * scale;
    if (probe.tray) {
        double candidate = static_cast<double>(probe.tray->left);
        if (candidate > static_cast<double>(tb.left) + capPx * 0.5 && candidate <= static_cast<double>(tb.right)) {
            trayLeft = candidate;
        }
    }

    double minCenter = std::min(
        static_cast<double>(tb.left) + padPx + capPx * 0.5,
        static_cast<double>(tb.right) - capPx * 0.5 - 8.0 * scale);
    double maxCenter = std::max(minCenter, trayLeft - padPx - capPx * 0.5);

    double targetCapsuleCenterPx = minCenter;
    if (alignMode == L"Left") {
        targetCapsuleCenterPx = minCenter;
    } else if (alignMode == L"Right") {
        targetCapsuleCenterPx = maxCenter;
    } else if (alignMode == L"Free") {
        double t = std::clamp(positionPct / 100.0, 0.0, 1.0);
        targetCapsuleCenterPx = minCenter + (maxCenter - minCenter) * t;
    } else {
        targetCapsuleCenterPx = probe.centered ? minCenter : maxCenter;
    }

    double desiredCardLeft = (alignMode == L"Right")
        ? (trayLeft - padPx - cardPx)
        : (targetCapsuleCenterPx - cardPx * 0.5);
    double maxCardLeft = std::max(static_cast<double>(tb.left), static_cast<double>(tb.right) - cardPx - 8.0 * scale);
    double clampedCardLeft = std::clamp(desiredCardLeft, static_cast<double>(tb.left) + 8.0 * scale, maxCardLeft);
    double cardCenterPx = clampedCardLeft + cardPx * 0.5;

    double minHostLeft = static_cast<double>(tb.left);
    double maxHostLeft = std::max(minHostLeft, static_cast<double>(tb.left) + tbW - hostPx);
    double desiredHostLeft = (alignMode == L"Right")
        ? (trayLeft - hostPx)
        : ((targetCapsuleCenterPx + cardCenterPx) * 0.5 - hostPx * 0.5);
    double winLeftPx = std::clamp(desiredHostLeft, minHostLeft, maxHostLeft);

    return DockPlacement{
        static_cast<int>(std::llround(winLeftPx)),
        static_cast<int>(tb.bottom),
        tbHDp,
        (targetCapsuleCenterPx - winLeftPx) / scale,
        (cardCenterPx - winLeftPx) / scale,
    };
}

TaskbarGeometry computeTaskbarGeometry(
    const DockPlacement& dock,
    bool isTopDock,
    float capsuleWidthDp,
    float cardWidthDp,
    float cardHeightDp) {
    TaskbarGeometry geom{};
    geom.topDock = isTopDock;
    geom.taskbarHeightDp = static_cast<float>(std::clamp(dock.taskbarHeightDp, 36.0, 76.0));
    constexpr float cardGap = 10.f;
    float capW = std::clamp(capsuleWidthDp, 220.f, 640.f);
    float capX = std::clamp(static_cast<float>(dock.capsuleCenterDp) - capW * 0.5f, 4.f, taskbarCanvasWidth - capW - 4.f);
    float cardX = std::clamp(static_cast<float>(dock.cardCenterDp) - cardWidthDp * 0.5f, 4.f, taskbarCanvasWidth - cardWidthDp - 4.f);

    if (isTopDock) {
        float capY = (geom.taskbarHeightDp - taskbarStripHeight) * 0.5f;
        float cardY = geom.taskbarHeightDp + cardGap;
        geom.capsule = {capX, capY, capW, taskbarStripHeight};
        geom.card = {cardX, cardY, cardWidthDp, cardHeightDp};
    } else {
        float capY = taskbarCanvasHeight - geom.taskbarHeightDp + (geom.taskbarHeightDp - taskbarStripHeight) * 0.5f;
        float cardY = taskbarCanvasHeight - geom.taskbarHeightDp - cardGap - cardHeightDp;
        geom.capsule = {capX, capY, capW, taskbarStripHeight};
        geom.card = {cardX, std::max(4.f, cardY), cardWidthDp, cardHeightDp};
    }
    return geom;
}

std::array<std::pair<Control, Box>, 3> taskbarWidgetButtons(const Box& capsule) {
    constexpr float pause = 32.f;
    constexpr float side = 22.f;
    constexpr float gap = 12.f;
    float right = capsule.left + capsule.width - 10.f;
    float py = capsule.top + (capsule.height - pause) * 0.5f;
    float sy = capsule.top + (capsule.height - side) * 0.5f;
    return {{
        {Control::previous, Box{right - side - gap - pause - gap - side, sy, side, side}},
        {Control::play, Box{right - side - gap - pause, py, pause, pause}},
        {Control::next, Box{right - side, sy, side, side}},
    }};
}

bool isTaskbarCentered() {
    DWORD val = 1, size = sizeof(val);
    auto status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
        L"TaskbarAl",
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &size);
    return status == ERROR_SUCCESS ? (val != 0) : true;
}

bool isSystemLightTaskbar() {
    DWORD val = 0, size = sizeof(val);
    auto status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &size);
    return status == ERROR_SUCCESS && val != 0;
}

namespace {
struct SecondarySearch {
    HMONITOR target{};
    HWND hwnd{};
    RECT rect{};
    bool found = false;
};

BOOL CALLBACK findSecondaryCallback(HWND hwnd, LPARAM param) {
    auto* state = reinterpret_cast<SecondarySearch*>(param);
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[64]{};
    int n = GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (n > 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        RECT r{};
        if (GetWindowRect(hwnd, &r)) {
            if (MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST) == state->target) {
                state->hwnd = hwnd;
                state->rect = r;
                state->found = true;
                return FALSE;
            }
        }
    }
    return TRUE;
}

std::optional<RECT> extendedFrameBounds(HWND window) {
    RECT bounds{};
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) {
        return bounds;
    }
    if (GetWindowRect(window, &bounds)) return bounds;
    return {};
}
} // namespace

std::optional<TaskbarProbe> probeTaskbarForMonitor(HMONITOR monitor) {
    bool centered = isTaskbarCentered();
    if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        if (IsWindowVisible(primary)) {
            RECT tbRect{};
            if (GetWindowRect(primary, &tbRect)) {
                HMONITOR tbMon = MonitorFromRect(&tbRect, MONITOR_DEFAULTTONEAREST);
                if (tbMon == monitor || !monitor) {
                    std::optional<RECT> tray;
                    if (HWND trayWnd = FindWindowExW(primary, nullptr, L"TrayNotifyWnd", nullptr)) {
                        RECT trayRect{};
                        if (GetWindowRect(trayWnd, &trayRect)) tray = trayRect;
                    }
                    return TaskbarProbe{primary, tbRect, tray, centered};
                }
            }
        }
    }
    SecondarySearch search{monitor};
    EnumWindows(findSecondaryCallback, reinterpret_cast<LPARAM>(&search));
    if (search.found) {
        return TaskbarProbe{search.hwnd, search.rect, std::nullopt, centered};
    }
    return {};
}

bool shouldSuppressTaskbar(HMONITOR monitor, const std::optional<TaskbarProbe>& probe, HWND selfWindow) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    bool autoHide = (SHAppBarMessage(ABM_GETSTATE, &data) & ABS_AUTOHIDE) != 0;
    if (autoHide && (!probe || revealStrip(probe->taskbar, info.rcMonitor))) return true;
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground == selfWindow || IsIconic(foreground)) return false;
    wchar_t cls[64]{};
    GetClassNameW(foreground, cls, ARRAYSIZE(cls));
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")) {
        return false;
    }
    auto bounds = extendedFrameBounds(foreground);
    return bounds && coversMonitor(*bounds, info.rcMonitor);
}

bool isBehindTaskbar(HWND win, HWND tbHwnd) {
    if (!win) return false;
    HWND cur = win;
    for (int step = 0; step < 64; ++step) {
        HWND prev = GetWindow(cur, GW_HWNDPREV);
        if (!prev || prev == cur) break;
        if (tbHwnd && prev == tbHwnd && IsWindowVisible(prev)) return true;
        wchar_t cls[48]{};
        if (GetClassNameW(prev, cls, ARRAYSIZE(cls)) > 0 && IsWindowVisible(prev)) {
            if (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")) return true;
        }
        cur = prev;
    }
    return false;
}

} // namespace island
