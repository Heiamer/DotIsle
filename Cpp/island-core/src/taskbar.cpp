#include "taskbar.h"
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
    if (availableWidthDp < 150.0) return TaskbarSpaceTier::Hidden;
    if (availableWidthDp < 260.0) return TaskbarSpaceTier::Compact;
    return TaskbarSpaceTier::Full;
}

DockPlacement computeDockPlacement(
    const TaskbarProbe& probe,
    std::wstring_view alignMode,
    double positionPct,
    double hostWidthDp,
    double capsuleWidthDp,
    double cardWidthDp,
    double scale,
    bool autoAvoidIcons) {
    scale = std::max(1.0, scale);
    const auto& tb = probe.taskbar;
    double tbW = static_cast<double>(std::max<long>(320, tb.right - tb.left));
    // 适配 Win11 小任务栏（下限放宽至 32dp）
    double tbHDp = std::clamp(static_cast<double>(tb.bottom - tb.top) / scale, 32.0, 76.0);
    double cardPx = cardWidthDp * scale;
    double hostPx = hostWidthDp * scale;
    double padPx = 12.0 * scale;

    double trayLeft = std::max(static_cast<double>(tb.left), static_cast<double>(tb.right) - 180.0 * scale);
    if (probe.tray) {
        double candidate = static_cast<double>(probe.tray->left);
        if (candidate > static_cast<double>(tb.left) + 80.0 * scale && candidate <= static_cast<double>(tb.right)) {
            trayLeft = candidate;
        }
    }

    // 计算自动避让可用空白区（[slotLeft, slotRight]）
    double slotLeft = static_cast<double>(tb.left) + padPx;
    double slotRight = std::max(slotLeft, trayLeft - padPx);
    bool useRightSlot = !probe.centered;

    if (autoAvoidIcons) {
        if (probe.appIcons && probe.appIcons->right > probe.appIcons->left) {
            double iconsLeft = std::clamp(static_cast<double>(probe.appIcons->left),
                static_cast<double>(tb.left), trayLeft);
            double iconsRight = std::clamp(static_cast<double>(probe.appIcons->right),
                iconsLeft, trayLeft);
            double leftGap = std::max(0.0, iconsLeft - (static_cast<double>(tb.left) + padPx));
            double rightGap = std::max(0.0, (trayLeft - padPx) - iconsRight);
            if (alignMode == L"Left") {
                slotLeft = static_cast<double>(tb.left) + padPx;
                slotRight = std::max(slotLeft, iconsLeft - 8.0 * scale);
                useRightSlot = false;
            } else if (alignMode == L"Right") {
                slotLeft = iconsRight + 8.0 * scale;
                slotRight = std::max(slotLeft, trayLeft - padPx);
                useRightSlot = true;
            } else if (alignMode != L"Free") {
                // Auto：优先选更宽敞的一侧空白区（居中任务栏通常左侧空白干净）
                if (probe.centered && leftGap >= 150.0 * scale) {
                    slotLeft = static_cast<double>(tb.left) + padPx;
                    slotRight = iconsLeft - 8.0 * scale;
                    useRightSlot = false;
                } else if (rightGap >= leftGap) {
                    slotLeft = iconsRight + 8.0 * scale;
                    slotRight = trayLeft - padPx;
                    useRightSlot = true;
                } else {
                    slotLeft = static_cast<double>(tb.left) + padPx;
                    slotRight = iconsLeft - 8.0 * scale;
                    useRightSlot = false;
                }
            }
        } else if (probe.centered && alignMode != L"Free") {
            // Win11 XAML 居中任务栏若未暴露经典 MSTaskSwWClass，按居中图标群估算左/右侧空白
            double centerHalf = std::min(tbW * 0.22, 240.0 * scale);
            double tbMid = (static_cast<double>(tb.left) + static_cast<double>(tb.right)) * 0.5;
            if (alignMode == L"Right") {
                slotLeft = tbMid + centerHalf;
                slotRight = std::max(slotLeft, trayLeft - padPx);
                useRightSlot = true;
            } else {
                slotLeft = static_cast<double>(tb.left) + padPx;
                slotRight = std::max(slotLeft, tbMid - centerHalf);
                useRightSlot = false;
            }
        }
    }

    double availableWidthDp = std::max(0.0, (slotRight - slotLeft) / scale);
    TaskbarSpaceTier spaceTier = autoAvoidIcons
        ? classifyTaskbarSpace(availableWidthDp)
        : TaskbarSpaceTier::Full;

    double effCapWidthDp = capsuleWidthDp;
    if (spaceTier == TaskbarSpaceTier::Compact) {
        effCapWidthDp = std::clamp(availableWidthDp - 8.0, 140.0, 248.0);
    } else if (spaceTier == TaskbarSpaceTier::Full && autoAvoidIcons && availableWidthDp > 0.0) {
        effCapWidthDp = render_lifecycle::clampTaskbarFullCapsuleWidthDp(capsuleWidthDp, availableWidthDp);
    }

    double capPx = effCapWidthDp * scale;
    double minCenter = std::min(
        slotLeft + capPx * 0.5,
        static_cast<double>(tb.right) - capPx * 0.5 - 8.0 * scale);
    double maxCenter = std::max(minCenter, slotRight - capPx * 0.5);

    double targetCapsuleCenterPx = minCenter;
    if (alignMode == L"Left") {
        targetCapsuleCenterPx = minCenter;
    } else if (alignMode == L"Right") {
        targetCapsuleCenterPx = maxCenter;
    } else if (alignMode == L"Free") {
        double freeMin = static_cast<double>(tb.left) + padPx + capPx * 0.5;
        double freeMax = std::max(freeMin, trayLeft - padPx - capPx * 0.5);
        double t = std::clamp(positionPct / 100.0, 0.0, 1.0);
        targetCapsuleCenterPx = freeMin + (freeMax - freeMin) * t;
    } else {
        targetCapsuleCenterPx = useRightSlot ? maxCenter : minCenter;
    }

    double desiredCardLeft = (alignMode == L"Right" || useRightSlot)
        ? (trayLeft - padPx - cardPx)
        : (targetCapsuleCenterPx - cardPx * 0.5);
    double clampedCardLeft = render_lifecycle::clampTaskbarCardLeftPx(
        desiredCardLeft,
        static_cast<double>(tb.left),
        static_cast<double>(tb.right),
        cardPx,
        scale);
    double cardCenterPx = clampedCardLeft + cardPx * 0.5;

    double minHostLeft = static_cast<double>(tb.left);
    double maxHostLeft = std::max(minHostLeft, static_cast<double>(tb.left) + tbW - hostPx);
    double desiredHostLeft = (alignMode == L"Right" || useRightSlot)
        ? (trayLeft - hostPx)
        : ((targetCapsuleCenterPx + cardCenterPx) * 0.5 - hostPx * 0.5);
    double winLeftPx = std::clamp(desiredHostLeft, minHostLeft, maxHostLeft);

    return DockPlacement{
        static_cast<int>(std::llround(winLeftPx)),
        static_cast<int>(tb.bottom),
        tbHDp,
        (targetCapsuleCenterPx - winLeftPx) / scale,
        (cardCenterPx - winLeftPx) / scale,
        availableWidthDp,
        spaceTier,
        effCapWidthDp,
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
    geom.spaceTier = dock.spaceTier;
    geom.showControls = (dock.spaceTier == TaskbarSpaceTier::Full);
    geom.taskbarHeightDp = static_cast<float>(std::clamp(dock.taskbarHeightDp, 32.0, 76.0));
    constexpr float cardGap = 10.f;
    float capW = (dock.spaceTier == TaskbarSpaceTier::Compact && dock.effectiveCapsuleWidthDp > 0.0)
        ? std::clamp(static_cast<float>(dock.effectiveCapsuleWidthDp), 140.f, 640.f)
        : std::clamp(capsuleWidthDp, 140.f, 640.f);
    // Win11 小任务栏（32dp）下自动压薄胶囊高度，防止视觉溢出
    float capH = std::min(taskbarStripHeight, std::max(28.f, geom.taskbarHeightDp - 4.f));
    float capX = std::clamp(static_cast<float>(dock.capsuleCenterDp) - capW * 0.5f, 4.f, taskbarCanvasWidth - capW - 4.f);
    float cardX = std::clamp(static_cast<float>(dock.cardCenterDp) - cardWidthDp * 0.5f, 4.f, taskbarCanvasWidth - cardWidthDp - 4.f);

    if (isTopDock) {
        float capY = (geom.taskbarHeightDp - capH) * 0.5f;
        float cardY = geom.taskbarHeightDp + cardGap;
        geom.capsule = {capX, capY, capW, capH};
        // 顶部任务栏：费茨定律热区向上延伸至 0px
        geom.capsuleHit = {capX, 0.f, capW, capY + capH};
        geom.card = {cardX, cardY, cardWidthDp, cardHeightDp};
    } else {
        float capY = taskbarCanvasHeight - geom.taskbarHeightDp + (geom.taskbarHeightDp - capH) * 0.5f;
        float cardY = taskbarCanvasHeight - geom.taskbarHeightDp - cardGap - cardHeightDp;
        geom.capsule = {capX, capY, capW, capH};
        // 底部任务栏：费茨定律热区向下延伸至任务栏底边 0px
        geom.capsuleHit = {capX, capY, capW, taskbarCanvasHeight - capY};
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

std::vector<mm_runtime::ZOrderWindowInfo> collectZOrderBaselineWindows(HWND selfWindow) {
    struct EnumCtx {
        HWND selfWindow = nullptr;
        DWORD selfPid = 0;
        std::vector<mm_runtime::ZOrderWindowInfo> windows;
    };
    EnumCtx ctx{};
    ctx.selfWindow = selfWindow;
    ctx.selfPid = GetCurrentProcessId();
    ctx.windows.reserve(64);

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            if (!c || !hwnd || !IsWindowVisible(hwnd)) return TRUE;

            mm_runtime::ZOrderWindowInfo info{};
            info.handle = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwnd));
            info.visible = true;
            info.minimized = (IsIconic(hwnd) != FALSE);
            if (info.minimized) return TRUE;

            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
                info.cloaked = (cloaked != 0);
            }
            if (info.cloaked) return TRUE;

            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            info.isSelfProcess = (pid != 0 && pid == c->selfPid);
            const auto role = classifyFullscreenWindowRole(hwnd, c->selfWindow);
            info.isShellOrSystem = (role != fullscreen::WindowRole::NormalApp);

            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            info.isTopmost = (exStyle & WS_EX_TOPMOST) != 0;
            info.isToolWindow = (exStyle & WS_EX_TOOLWINDOW) != 0;
            info.isTransparent = (exStyle & WS_EX_TRANSPARENT) != 0;
            info.isNoActivate = (exStyle & WS_EX_NOACTIVATE) != 0;
            info.isOwned = (GetWindow(hwnd, GW_OWNER) != nullptr);
            info.zoomed = (IsZoomed(hwnd) != FALSE);
            info.captionedMaximized = ((style & WS_CAPTION) == WS_CAPTION) && info.zoomed;

            if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL)) {
                info.monitorId = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(mon));
            }

            RECT frameRect{};
            if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frameRect, sizeof(frameRect)))) {
                GetWindowRect(hwnd, &frameRect);
            }
            info.frameBounds = {frameRect.left, frameRect.top, frameRect.right, frameRect.bottom};

            RECT clientRect{};
            if (GetClientRect(hwnd, &clientRect)) {
                POINT pts[2] = {{clientRect.left, clientRect.top}, {clientRect.right, clientRect.bottom}};
                MapWindowPoints(hwnd, nullptr, pts, 2);
                info.clientBounds = {pts[0].x, pts[0].y, pts[1].x, pts[1].y};
            }
            c->windows.push_back(info);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.windows;
}

fullscreen::EvaluationResult evaluateFullscreenOnMonitor(
    HMONITOR monitor,
    HWND selfWindow,
    bool enabled,
    fullscreen::FullscreenGuard& guard,
    std::span<const mm_runtime::ZOrderWindowInfo> zOrderBaseline) {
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
    fullscreen::EvaluationResult res = guard.evaluate(input);
    if (enabled && !res.active && guard.triggerWindow() == 0 && !zOrderBaseline.empty()) {
        const mm_runtime::RectPx monRectPx{
            input.islandMonitorBounds.left,
            input.islandMonitorBounds.top,
            input.islandMonitorBounds.right,
            input.islandMonitorBounds.bottom,
        };
        if (const auto baselineHit = mm_runtime::findMonitorFullscreenZOrderTrigger(
                input.islandMonitor, monRectPx, std::nullopt, zOrderBaseline, input.coverTolerancePx);
            baselineHit.has_value() && baselineHit->handle != 0) {
            const fullscreen::WindowSnapshot baselineSnap =
                (input.foreground.handle == baselineHit->handle && input.foreground.exists)
                    ? input.foreground
                    : collectFullscreenWindowSnapshot(
                          reinterpret_cast<HWND>(static_cast<std::uintptr_t>(baselineHit->handle)),
                          selfWindow);
            const fullscreen::EvaluationResult seeded = guard.seedFromBaseline(
                baselineSnap, input.islandMonitor, input.islandMonitorBounds, input.coverTolerancePx);
            if (seeded.active) {
                res = seeded;
            }
        }
    }
    return res;
}

bool shouldSuppressTaskbar(
    HMONITOR monitor,
    const std::optional<TaskbarProbe>& probe,
    HWND selfWindow,
    fullscreen::FullscreenGuard* guard,
    bool enableFullscreenSuppression,
    std::span<const mm_runtime::ZOrderWindowInfo> zOrderBaseline) {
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
        return evaluateFullscreenOnMonitor(monitor, selfWindow, true, *guard, zOrderBaseline).active;
    }
    fullscreen::FullscreenGuard statelessGuard;
    return evaluateFullscreenOnMonitor(monitor, selfWindow, true, statelessGuard, zOrderBaseline).active;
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
