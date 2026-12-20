package desktop

import (
	"fmt"
	"io"
)

var snapshotTopLevelKeys = []string{
	"desktopWidgets",
	"plugins",
	"widgetData",
	"systemMetrics",
	"deviceBatteries",
	"weather",
	"media",
	"timers",
	"todos",
	"focusStats",
	"screenTime",
	"hydrationToday",
	"reminderPlugins",
	"aiQuota",
	"processId",
	"shelf",
	"language",
	"resolvedLanguage",
}

var snapshotSettingKeys = []string{
	"WeatherCity",
	"Language",
	"Animation",
	"ReduceMotionEnabled",
}

var allowedWidgetCommands = map[string]struct{}{
	"widgetUpdate":       {},
	"widgetRemove":       {},
	"pluginActionInvoke": {},
	"settings":           {},
	"todoComplete":       {},
	"hydrationRecord":    {},
	"timerCreate":        {},
	"timerAction":        {},
	"weatherRefresh":     {},
	"widgetVolume":       {},
	"media":              {},
	"shelfAdd":           {},
	"shelfRemove":        {},
	"shelfClear":         {},
	"shelfSetMode":       {},
}

// ProjectSnapshot filters the full center state down to the lightweight payload
// consumed by the native desktop widget renderer. Heavy or unrelated fields such
// as artwork and notification history are intentionally omitted.
func ProjectSnapshot(state map[string]any) map[string]any {
	projectedSettings := map[string]any{}
	if settings, ok := state["settings"].(map[string]any); ok {
		for _, key := range snapshotSettingKeys {
			if value, exists := settings[key]; exists {
				projectedSettings[key] = value
			}
		}
		if persistent, ok := settings["persistent"].(map[string]any); ok {
			if reducedMotion, exists := persistent["reducedMotion"]; exists {
				projectedSettings["persistent"] = map[string]any{
					"reducedMotion": reducedMotion,
				}
			}
		}
	}

	snapshot := map[string]any{
		"settings": projectedSettings,
	}
	for _, key := range snapshotTopLevelKeys {
		if value, exists := state[key]; exists {
			snapshot[key] = value
		}
	}
	return snapshot
}

// IsAllowedWidgetCommand reports whether command is permitted to be forwarded
// from the desktop widget child process to island-core.
func IsAllowedWidgetCommand(command string) bool {
	_, ok := allowedWidgetCommands[command]
	return ok
}

// LogUnknownWidgetCommand writes a diagnostic line for an unsupported widget
// IPC command.
func LogUnknownWidgetCommand(w io.Writer, command string) {
	if w == nil {
		return
	}
	fmt.Fprintln(w, "忽略未知桌面组件命令", command)
}

// RouteWidgetCommand forwards an allowed widget command through invoke, or logs
// a diagnostic line to stderrOut when the command is not in the allowlist.
func RouteWidgetCommand(
	command string,
	value map[string]any,
	invoke func(string, map[string]any) (map[string]any, error),
	stderrOut io.Writer,
) bool {
	switch {
	case IsAllowedWidgetCommand(command):
		if invoke == nil {
			return true
		}
		reply, err := invoke(command, value)
		if err != nil || reply["success"] != true {
			if stderrOut != nil {
				fmt.Fprintln(stderrOut, "桌面组件操作失败", command, err, reply["message"])
			}
		}
		return true
	default:
		LogUnknownWidgetCommand(stderrOut, command)
		return false
	}
}
