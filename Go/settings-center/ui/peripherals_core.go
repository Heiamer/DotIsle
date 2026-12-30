package ui

import (
	"fmt"
	"strings"
)

// AudioOutputDeviceItem represents a real audio playback endpoint returned by audioOutputList.
type AudioOutputDeviceItem struct {
	ID                      string
	Name                    string
	IsDefaultConsole        bool
	IsDefaultMultimedia     bool
	IsDefaultCommunications bool
	Active                  bool
}

// BluetoothDeviceItem represents a real paired Bluetooth device returned by bluetoothDeviceList.
type BluetoothDeviceItem struct {
	ID             string
	Name           string
	Address        string
	Paired         bool
	Connected      bool
	IsAudio        bool
	IsBLE          bool
	BatteryPercent int // -1 when unavailable; never fabricated
}

// UsbDriveItem represents a real removable USB drive returned by usbList.
type UsbDriveItem struct {
	DriveLetter string
	VolumeLabel string
	FileSystem  string
	TotalBytes  int64
	FreeBytes   int64
	IsSystem    bool
}

// PeripheralsState holds the live control-center snapshot of audio outputs, Bluetooth devices, and USB drives.
type PeripheralsState struct {
	AudioDevices     []AudioOutputDeviceItem
	BluetoothDevices []BluetoothDeviceItem
	UsbDrives        []UsbDriveItem
	LastError        string
	LastMessage      string
	Loaded           bool
}

// ParseAudioOutputList parses the raw IPC reply of audioOutputList.
func ParseAudioOutputList(reply map[string]any) []AudioOutputDeviceItem {
	if reply == nil {
		return nil
	}
	raw, _ := reply["devices"].([]any)
	if len(raw) == 0 {
		return nil
	}
	out := make([]AudioOutputDeviceItem, 0, len(raw))
	for _, entry := range raw {
		m, ok := entry.(map[string]any)
		if !ok {
			continue
		}
		id := strings.TrimSpace(stateString(m, "", "id"))
		name := strings.TrimSpace(stateString(m, "", "name"))
		if id == "" || name == "" {
			continue
		}
		out = append(out, AudioOutputDeviceItem{
			ID:                      id,
			Name:                    name,
			IsDefaultConsole:        stateBool(m, "isDefaultConsole"),
			IsDefaultMultimedia:     stateBool(m, "isDefaultMultimedia"),
			IsDefaultCommunications: stateBool(m, "isDefaultCommunications"),
			Active:                  stateBool(m, "active"),
		})
	}
	return out
}

// ParseBluetoothDeviceList parses the raw IPC reply of bluetoothDeviceList.
func ParseBluetoothDeviceList(reply map[string]any) []BluetoothDeviceItem {
	if reply == nil {
		return nil
	}
	raw, _ := reply["devices"].([]any)
	if len(raw) == 0 {
		return nil
	}
	out := make([]BluetoothDeviceItem, 0, len(raw))
	for _, entry := range raw {
		m, ok := entry.(map[string]any)
		if !ok {
			continue
		}
		id := strings.TrimSpace(stateString(m, "", "id"))
		name := strings.TrimSpace(stateString(m, "", "name"))
		if id == "" || name == "" {
			continue
		}
		bat := -1
		if v, ok := stateFloat(m, "batteryPercent"); ok && v >= 0 && v <= 100 {
			bat = int(v)
		}
		out = append(out, BluetoothDeviceItem{
			ID:             id,
			Name:           name,
			Address:        strings.TrimSpace(stateString(m, "", "address")),
			Paired:         stateBool(m, "paired"),
			Connected:      stateBool(m, "connected"),
			IsAudio:        stateBool(m, "isAudio"),
			IsBLE:          stateBool(m, "isBle"),
			BatteryPercent: bat,
		})
	}
	return out
}

// ParseUsbDriveList parses the raw IPC reply of usbList.
func ParseUsbDriveList(reply map[string]any) []UsbDriveItem {
	if reply == nil {
		return nil
	}
	raw, _ := reply["drives"].([]any)
	if len(raw) == 0 {
		return nil
	}
	out := make([]UsbDriveItem, 0, len(raw))
	for _, entry := range raw {
		m, ok := entry.(map[string]any)
		if !ok {
			continue
		}
		letter := strings.TrimSpace(stateString(m, "", "driveLetter"))
		if letter == "" {
			letter = strings.TrimSpace(stateString(m, "", "drive"))
		}
		if letter == "" {
			continue
		}
		var totalBytes, freeBytes int64
		if v, ok := stateFloat(m, "totalBytes"); ok && v > 0 {
			totalBytes = int64(v)
		}
		if v, ok := stateFloat(m, "freeBytes"); ok && v >= 0 {
			freeBytes = int64(v)
		}
		out = append(out, UsbDriveItem{
			DriveLetter: letter,
			VolumeLabel: strings.TrimSpace(stateString(m, "", "volumeLabel")),
			FileSystem:  strings.TrimSpace(stateString(m, "", "fileSystem")),
			TotalBytes:  totalBytes,
			FreeBytes:   freeBytes,
			IsSystem:    stateBool(m, "isSystem"),
		})
	}
	return out
}

// FormatBluetoothBatteryLabel returns a Simplified Chinese battery string only when
// a real battery reading [0, 100] is available; returns "" otherwise (zero fake readings).
func FormatBluetoothBatteryLabel(batteryPercent int) string {
	if batteryPercent < 0 || batteryPercent > 100 {
		return ""
	}
	return fmt.Sprintf("电量 %d%%", batteryPercent)
}

// FormatUsbDriveTitle formats a Simplified Chinese title for a removable USB drive.
func FormatUsbDriveTitle(item UsbDriveItem) string {
	letter := strings.TrimSuffix(strings.TrimSpace(item.DriveLetter), "\\")
	if !strings.HasSuffix(letter, ":") {
		letter += ":"
	}
	if item.VolumeLabel != "" {
		return fmt.Sprintf("%s (%s)", item.VolumeLabel, letter)
	}
	return fmt.Sprintf("可移动磁盘 (%s)", letter)
}
