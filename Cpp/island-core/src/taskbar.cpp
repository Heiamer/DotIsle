#include "taskbar.h"
#include "expanded_dock_geometry_core.h"
#include "render_lifecycle.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "dwmapi.lib")

namespace island {

namespace {
TaskbarSpaceTier toTaskbarSpaceTier(expanded_dock::TaskbarSpaceTierKind kind) noexcept {
    switch (kind) {
    case expanded_dock::TaskbarSpaceTierKind::Hidden: return TaskbarSpaceTier::Hidden;
    case expanded_dock::TaskbarSpaceTierKind::Compact: return TaskbarSpaceTier::Compact;
    case expanded_dock::TaskbarSpaceTierKind::Full: return TaskbarSpaceTier::Full;
    }
    return TaskbarSpaceTier::Full;
}

expanded_dock::TaskbarSpaceTierKind fromTaskbarSpaceTier(TaskbarSpaceTier tier) noexcept {
    switch (tier) {
    case TaskbarSpaceTier::Hidden: return expanded_dock::TaskbarSpaceTierKind::Hidden;
    case TaskbarSpaceTier::Compact: return expanded_dock::TaskbarSpaceTierKind::Compact;
    case TaskbarSpaceTier::Full: return expanded_dock::TaskbarSpaceTierKind::Full;
    }
    return expanded_dock::TaskbarSpaceTierKind::Full;
}

expanded_dock::RectPx toRectPx(RECT r) noexcept {
    return {
        static_cast<std::int32_t>(r.left),
        static_cast<std::int32_t>(r.top),
        static_cast<std::int32_t>(r.right),
        static_cast<std::int32_t>(r.bottom),
    };
}
} // namespace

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

TaskbarSpaceTier classifyTaskbarSpace(double availableWidthDp) {
    return toTaskbarSpaceTier(expanded_dock::classifyTaskbarSpaceKind(availableWidthDp));
}

DockPlacement computeDockPlacement(
    const TaskbarProbe& probe,
    std::wstring_view alignMode,
    double positionPct,
    double hostWidthDp,
    double capsuleWidthDp,
    double cardWidthDp,
    double scale,
    bool autoAvoidIcons,
    std::optional<RECT> monitorRect,
    bool isTopDock) {
    expanded_dock::TaskbarDockInput in{};
    in.taskbar = toRectPx(probe.taskbar);
    if (monitorRect) in.monitor = toRectPx(*monitorRect);
    if (probe.tray) in.tray = toRectPx(*probe.tray);
    if (probe.appIcons) in.appIcons = toRectPx(*probe.appIcons);
    in.centered = probe.centered;
    in.alignMode = alignMode;
    in.positionPct = positionPct;
    in.hostWidthDp = hostWidthDp;
    in.hostHeightDp = static_cast<double>(taskbarCanvasHeight);
    in.capsuleWidthDp = capsuleWidthDp;
    in.cardWidthDp = cardWidthDp;
    in.scale = scale;
    in.autoAvoidIcons = autoAvoidIcons;
    in.isTopDock = isTopDock;

    const auto core = expanded_dock::computeTaskbarDockPlacementCore(in);
    DockPlacement out{};
    out.winX = core.winX;
    out.winBottom = core.winBottom;
    out.taskbarHeightDp = core.taskbarHeightDp;
    out.capsuleCenterDp = core.capsuleCenterDp;
    out.cardCenterDp = core.cardCenterDp;
    out.availableWidthDp = core.availableWidthDp;
    out.spaceTier = toTaskbarSpaceTier(core.spaceTier);
    out.effectiveCapsuleWidthDp = core.effectiveCapsuleWidthDp;
    out.winY = core.winY;
    out.winW = core.winW;
    out.winH = core.winH;
    out.surfaceWidthDp = core.surfaceWidthDp;
    out.surfaceHeightDp = core.surfaceHeightDp;
    out.widthClampedByMonitor = core.widthClampedByMonitor;
    return out;
}

TaskbarGeometry computeTaskbarGeometry(
    const DockPlacement& dock,
    bool isTopDock,
    float capsuleWidthDp,
    float cardWidthDp,
    float cardHeightDp) {
    expanded_dock::TaskbarGeometryInput in{};
    in.taskbarHeightDp = dock.taskbarHeightDp;
    in.capsuleCenterDp = dock.capsuleCenterDp;
    in.cardCenterDp = dock.cardCenterDp;
    in.effectiveCapsuleWidthDp = dock.effectiveCapsuleWidthDp;
    in.spaceTier = fromTaskbarSpaceTier(dock.spaceTier);
    in.surfaceWidthDp = dock.widthClampedByMonitor
        ? static_cast<float>(dock.surfaceWidthDp)
        : std::max(dock.surfaceWidthDp > 0.0 ? static_cast<float>(dock.surfaceWidthDp) : taskbarCanvasWidth, taskbarCanvasWidth);
    in.surfaceHeightDp = dock.surfaceHeightDp > 0.0 ? static_cast<float>(dock.surfaceHeightDp) : taskbarCanvasHeight;
    in.isTopDock = isTopDock;
    in.requestedCapsuleWidthDp = capsuleWidthDp;
    in.cardWidthDp = cardWidthDp;
    in.cardHeightDp = cardHeightDp;

    const auto core = expanded_dock::computeTaskbarGeometryCore(in);
    TaskbarGeometry geom{};
    geom.capsule = {core.capsule.left, core.capsule.top, core.capsule.width, core.capsule.height};
    geom.capsuleHit = {core.capsuleHit.left, core.capsuleHit.top, core.capsuleHit.width, core.capsuleHit.height};
    geom.card = {core.card.left, core.card.top, core.card.width, core.card.height};
    geom.topDock = core.topDock;
    geom.showControls = core.showControls;
    geom.taskbarHeightDp = core.taskbarHeightDp;
    geom.spaceTier = toTaskbarSpaceTier(core.spaceTier);
    geom.surfaceWidthDp = core.surfaceWidthDp;
    geom.surfaceHeightDp = core.surfaceHeightDp;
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
    mm_runtime::RectPx targetBounds{};
    const std::vector<mm_runtime::RectPx>* allMonitors{};
    bool autoHide = false;
    HWND hwnd{};
    RECT rect{};
    mm_runtime::TaskbarEdge edge = mm_runtime::TaskbarEdge::None;
    bool isRevealStrip = false;
    bool found = false;
};

BOOL CALLBACK collectMonitorRectsCallback(HMONITOR mon, HDC, LPRECT, LPARAM param) {
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(mon, &info)) {
        reinterpret_cast<std::vector<mm_runtime::RectPx>*>(param)->push_back({
            static_cast<std::int32_t>(info.rcMonitor.left),
            static_cast<std::int32_t>(info.rcMonitor.top),
            static_cast<std::int32_t>(info.rcMonitor.right),
            static_cast<std::int32_t>(info.rcMonitor.bottom),
        });
    }
    return TRUE;
}

BOOL CALLBACK findSecondaryCallback(HWND hwnd, LPARAM param) {
    auto* state = reinterpret_cast<SecondarySearch*>(param);
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[64]{};
    int n = GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (n > 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        RECT r{};
        if (GetWindowRect(hwnd, &r)) {
            const mm_runtime::RectPx tbRect{
                static_cast<std::int32_t>(r.left),
                static_cast<std::int32_t>(r.top),
                static_cast<std::int32_t>(r.right),
                static_cast<std::int32_t>(r.bottom),
            };
            const auto ownership = mm_runtime::classifyTaskbarOnMonitor(
                tbRect,
                state->targetBounds,
                state->allMonitors ? std::span<const mm_runtime::RectPx>(*state->allMonitors) : std::span<const mm_runtime::RectPx>{},
                state->autoHide);
            if (ownership.belongsToTarget) {
                state->hwnd = hwnd;
                state->rect = r;
                state->edge = ownership.edge;
                state->isRevealStrip = ownership.isRevealStrip;
                state->found = true;
                return FALSE;
            }
        }
    }
    return TRUE;
}

std::optional<RECT> probeAppIconsRect(HWND tbHwnd, const RECT& tbRect) {
    // 优先探测 MSTaskSwWClass / MSTaskListWClass（经典任务栏与部分 Win11 布局）
    if (HWND rebar = FindWindowExW(tbHwnd, nullptr, L"ReBarWindow32", nullptr)) {
        HWND taskSw = FindWindowExW(rebar, nullptr, L"MSTaskSwWClass", nullptr);
        HWND target = taskSw ? FindWindowExW(taskSw, nullptr, L"MSTaskListWClass", nullptr) : nullptr;
        if (!target) target = taskSw ? taskSw : rebar;
        RECT r{};
        if (target && GetWindowRect(target, &r) && r.right > r.left && r.right - r.left < (tbRect.right - tbRect.left) * 9 / 10) {
            return r;
        }
    }
    // 副屏任务栏常见子窗口 WorkerW -> MSTaskListWClass
    if (HWND worker = FindWindowExW(tbHwnd, nullptr, L"WorkerW", nullptr)) {
        if (HWND list = FindWindowExW(worker, nullptr, L"MSTaskListWClass", nullptr)) {
            RECT r{};
            if (GetWindowRect(list, &r) && r.right > r.left && r.right - r.left < (tbRect.right - tbRect.left) * 9 / 10) {
                return r;
            }
        }
    }
    return std::nullopt;
}

std::optional<RECT> extendedFrameBounds(HWND window) {
    RECT bounds{};
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
        bounds.right > bounds.left && bounds.bottom > bounds.top) {
        return bounds;
    }
    if (GetWindowRect(window, &bounds)) return bounds;
    return {};
}

struct ProcessIdentity {
    std::wstring imageBaseName;
    std::uint64_t createTime = 0;
};

ProcessIdentity queryProcessIdentity(DWORD pid) {
    ProcessIdentity id{};
    if (pid == 0) return id;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return id;
    wchar_t imagePath[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(imagePath);
    if (QueryFullProcessImageNameW(proc, 0, imagePath, &len) && len > 0) {
        const wchar_t* fileName = imagePath;
        for (const wchar_t* p = imagePath; *p; ++p) {
            if (*p == L'\\' || *p == L'/') fileName = p + 1;
        }
        id.imageBaseName = fileName;
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(proc, &created, &exited, &kernel, &user)) {
        id.createTime = (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) |
                        static_cast<std::uint64_t>(created.dwLowDateTime);
    }
    CloseHandle(proc);
    return id;
}

fullscreen::WindowRole classifyWindowRoleInternal(
    HWND hwnd,
    HWND selfWindow,
    DWORD winPid,
    std::wstring_view processFileName) {
    if (!hwnd) return fullscreen::WindowRole::NormalApp;
    const bool isSelf = (selfWindow && hwnd == selfWindow) || (winPid != 0 && winPid == GetCurrentProcessId());
    if (isSelf) return fullscreen::WindowRole::DotIsleSelf;

    const bool isShellWindow = (hwnd == GetShellWindow());
    wchar_t cls[96]{};
    const int clsLen = GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    const std::wstring_view className = (clsLen > 0) ? std::wstring_view(cls, static_cast<std::size_t>(clsLen)) : std::wstring_view{};
    return fullscreen::classifyWindowRoleByIdentity(className, processFileName, false, isShellWindow);
}
} // namespace

std::optional<TaskbarProbe> probeTaskbarForMonitor(HMONITOR monitor) {
    bool centered = isTaskbarCentered();
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    const bool autoHide = (SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) != 0;

    std::vector<mm_runtime::RectPx> allMonitors;
    EnumDisplayMonitors(nullptr, nullptr, collectMonitorRectsCallback, reinterpret_cast<LPARAM>(&allMonitors));

    MONITORINFO targetInfo{sizeof(targetInfo)};
    mm_runtime::RectPx targetBounds{};
    const bool hasTargetBounds = monitor && GetMonitorInfoW(monitor, &targetInfo) != FALSE;
    if (hasTargetBounds) {
        targetBounds = {
            static_cast<std::int32_t>(targetInfo.rcMonitor.left),
            static_cast<std::int32_t>(targetInfo.rcMonitor.top),
            static_cast<std::int32_t>(targetInfo.rcMonitor.right),
            static_cast<std::int32_t>(targetInfo.rcMonitor.bottom),
        };
    }

    if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        if (IsWindowVisible(primary)) {
            RECT tbRect{};
            if (GetWindowRect(primary, &tbRect)) {
                mm_runtime::TaskbarOwnership ownership{};
                if (hasTargetBounds) {
                    const mm_runtime::RectPx tbPx{
                        static_cast<std::int32_t>(tbRect.left),
                        static_cast<std::int32_t>(tbRect.top),
                        static_cast<std::int32_t>(tbRect.right),
                        static_cast<std::int32_t>(tbRect.bottom),
                    };
                    ownership = mm_runtime::classifyTaskbarOnMonitor(tbPx, targetBounds, allMonitors, autoHide);
                } else if (!monitor) {
                    ownership.belongsToTarget = true;
                    ownership.edge = mm_runtime::TaskbarEdge::Bottom;
                }
                if (ownership.belongsToTarget) {
                    std::optional<RECT> tray;
                    if (HWND trayWnd = FindWindowExW(primary, nullptr, L"TrayNotifyWnd", nullptr)) {
                        RECT trayRect{};
                        if (GetWindowRect(trayWnd, &trayRect)) tray = trayRect;
                    }
                    auto icons = probeAppIconsRect(primary, tbRect);
                    return TaskbarProbe{primary, tbRect, tray, centered, icons, ownership.edge, ownership.isRevealStrip};
                }
            }
        }
    }
    if (!hasTargetBounds) return {};
    SecondarySearch search{monitor, targetBounds, &allMonitors, autoHide};
    EnumWindows(findSecondaryCallback, reinterpret_cast<LPARAM>(&search));
    if (search.found) {
        auto icons = probeAppIconsRect(search.hwnd, search.rect);
        return TaskbarProbe{search.hwnd, search.rect, std::nullopt, centered, icons, search.edge, search.isRevealStrip};
    }
    return {};
}

fullscreen::WindowRole classifyFullscreenWindowRole(HWND hwnd, HWND selfWindow) {
    if (!hwnd) return fullscreen::WindowRole::NormalApp;
    DWORD winPid = 0;
    GetWindowThreadProcessId(hwnd, &winPid);
    if ((selfWindow && hwnd == selfWindow) || (winPid != 0 && winPid == GetCurrentProcessId())) {
        return fullscreen::WindowRole::DotIsleSelf;
    }
    const auto proc = queryProcessIdentity(winPid);
    return classifyWindowRoleInternal(hwnd, selfWindow, winPid, proc.imageBaseName);
}

fullscreen::WindowSnapshot collectFullscreenWindowSnapshot(HWND hwnd, HWND selfWindow) {
    fullscreen::WindowSnapshot snap{};
    if (!hwnd) return snap;
    snap.handle = static_cast<fullscreen::WindowHandle>(reinterpret_cast<std::uintptr_t>(hwnd));
    snap.exists = (IsWindow(hwnd) != FALSE);
    if (!snap.exists) return snap;

    DWORD winPid = 0;
    GetWindowThreadProcessId(hwnd, &winPid);
    snap.processId = static_cast<std::uint32_t>(winPid);
    const auto proc = queryProcessIdentity(winPid);
    snap.processCreateTime = proc.createTime;

    snap.visible = (IsWindowVisible(hwnd) != FALSE);
    snap.minimized = (IsIconic(hwnd) != FALSE);
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        snap.cloaked = (cloaked != 0);
    }
    snap.role = classifyWindowRoleInternal(hwnd, selfWindow, winPid, proc.imageBaseName);

    if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL)) {
        snap.monitor = static_cast<fullscreen::MonitorId>(reinterpret_cast<std::uintptr_t>(mon));
    }

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    snap.captionedMaximized = ((style & WS_CAPTION) == WS_CAPTION) && (IsZoomed(hwnd) != FALSE);
    if (auto bounds = extendedFrameBounds(hwnd)) {
        snap.bounds = {bounds->left, bounds->top, bounds->right, bounds->bottom};
    }
    return snap;
}

fullscreen::EvaluationResult evaluateFullscreenOnMonitor(
    HMONITOR monitor,
    HWND selfWindow,
    bool enabled,
    fullscreen::FullscreenGuard& guard) {
    fullscreen::EvaluationInput input{};
    input.enabled = enabled;

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) {
        guard.reset();
        return fullscreen::EvaluationResult{
            false,
            false,
            0,
            0,
            enabled ? fullscreen::TransitionReason::Inactive : fullscreen::TransitionReason::DisabledByConfig,
        };
    }

    input.islandMonitor = static_cast<fullscreen::MonitorId>(reinterpret_cast<std::uintptr_t>(monitor));
    input.islandMonitorBounds = {
        info.rcMonitor.left,
        info.rcMonitor.top,
        info.rcMonitor.right,
        info.rcMonitor.bottom,
    };
    input.coverTolerancePx = 2;
    input.foreground = collectFullscreenWindowSnapshot(GetForegroundWindow(), selfWindow);
    if (enabled && guard.triggerWindow() != 0) {
        HWND rememberedHwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(guard.triggerWindow()));
        input.remembered = collectFullscreenWindowSnapshot(rememberedHwnd, selfWindow);
    }
    return guard.evaluate(input);
}

bool shouldSuppressTaskbar(
    HMONITOR monitor,
    const std::optional<TaskbarProbe>& probe,
    HWND selfWindow,
    fullscreen::FullscreenGuard* guard,
    bool enableFullscreenSuppression) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    bool autoHide = (SHAppBarMessage(ABM_GETSTATE, &data) & ABS_AUTOHIDE) != 0;
    if (!probe) return true;
    if (mm_runtime::isVerticalTaskbar(probe->edge)) return true;
    if (autoHide && (probe->isRevealStrip || revealStrip(probe->taskbar, info.rcMonitor))) return true;
    if (!enableFullscreenSuppression) {
        if (guard) guard->reset();
        return false;
    }
    if (guard) {
        return evaluateFullscreenOnMonitor(monitor, selfWindow, true, *guard).active;
    }
    fullscreen::FullscreenGuard statelessGuard;
    return evaluateFullscreenOnMonitor(monitor, selfWindow, true, statelessGuard).active;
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
