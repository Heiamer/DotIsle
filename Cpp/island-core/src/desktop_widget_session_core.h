#pragma once

// 纯 C++23 桌面小组件宿主系统事件（锁屏/解锁、休眠/唤醒、RDP 重连、TaskbarCreated）状态机（零 Win32 依赖）。

#include <cstdint>

namespace island::desktop_widget {

enum class DesktopSystemEvent : std::uint8_t {
    SessionLock = 0,
    SessionUnlock,
    ConsoleConnect,
    RemoteConnect,
    PowerSuspend,
    PowerResume,
    TaskbarCreated,
};

struct DesktopSessionTransition {
    bool suspended = false;
    bool invalidateWallpaper = false;
    bool reanchorBottom = false;
    bool markNeedsPlacement = false;
    bool markDirty = false;
    bool wakeLoop = false;
};

class DesktopSessionState {
public:
    [[nodiscard]] constexpr bool isSessionLocked() const noexcept { return sessionLocked_; }
    [[nodiscard]] constexpr bool isPowerSuspended() const noexcept { return powerSuspended_; }
    [[nodiscard]] constexpr bool isSuspended() const noexcept { return sessionLocked_ || powerSuspended_; }

    constexpr void reset() noexcept {
        sessionLocked_ = false;
        powerSuspended_ = false;
    }

    [[nodiscard]] constexpr DesktopSessionTransition onEvent(DesktopSystemEvent ev) noexcept {
        DesktopSessionTransition tr{};
        switch (ev) {
        case DesktopSystemEvent::SessionLock:
            sessionLocked_ = true;
            tr.suspended = isSuspended();
            tr.wakeLoop = true;
            break;
        case DesktopSystemEvent::PowerSuspend:
            powerSuspended_ = true;
            tr.suspended = isSuspended();
            tr.wakeLoop = true;
            break;
        case DesktopSystemEvent::SessionUnlock:
            sessionLocked_ = false;
            tr.suspended = isSuspended();
            tr.wakeLoop = true;
            if (!tr.suspended) {
                tr.invalidateWallpaper = true;
                tr.reanchorBottom = true;
                tr.markNeedsPlacement = true;
                tr.markDirty = true;
            }
            break;
        case DesktopSystemEvent::PowerResume:
            powerSuspended_ = false;
            tr.suspended = isSuspended();
            tr.wakeLoop = true;
            if (!tr.suspended) {
                tr.invalidateWallpaper = true;
                tr.reanchorBottom = true;
                tr.markNeedsPlacement = true;
                tr.markDirty = true;
            }
            break;
        case DesktopSystemEvent::ConsoleConnect:
        case DesktopSystemEvent::RemoteConnect:
            sessionLocked_ = false;
            powerSuspended_ = false;
            tr.suspended = false;
            tr.invalidateWallpaper = true;
            tr.reanchorBottom = true;
            tr.markNeedsPlacement = true;
            tr.markDirty = true;
            tr.wakeLoop = true;
            break;
        case DesktopSystemEvent::TaskbarCreated:
            tr.suspended = isSuspended();
            tr.invalidateWallpaper = true;
            tr.reanchorBottom = true;
            tr.markNeedsPlacement = true;
            tr.markDirty = true;
            tr.wakeLoop = true;
            break;
        }
        return tr;
    }

private:
    bool sessionLocked_ = false;
    bool powerSuspended_ = false;
};

} // namespace island::desktop_widget
