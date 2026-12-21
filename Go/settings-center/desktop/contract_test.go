package desktop

import (
	"bytes"
	"errors"
	"reflect"
	"strings"
	"testing"
)

func TestProjectSnapshotPreservesAllowedFieldsAndFiltersHeavyKeys(t *testing.T) {
	state := map[string]any{
		"desktopWidgets":      []any{map[string]any{"id": "w1", "kind": "dropzone"}},
		"plugins":             []any{"p1"},
		"widgetData":          map[string]any{"w1": map[string]any{"ok": true}},
		"systemMetrics":       map[string]any{"cpu": 18},
		"deviceBatteries":     []any{map[string]any{"name": "Mouse", "level": 90}},
		"weather":             map[string]any{"city": "Shanghai", "temp": 24},
		"media":               map[string]any{"title": "Track"},
		"timers":              []any{map[string]any{"id": "t1"}},
		"todos":               []any{map[string]any{"id": "td1"}},
		"focusStats":          map[string]any{"minutes": 45},
		"screenTime":          map[string]any{"todayMinutes": 120},
		"hydrationToday":      map[string]any{"ml": 800},
		"reminderPlugins":     []any{"r1"},
		"aiQuota":             map[string]any{"remaining": 100},
		"processId":           uint32(1234),
		"shelf":               map[string]any{"revision": 3, "mode": "move", "items": []any{map[string]any{"id": "f1", "path": `C:\tmp\a.txt`}}},
		"language":            "en-US",
		"resolvedLanguage":    "en-US",
		"artworkBase64":       "data:image/png;base64,HEAVY",
		"notificationHistory": []any{map[string]any{"id": "n1"}},
		"updateFeed":          map[string]any{"channel": "stable"},
		"settings": map[string]any{
			"WeatherCity":         "Shanghai",
			"Language":            "en-US",
			"Animation":           false,
			"ReduceMotionEnabled": true,
			"UpdateChannel":       "beta",
			"NotificationHistory": []any{"old"},
			"persistent": map[string]any{
				"reducedMotion":   true,
				"heavyCacheBlob":  "should-be-filtered",
				"artworkThumbKey": "should-be-filtered",
			},
		},
	}

	got := ProjectSnapshot(state)

	expectedTopLevel := []string{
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
	for _, key := range expectedTopLevel {
		val, ok := got[key]
		if !ok {
			t.Fatalf("expected top-level key %q to be preserved", key)
		}
		if !reflect.DeepEqual(val, state[key]) {
			t.Fatalf("top-level key %q = %#v, want %#v", key, val, state[key])
		}
	}

	for _, excluded := range []string{"artworkBase64", "notificationHistory", "updateFeed"} {
		if _, exists := got[excluded]; exists {
			t.Fatalf("expected heavy/unrelated top-level key %q to be excluded", excluded)
		}
	}

	gotSettings, ok := got["settings"].(map[string]any)
	if !ok {
		t.Fatalf("expected projected settings map, got %T", got["settings"])
	}
	if gotSettings["WeatherCity"] != "Shanghai" {
		t.Fatalf("settings.WeatherCity = %#v, want Shanghai", gotSettings["WeatherCity"])
	}
	if gotSettings["Language"] != "en-US" {
		t.Fatalf("settings.Language = %#v, want en-US", gotSettings["Language"])
	}
	if gotSettings["Animation"] != false {
		t.Fatalf("settings.Animation = %#v, want false", gotSettings["Animation"])
	}
	if gotSettings["ReduceMotionEnabled"] != true {
		t.Fatalf("settings.ReduceMotionEnabled = %#v, want true", gotSettings["ReduceMotionEnabled"])
	}
	for _, excluded := range []string{"UpdateChannel", "NotificationHistory"} {
		if _, exists := gotSettings[excluded]; exists {
			t.Fatalf("expected unrelated settings key %q to be excluded", excluded)
		}
	}

	gotPersistent, ok := gotSettings["persistent"].(map[string]any)
	if !ok {
		t.Fatalf("expected settings.persistent map, got %T", gotSettings["persistent"])
	}
	if len(gotPersistent) != 1 || gotPersistent["reducedMotion"] != true {
		t.Fatalf("settings.persistent = %#v, want only reducedMotion=true", gotPersistent)
	}
}

func TestProjectSnapshotHandlesNilAndPartialSettings(t *testing.T) {
	empty := ProjectSnapshot(nil)
	settings, ok := empty["settings"].(map[string]any)
	if !ok || len(settings) != 0 {
		t.Fatalf("ProjectSnapshot(nil) settings = %#v, want empty map", empty["settings"])
	}
	if len(empty) != 1 {
		t.Fatalf("ProjectSnapshot(nil) = %#v, want only settings key", empty)
	}

	withoutReducedMotion := ProjectSnapshot(map[string]any{
		"settings": map[string]any{
			"WeatherCity": "Beijing",
			"persistent": map[string]any{
				"unrelatedHeavyField": "drop-me",
			},
		},
	})
	gotSettings := withoutReducedMotion["settings"].(map[string]any)
	if gotSettings["WeatherCity"] != "Beijing" {
		t.Fatalf("settings.WeatherCity = %#v, want Beijing", gotSettings["WeatherCity"])
	}
	if _, exists := gotSettings["persistent"]; exists {
		t.Fatalf("expected persistent without reducedMotion to be omitted, got %#v", gotSettings["persistent"])
	}
}

func TestProjectSnapshotPreservesReducedMotionSnakeAndCamelKeys(t *testing.T) {
	// 1. snake_case reduced_motion only
	snakeOnly := ProjectSnapshot(map[string]any{
		"settings": map[string]any{
			"persistent": map[string]any{
				"reduced_motion": true,
				"heavyBlob":      "drop",
			},
		},
	})
	gotSnake := snakeOnly["settings"].(map[string]any)["persistent"].(map[string]any)
	if len(gotSnake) != 1 || gotSnake["reduced_motion"] != true {
		t.Fatalf("snake_case only persistent = %#v, want {reduced_motion: true}", gotSnake)
	}

	// 2. Both snake_case and camelCase present: preserve both so C++ keeps snake_case precedence.
	both := ProjectSnapshot(map[string]any{
		"settings": map[string]any{
			"persistent": map[string]any{
				"reduced_motion": true,
				"reducedMotion":  false,
				"unrelatedKey":   123,
			},
		},
	})
	gotBoth := both["settings"].(map[string]any)["persistent"].(map[string]any)
	if len(gotBoth) != 2 || gotBoth["reduced_motion"] != true || gotBoth["reducedMotion"] != false {
		t.Fatalf("both keys persistent = %#v, want {reduced_motion: true, reducedMotion: false}", gotBoth)
	}
}

func TestAllowedWidgetCommandsAndRouting(t *testing.T) {
	allAllowed := []string{
		"widgetUpdate",
		"widgetRemove",
		"pluginActionInvoke",
		"settings",
		"todoComplete",
		"hydrationRecord",
		"timerCreate",
		"timerAction",
		"weatherRefresh",
		"widgetVolume",
		"media",
		"shelfAdd",
		"shelfRemove",
		"shelfClear",
		"shelfSetMode",
	}

	if len(allowedWidgetCommands) != len(allAllowed) {
		t.Fatalf("allowedWidgetCommands count = %d, want %d", len(allowedWidgetCommands), len(allAllowed))
	}

	for _, cmd := range allAllowed {
		if !IsAllowedWidgetCommand(cmd) {
			t.Fatalf("expected command %q to be allowed", cmd)
		}
		var invoked string
		var stderr bytes.Buffer
		ok := RouteWidgetCommand(cmd, map[string]any{"k": "v"}, func(c string, v map[string]any) (map[string]any, error) {
			invoked = c
			return map[string]any{"success": true}, nil
		}, &stderr)
		if !ok {
			t.Fatalf("RouteWidgetCommand(%q) = false, want true", cmd)
		}
		if invoked != cmd {
			t.Fatalf("RouteWidgetCommand(%q) invoked %q", cmd, invoked)
		}
		if stderr.Len() != 0 {
			t.Fatalf("RouteWidgetCommand(%q) unexpected stderr: %q", cmd, stderr.String())
		}
	}
}

func TestUnknownWidgetCommandsRejectedAndLogged(t *testing.T) {
	disallowed := []string{
		"",
		"checkUpdate",
		"installUpdate",
		"shelfDelete",
		"quit",
	}

	for _, cmd := range disallowed {
		if IsAllowedWidgetCommand(cmd) {
			t.Fatalf("expected command %q to be disallowed", cmd)
		}
		invoked := false
		var stderr bytes.Buffer
		ok := RouteWidgetCommand(cmd, map[string]any{"x": 1}, func(string, map[string]any) (map[string]any, error) {
			invoked = true
			return map[string]any{"success": true}, nil
		}, &stderr)
		if ok {
			t.Fatalf("RouteWidgetCommand(%q) = true, want false", cmd)
		}
		if invoked {
			t.Fatalf("RouteWidgetCommand(%q) must not invoke handler", cmd)
		}
		logLine := stderr.String()
		if !strings.Contains(logLine, "忽略未知桌面组件命令") {
			t.Fatalf("RouteWidgetCommand(%q) stderr = %q, want diagnostic message", cmd, logLine)
		}
		if cmd != "" && !strings.Contains(logLine, cmd) {
			t.Fatalf("RouteWidgetCommand(%q) stderr = %q, want command name included", cmd, logLine)
		}
	}
}

func TestRouteWidgetCommandLogsInvocationFailure(t *testing.T) {
	var stderr bytes.Buffer
	ok := RouteWidgetCommand("shelfAdd", map[string]any{"paths": []string{`C:\a.txt`}}, func(string, map[string]any) (map[string]any, error) {
		return map[string]any{"success": false, "message": "boom"}, errors.New("rpc failed")
	}, &stderr)
	if !ok {
		t.Fatal("expected allowed command shelfAdd to return true even on RPC error")
	}
	logLine := stderr.String()
	if !strings.Contains(logLine, "桌面组件操作失败") || !strings.Contains(logLine, "shelfAdd") {
		t.Fatalf("unexpected failure stderr: %q", logLine)
	}
}

func TestRouteWidgetCommandWithCallbackReportsFailures(t *testing.T) {
	t.Run("rpc error invokes callback", func(t *testing.T) {
		var gotCmd, gotDetail string
		var stderr bytes.Buffer
		ok := RouteWidgetCommandWithCallback("timerAction", map[string]any{"id": "t1"}, func(string, map[string]any) (map[string]any, error) {
			return nil, errors.New("pipe timeout")
		}, &stderr, func(command, detail string) {
			gotCmd, gotDetail = command, detail
		})
		if !ok {
			t.Fatal("expected allowed command to return true")
		}
		if gotCmd != "timerAction" || gotDetail != "pipe timeout" {
			t.Fatalf("callback got (%q, %q), want (%q, %q)", gotCmd, gotDetail, "timerAction", "pipe timeout")
		}
	})

	t.Run("backend failure message invokes callback", func(t *testing.T) {
		var gotCmd, gotDetail string
		var stderr bytes.Buffer
		RouteWidgetCommandWithCallback("widgetUpdate", nil, func(string, map[string]any) (map[string]any, error) {
			return map[string]any{"success": false, "message": "invalid request field"}, nil
		}, &stderr, func(command, detail string) {
			gotCmd, gotDetail = command, detail
		})
		if gotCmd != "widgetUpdate" || gotDetail != "invalid request field" {
			t.Fatalf("callback got (%q, %q), want (%q, %q)", gotCmd, gotDetail, "widgetUpdate", "invalid request field")
		}
	})

	t.Run("empty failure message falls back to localized detail", func(t *testing.T) {
		var gotCmd, gotDetail string
		var stderr bytes.Buffer
		RouteWidgetCommandWithCallback("weatherRefresh", nil, func(string, map[string]any) (map[string]any, error) {
			return map[string]any{"success": false}, nil
		}, &stderr, func(command, detail string) {
			gotCmd, gotDetail = command, detail
		})
		if gotCmd != "weatherRefresh" || !strings.Contains(gotDetail, "weatherRefresh") {
			t.Fatalf("callback got (%q, %q), want detail mentioning weatherRefresh", gotCmd, gotDetail)
		}
	})

	t.Run("success does not invoke callback", func(t *testing.T) {
		called := false
		RouteWidgetCommandWithCallback("todoComplete", nil, func(string, map[string]any) (map[string]any, error) {
			return map[string]any{"success": true}, nil
		}, nil, func(string, string) {
			called = true
		})
		if called {
			t.Fatal("callback must not be invoked on successful command")
		}
	})
}
