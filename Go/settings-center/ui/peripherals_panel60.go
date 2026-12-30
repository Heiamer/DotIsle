package ui

import (
	"fmt"

	"dotisle/settings/island"
)

// refreshPeripherals queries real audio outputs, paired Bluetooth devices, and
// removable USB drives from island-core asynchronously. Zero fake fallback data.
func (a *App) refreshPeripherals() {
	if !a.Connected {
		a.peripherals.LastError = "未连接到核心服务，无法读取实时外设列表"
		a.requestRebuild()
		return
	}
	a.startAsync(func() {
		audioReply, audioErr := island.Request("audioOutputList", nil)
		btReply, btErr := island.Request("bluetoothDeviceList", nil)
		usbReply, usbErr := island.Request("usbList", nil)
		a.applyAsync(func() {
			var errMsg string
			if audioErr == nil && audioReply != nil {
				a.peripherals.AudioDevices = ParseAudioOutputList(audioReply)
			} else if audioErr != nil {
				errMsg = "音频设备读取失败：" + audioErr.Error()
			}
			if btErr == nil && btReply != nil {
				a.peripherals.BluetoothDevices = ParseBluetoothDeviceList(btReply)
			} else if btErr != nil && errMsg == "" {
				errMsg = "蓝牙设备读取失败：" + btErr.Error()
			}
			if usbErr == nil && usbReply != nil {
				a.peripherals.UsbDrives = ParseUsbDriveList(usbReply)
			} else if usbErr != nil && errMsg == "" {
				errMsg = "USB 存储读取失败：" + usbErr.Error()
			}
			a.peripherals.LastError = errMsg
			a.peripherals.Loaded = true
			a.requestRebuild()
		})
	})
}

func (a *App) switchAudioOutput(deviceID string) {
	if !a.Connected || deviceID == "" {
		return
	}
	a.startAsync(func() {
		reply, err := island.Request("audioOutputSwitch", map[string]any{"deviceId": deviceID})
		a.applyAsync(func() {
			if err != nil {
				a.peripherals.LastError = "切换音频输出失败：" + err.Error()
			} else if reply["success"] != true {
				a.peripherals.LastError = stateString(reply, "切换音频输出失败", "message")
			} else {
				a.peripherals.LastError = ""
				a.peripherals.LastMessage = stateString(reply, "已切换默认音频输出设备", "message")
			}
			a.refreshPeripherals()
		})
	})
}

func (a *App) controlBluetoothDevice(deviceID, action string) {
	if !a.Connected || deviceID == "" {
		return
	}
	if action == "" {
		action = "toggle"
	}
	a.startAsync(func() {
		reply, err := island.Request("bluetoothDeviceControl", map[string]any{"deviceId": deviceID, "action": action})
		a.applyAsync(func() {
			if err != nil {
				a.peripherals.LastError = "蓝牙设备操作失败：" + err.Error()
			} else if reply["success"] != true {
				a.peripherals.LastError = stateString(reply, "蓝牙设备操作失败", "message")
			} else {
				a.peripherals.LastError = ""
				a.peripherals.LastMessage = stateString(reply, "蓝牙设备状态已更新", "message")
			}
			a.refreshPeripherals()
		})
	})
}

func (a *App) usbDriveAction(command, drive string) {
	if !a.Connected || drive == "" {
		return
	}
	a.startAsync(func() {
		reply, err := island.Request(command, map[string]any{"drive": drive})
		a.applyAsync(func() {
			if err != nil {
				a.peripherals.LastError = "USB 设备操作失败：" + err.Error()
			} else if reply["success"] != true {
				a.peripherals.LastError = stateString(reply, "USB 设备操作失败", "message")
			} else {
				a.peripherals.LastError = ""
				a.peripherals.LastMessage = stateString(reply, "USB 设备操作已完成", "message")
			}
			a.refreshPeripherals()
		})
	})
}

// peripheralsCard60 renders the real-time Audio Output, Bluetooth Device, and
// Removable USB Drive quick-control panel inside Overview.
func (a *App) peripheralsCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "sliders", "音频与外设快控", x, y, w)
	Button60(t, "peripherals-refresh", x+w-78, y+14, 62, 26, "刷新", "", ButtonKindInset, a.Connected, func() {
		a.refreshPeripherals()
	})
	if a.peripherals.LastError != "" {
		label60(a.peripherals.LastError, x+16, top-2, 11, t.red, 500, w-32)
		top += 18
	} else if a.peripherals.LastMessage != "" {
		label60(a.peripherals.LastMessage, x+16, top-2, 11, t.blue, 500, w-32)
		top += 18
	}

	colGap := float32(12)
	colW := (w - 32 - colGap*2) / 3
	if w < 640 {
		colW = w - 32
	}

	// Column 1: Audio Output Devices
	ax := x + 16
	label60(fmt.Sprintf("音频输出 (%d)", len(a.peripherals.AudioDevices)), ax, top, 12, t.secondary, 600, colW)
	ay := top + 22
	if len(a.peripherals.AudioDevices) == 0 {
		hint := "点击右上角「刷新」读取输出设备"
		if a.peripherals.Loaded {
			hint = "当前未检测到可用音频输出设备"
		}
		label60(hint, ax, ay, 11, t.muted, 400, colW)
	} else {
		for i, dev := range a.peripherals.AudioDevices {
			if i >= 3 {
				break
			}
			devID := dev.ID
			kind := ButtonKindInset
			prefix := ""
			if dev.IsDefaultMultimedia || dev.IsDefaultConsole {
				kind = ButtonKindChipOn
				prefix = "✓ "
			}
			Button60(t, "audio-out-"+devID, ax, ay, colW, 28, prefix+dev.Name, "", kind, a.Connected, func() {
				a.switchAudioOutput(devID)
			})
			ay += 34
		}
	}

	// Column 2: Paired Bluetooth Devices
	bx := ax + colW + colGap
	by := top
	if w < 640 {
		bx = ax
		by = ay + 12
	}
	label60(fmt.Sprintf("蓝牙设备 (%d)", len(a.peripherals.BluetoothDevices)), bx, by, 12, t.secondary, 600, colW)
	by += 22
	if len(a.peripherals.BluetoothDevices) == 0 {
		hint := "点击「刷新」查看已配对蓝牙设备"
		if a.peripherals.Loaded {
			hint = "当前无已配对蓝牙设备"
		}
		label60(hint, bx, by, 11, t.muted, 400, colW)
	} else {
		for i, dev := range a.peripherals.BluetoothDevices {
			if i >= 3 {
				break
			}
			devID := dev.ID
			action := "connect"
			btnLabel := "连接"
			kind := ButtonKindInset
			if dev.Connected {
				action = "disconnect"
				btnLabel = "断开"
				kind = ButtonKindChipOn
			}
			title := dev.Name
			if bat := FormatBluetoothBatteryLabel(dev.BatteryPercent); bat != "" {
				title += " · " + bat
			}
			label60(title, bx, by+5, 12, t.text, 500, max(40, colW-62))
			Button60(t, "bt-ctl-"+devID, bx+colW-56, by, 56, 26, btnLabel, "", kind, a.Connected, func() {
				a.controlBluetoothDevice(devID, action)
			})
			by += 34
		}
	}

	// Column 3: Removable USB Drives
	ux := bx + colW + colGap
	uy := top
	if w < 640 {
		ux = ax
		uy = by + 12
	}
	label60(fmt.Sprintf("可移动存储 (%d)", len(a.peripherals.UsbDrives)), ux, uy, 12, t.secondary, 600, colW)
	uy += 22
	if len(a.peripherals.UsbDrives) == 0 {
		hint := "暂无接入的 USB 可移动磁盘"
		label60(hint, ux, uy, 11, t.muted, 400, colW)
	} else {
		for i, drv := range a.peripherals.UsbDrives {
			if i >= 3 {
				break
			}
			letter := drv.DriveLetter
			label60(FormatUsbDriveTitle(drv), ux, uy+5, 12, t.text, 500, max(40, colW-108))
			Button60(t, "usb-open-"+letter, ux+colW-102, uy, 48, 26, "打开", "", ButtonKindInset, a.Connected, func() {
				a.usbDriveAction("usbOpen", letter)
			})
			Button60(t, "usb-eject-"+letter, ux+colW-50, uy, 50, 26, "弹出", "", ButtonKindInset, a.Connected && !drv.IsSystem, func() {
				a.usbDriveAction("usbEject", letter)
			})
			uy += 34
		}
	}
}
