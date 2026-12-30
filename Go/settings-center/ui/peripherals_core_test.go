package ui

import "testing"

func TestPeripheralsParsersAndHonestFormatting(t *testing.T) {
	audio := ParseAudioOutputList(map[string]any{
		"devices": []any{
			map[string]any{
				"id":                      "{0.0.0.00000000}.{1}",
				"name":                    "扬声器 (Realtek)",
				"isDefaultConsole":        true,
				"isDefaultMultimedia":     true,
				"isDefaultCommunications": false,
				"active":                  true,
			},
			map[string]any{
				"id":   "",
				"name": "invalid-no-id",
			},
		},
	})
	if len(audio) != 1 || audio[0].Name != "扬声器 (Realtek)" || !audio[0].IsDefaultMultimedia {
		t.Fatalf("unexpected audio list: %+v", audio)
	}

	bt := ParseBluetoothDeviceList(map[string]any{
		"devices": []any{
			map[string]any{
				"id":             "bt-1",
				"name":           "WH-1000XM5",
				"address":        "AA:BB:CC:DD:EE:FF",
				"paired":         true,
				"connected":      true,
				"isAudio":        true,
				"batteryPercent": float64(85),
			},
			map[string]any{
				"id":             "bt-2",
				"name":           "MX Master",
				"paired":         true,
				"connected":      false,
				"batteryPercent": float64(-1),
			},
		},
	})
	if len(bt) != 2 {
		t.Fatalf("unexpected bt len: %d", len(bt))
	}
	if FormatBluetoothBatteryLabel(bt[0].BatteryPercent) != "电量 85%" {
		t.Fatalf("unexpected battery label: %q", FormatBluetoothBatteryLabel(bt[0].BatteryPercent))
	}
	// 严禁伪造电量：-1 必须返回空字符串
	if FormatBluetoothBatteryLabel(bt[1].BatteryPercent) != "" {
		t.Fatalf("expected empty battery label for unavailable reading, got %q", FormatBluetoothBatteryLabel(bt[1].BatteryPercent))
	}

	usb := ParseUsbDriveList(map[string]any{
		"drives": []any{
			map[string]any{
				"driveLetter": "E:\\",
				"volumeLabel": "工作盘",
				"fileSystem":  "exFAT",
				"isSystem":    false,
			},
			map[string]any{
				"driveLetter": "F",
				"volumeLabel": "",
				"isSystem":    false,
			},
		},
	})
	if len(usb) != 2 {
		t.Fatalf("unexpected usb len: %d", len(usb))
	}
	if got := FormatUsbDriveTitle(usb[0]); got != "工作盘 (E:)" {
		t.Fatalf("unexpected usb[0] title: %q", got)
	}
	if got := FormatUsbDriveTitle(usb[1]); got != "可移动磁盘 (F:)" {
		t.Fatalf("unexpected usb[1] title: %q", got)
	}
}
