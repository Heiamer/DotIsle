package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestPersistentModeCardDefaultsAndMutations(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var lastCmd string
	var lastVal map[string]any
	app.onCommand = func(name string, value any) {
		lastCmd = name
		lastVal, _ = value.(map[string]any)
	}

	tt := ui.NewTester(func(c *ui.Context) {
		app.persistentModeCard(c, &app.Palette, 0, 0, 760)
	}, 780, 960)
	tt.Frame()

	// 0. 默认为按需显示（active_only），点击「全时常驻」后展开长条布局选项
	if snap := app.persistentConfigSnapshot(); snap["mode"] != "active_only" {
		t.Fatalf("default mode = %v, want active_only", snap["mode"])
	}
	if err := tt.Click("全时常驻"); err != nil {
		t.Fatalf("click always_on: %v", err)
	}
	tt.Frame()

	// 1. 切换为展开长条
	if err := tt.Click("展开长条（全览）"); err != nil {
		t.Fatalf("click inline_strip: %v", err)
	}
	if lastCmd != "updatePersistent" {
		t.Fatalf("command = %q, want updatePersistent", lastCmd)
	}
	pObj, _ := lastVal["persistent"].(map[string]any)
	if pObj["layout_style"] != "inline_strip" {
		t.Fatalf("layout_style = %v, want inline_strip", pObj["layout_style"])
	}

	// 2. 切换为贴边隐匿，确认停靠锚点出现并可点击
	if err := tt.Click("贴边隐匿"); err != nil {
		t.Fatalf("click edge_peek: %v", err)
	}
	tt.Frame()
	if err := tt.Click("屏幕右侧"); err != nil {
		t.Fatalf("click right anchor: %v", err)
	}
	pObj, _ = lastVal["persistent"].(map[string]any)
	if pObj["mode"] != "edge_peek" || pObj["edge_peek_anchor"] != "right" {
		t.Fatalf("mode/anchor = %v/%v, want edge_peek/right", pObj["mode"], pObj["edge_peek_anchor"])
	}
}
