package desktop

// allowedDesktopHostCommands lists all IPC commands that the desktop widget
// host child process is authorized to forward to island-core.
var allowedDesktopHostCommands = map[string]struct{}{
	"widgetUpdate":           {},
	"widgetRemove":           {},
	"widgetPeekToggle":       {},
	"pluginActionInvoke":     {},
	"settings":               {},
	"todoComplete":           {},
	"todoSave":               {},
	"hydrationRecord":        {},
	"timerCreate":            {},
	"timerAction":            {},
	"weatherRefresh":         {},
	"widgetVolume":           {},
	"media":                  {},
	"aiSessionRespond":       {},
	"aiSessionFocus":         {},
	"shelfAdd":               {},
	"systemToggle":           {},
	"audioOutputList":        {},
	"audioOutputSwitch":      {},
	"bluetoothDeviceList":    {},
	"bluetoothDeviceControl": {},
	"usbList":                {},
	"usbEject":               {},
	"usbOpen":                {},
}

// IsAllowedDesktopHostCommand reports whether the desktop host child process
// may forward the named IPC command to island-core.
func IsAllowedDesktopHostCommand(command string) bool {
	_, ok := allowedDesktopHostCommands[command]
	return ok
}
