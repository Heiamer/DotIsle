#pragma once

#include <cstdint>
#include <string_view>

namespace island::fullscreen_detector {

/// Pure C++23 rectangle representation (zero Win32 header dependency).
struct BoundsRect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    [[nodiscard]] constexpr bool valid() const noexcept { return right > left && bottom > top; }
};

/// Mirrors Win32 QUERY_USER_NOTIFICATION_STATE without requiring <shellapi.h>.
enum class NotificationState : std::uint32_t {
    Unknown = 0,
    NotPresent = 1,           // QUNS_NOT_PRESENT
    Busy = 2,                 // QUNS_BUSY
    RunningD3DFullScreen = 3, // QUNS_RUNNING_D3D_FULL_SCREEN
    PresentationMode = 4,     // QUNS_PRESENTATION_MODE
    AcceptsNotifications = 5, // QUNS_ACCEPTS_NOTIFICATIONS
    QuietTime = 6,            // QUNS_QUIET_TIME
    App = 7,                  // QUNS_APP
};

/// Default ±2px tolerance for DWMWA_EXTENDED_FRAME_BOUNDS borderless fullscreen coverage.
inline constexpr std::int32_t kDefaultFullscreenTolerancePx = 2;

/// Returns true if the foreground window class belongs to the Windows desktop/taskbar shell
/// or DotIsle's own overlay/widget surfaces and must never be classified as fullscreen.
[[nodiscard]] constexpr bool isExcludedFullscreenWindowClass(std::wstring_view className) noexcept {
    if (className == L"Progman" || className == L"WorkerW" || className == L"Shell_TrayWnd" ||
        className == L"Shell_SecondaryTrayWnd") {
        return true;
    }
    return className.starts_with(L"DotIsle.");
}

/// Returns true when windowBounds covers monitorBounds within ±tolerancePx on all four edges.
[[nodiscard]] constexpr bool boundsCoverMonitor(BoundsRect windowBounds, BoundsRect monitorBounds,
                                                std::int32_t tolerancePx = kDefaultFullscreenTolerancePx) noexcept {
    if (!windowBounds.valid() || !monitorBounds.valid()) return false;
    const std::int32_t tol = tolerancePx < 0 ? 0 : tolerancePx;
    return windowBounds.left <= monitorBounds.left + tol && windowBounds.top <= monitorBounds.top + tol &&
           windowBounds.right >= monitorBounds.right - tol && windowBounds.bottom >= monitorBounds.bottom - tol;
}

/// Returns true when QUERY_USER_NOTIFICATION_STATE indicates a fullscreen or presentation state.
[[nodiscard]] constexpr bool isFullscreenNotificationState(NotificationState state) noexcept {
    return state == NotificationState::Busy || state == NotificationState::RunningD3DFullScreen ||
           state == NotificationState::PresentationMode;
}

/// Pure inputs for classifying whether the current foreground window is fullscreen on its monitor.
struct FullscreenEvalInput {
    bool hasForeground = false;
    bool isSelfOrShell = false;
    bool isIconic = false;
    std::wstring_view className{};
    bool hasWindowBounds = false;
    BoundsRect windowBounds{};
    bool hasMonitorBounds = false;
    BoundsRect monitorBounds{};
    bool hasNotificationState = false;
    NotificationState notificationState = NotificationState::Unknown;
    std::int32_t tolerancePx = kDefaultFullscreenTolerancePx;
};

/// Evaluates whether the foreground window represents an active fullscreen experience on its monitor.
/// Shell/desktop/taskbar/DotIsle classes are excluded before checking QUNS or bounds coverage.
[[nodiscard]] constexpr bool evaluateForegroundFullscreen(const FullscreenEvalInput& in) noexcept {
    if (!in.hasForeground || in.isSelfOrShell || in.isIconic) return false;
    if (isExcludedFullscreenWindowClass(in.className)) return false;
    if (in.hasNotificationState && isFullscreenNotificationState(in.notificationState)) return true;
    if (in.hasWindowBounds && in.hasMonitorBounds &&
        boundsCoverMonitor(in.windowBounds, in.monitorBounds, in.tolerancePx)) {
        return true;
    }
    return false;
}

/// Pure per-monitor fullscreen assignment helper: only the monitor matching activeFullscreenMonitor is active.
[[nodiscard]] constexpr bool isMonitorFullscreen(std::uintptr_t monitorHandle,
                                                 std::uintptr_t activeFullscreenMonitor) noexcept {
    return activeFullscreenMonitor != 0 && monitorHandle == activeFullscreenMonitor;
}

} // namespace island::fullscreen_detector
