#pragma once

#include <cstdint>
#include <string_view>

namespace island {

/// Input parameters for scoping EVENT_OBJECT_LOCATIONCHANGE to the active foreground process/thread.
struct LocationHookInputs {
    bool hideFullscreen = false;
    bool avoidMaximized = false;
    bool sessionLocked = false;
    std::uint32_t selfPid = 0;
    std::uint32_t foregroundPid = 0;
    std::uint32_t foregroundTid = 0;
    std::wstring_view foregroundClassName{};
};

/// Resolved target for EVENT_OBJECT_LOCATIONCHANGE hook binding.
struct LocationHookTarget {
    bool shouldHook = false;
    std::uint32_t pid = 0;
    std::uint32_t tid = 0;

    bool operator==(const LocationHookTarget&) const noexcept = default;
};

/// Returns true for Windows shell/desktop windows that should never be tracked with a location hook.
[[nodiscard]] constexpr bool isShellDesktopClass(std::wstring_view className) noexcept {
    return className == L"Progman" || className == L"WorkerW" || className == L"Shell_TrayWnd" ||
           className == L"Shell_SecondaryTrayWnd";
}

/// Computes whether EVENT_OBJECT_LOCATIONCHANGE should be attached and which (pid, tid) it targets.
/// Never returns (shouldHook = true, pid = 0, tid = 0).
[[nodiscard]] constexpr LocationHookTarget computeLocationHookTarget(const LocationHookInputs& in) noexcept {
    if ((!in.hideFullscreen && !in.avoidMaximized) || in.sessionLocked) {
        return LocationHookTarget{};
    }
    if (in.foregroundPid == 0 || in.foregroundTid == 0 || in.foregroundPid == in.selfPid) {
        return LocationHookTarget{};
    }
    if (isShellDesktopClass(in.foregroundClassName)) {
        return LocationHookTarget{};
    }
    return LocationHookTarget{true, in.foregroundPid, in.foregroundTid};
}

/// Input parameters for on-demand RIDEV_INPUTSINK raw keyboard subscription (Caps/Num Lock OSD).
struct RawKeyboardPolicyInputs {
    bool isTestPipe = false;
    bool activityEnabled = false;
    bool osdEnabled = false;
    bool manualHidden = false;
    bool sessionLocked = false;
    bool fullscreen = false;
};

/// Returns true only when lock-key OSD monitoring is actively needed.
[[nodiscard]] constexpr bool shouldSubscribeRawKeyboard(const RawKeyboardPolicyInputs& in) noexcept {
    return !in.isTestPipe && in.activityEnabled && in.osdEnabled && !in.manualHidden && !in.sessionLocked &&
           !in.fullscreen;
}

/// Returns true when fullscreen-hide or maximized-avoidance settings change on an activity update,
/// requiring an immediate one-shot shell fullscreen probe to clear any stale fullscreen state.
[[nodiscard]] constexpr bool shouldRequestShellProbeOnActivityChange(bool oldHideFullscreen, bool oldAvoidMaximized,
                                                                     bool newHideFullscreen,
                                                                     bool newAvoidMaximized) noexcept {
    return (oldHideFullscreen != newHideFullscreen) || (oldAvoidMaximized != newAvoidMaximized);
}

} // namespace island
