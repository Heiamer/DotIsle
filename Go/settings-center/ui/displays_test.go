package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestMonitorLabelsUseSavedDisplayAndReportFallback(t *testing.T) {
	displays := displayChoices(map[string]any{"displays": []any{
		map[string]any{"id": "panel", "device": "DISPLAY1", "label": "主屏", "primary": true},
		map[string]any{"id": "external", "device": "DISPLAY2", "label": "副屏"},
	}})
	if id, label := displaySelection(displays, "display2"); id != "external" || label != "副屏" {
		t.Fatalf("legacy display name resolved to %q, %q", id, label)
	}
	if id, label := displaySelection(displays, "removed"); id != "" || label != "已回退到主显示器" {
		t.Fatalf("disconnected display resolved to %q, %q", id, label)
	}
	if label := widgetDisplayLabel(displays, map[string]any{}); label != "主屏" {
		t.Fatalf("legacy widget uses %q", label)
	}
	if label := widgetDisplayLabel(displays, map[string]any{"displayPosition": map[string]any{"display": "external"}}); label != "副屏" {
		t.Fatalf("secondary widget uses %q", label)
	}
}

func TestIslandDisplayPickerSendsNativeSettingImmediately(t *testing.T) {
	var command string
	var setting map[string]any
	app := &App{State: map[string]any{
		"displays": []any{map[string]any{"id": "secondary-id", "label": "显示器 2 (1280×720)"}},
	}, onCommand: func(name string, value any) {
		command = name
		setting = value.(map[string]any)
	}}
	tt := ui.NewTester(func(c *ui.Context) { app.islandDisplayPicker(c, 20, 20, 210, 36) }, 640, 480)
	if err := tt.Click("显示器 · 主显示器（默认）"); err != nil {
		t.Fatal(err)
	}
	if err := tt.Click("显示器 2 (1280×720)"); err != nil {
		t.Fatal(err)
	}
	if command != "update" || setting["key"] != "Display" || setting["value"] != "secondary-id" {
		t.Fatalf("display picker sent %q %#v", command, setting)
	}
}
