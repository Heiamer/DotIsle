#pragma once

#include "usb_system_core.h"
#include "bluetooth_device_core.h"

namespace island::usb_system {

// Returns a Win32-backed UsbActionDispatcher (real CM_Request_Device_EjectW /
// IOCTL_STORAGE_EJECT_MEDIA / ShellExecuteW).
UsbActionDispatcher makeWin32UsbDispatcher();

// Returns a Win32/WinRT-backed SystemToggleDispatcher (Bluetooth/Wi-Fi via WinRT
// Radio API, Night Light via HKCU CloudStore registry, Mic Mute via CoreAudio).
SystemToggleDispatcher makeWin32SystemToggleDispatcher();

// Returns a Win32 Bluetooth API backed single-device connect/disconnect dispatcher.
bluetooth_device::BluetoothDeviceDispatcher makeWin32BluetoothDeviceDispatcher();

}  // namespace island::usb_system
