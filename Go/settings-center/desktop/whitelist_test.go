package desktop

import "testing"

func TestIsAllowedDesktopHostCommand(t *testing.T) {
	allowed := []string{
		"widgetUpdate",
		"settings",
		"media",
		"audioOutputList",
		"audioOutputSwitch",
		"bluetoothDeviceList",
		"bluetoothDeviceControl",
		"usbList",
		"usbEject",
		"usbOpen",
	}
	for _, cmd := range allowed {
		if !IsAllowedDesktopHostCommand(cmd) {
			t.Fatalf("expected command %q to be allowed", cmd)
		}
	}

	blocked := []string{
		"",
		"shutdown",
		"moduleApply",
		"execShell",
		"audioOutputList ",
	}
	for _, cmd := range blocked {
		if IsAllowedDesktopHostCommand(cmd) {
			t.Fatalf("expected command %q to be blocked", cmd)
		}
	}
}
