#pragma once

#include "usb_system_core.h"

namespace island::usb_system {

// Queries the real Windows system/windows/boot/app drive letters so callers
// never rely on an empty/default SystemDriveContext.
SystemDriveContext querySystemDriveContextWin32();

// Returns a Win32-backed UsbActionDispatcher (real CM_Request_Device_EjectW /
// IOCTL_STORAGE_EJECT_MEDIA / ShellExecuteW).
UsbActionDispatcher makeWin32UsbDispatcher();

// Returns a Win32/WinRT-backed SystemToggleDispatcher (Bluetooth/Wi-Fi via WinRT
// Radio API, Night Light via HKCU CloudStore registry, Mic Mute via CoreAudio).
SystemToggleDispatcher makeWin32SystemToggleDispatcher();

}  // namespace island::usb_system
