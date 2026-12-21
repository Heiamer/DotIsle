package desktop

import (
	"fmt"
	"io"
	"strings"

	"dotisle/settings/diagnostics"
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
			projectedPersistent := map[string]any{}
			if reducedMotion, exists := persistent["reduced_motion"]; exists {
				projectedPersistent["reduced_motion"] = reducedMotion
			}
			if reducedMotion, exists := persistent["reducedMotion"]; exists {
				projectedPersistent["reducedMotion"] = reducedMotion
			}
			if len(projectedPersistent) > 0 {
				projectedSettings["persistent"] = projectedPersistent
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
	return RouteWidgetCommandWithCallback(command, value, invoke, stderrOut, nil)
}

// RouteWidgetCommandWithCallback forwards an allowed widget command through invoke,
// logging failures to stderrOut and notifying onError with a user-reportable detail
// string when the command fails.
func RouteWidgetCommandWithCallback(
	command string,
	value map[string]any,
	invoke func(string, map[string]any) (map[string]any, error),
	stderrOut io.Writer,
	onError func(command, detail string),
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
			if onError != nil {
				detail := ""
				if err != nil {
					detail = err.Error()
				} else if msg, _ := reply["message"].(string); strings.TrimSpace(msg) != "" {
					detail = strings.TrimSpace(msg)
				} else {
					detail = diagnostics.NewKeyError("err.desktop.command_failed", command).Error()
				}
				onError(command, detail)
			}
		}
		return true
	default:
		LogUnknownWidgetCommand(stderrOut, command)
		return false
	}
}
