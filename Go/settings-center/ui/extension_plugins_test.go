package ui

import (
	"fmt"
	"github.com/egoist/mygo/ui"
	"os"
	"testing"
)

func TestPluginOverviewButtonSendsDeclaredAction(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	var command string
	var args map[string]any
	a.onCommand = func(name string, value any) { command = name; args = value.(map[string]any) }
	button := map[string]any{"kind": "button", "id": "pause", "label": "暂停计时", "enabled": true}
	test := ui.NewTester(func() {
		st := a.signals()
		ui.Dynamic(func() {
			_ = st.rev.Get()
			st.building = true
			defer func() { st.building = false }()
			a.drawPluginBlocks("example.interactive", []any{button}, 16, 16, 320, 150)
		})
	}, 360, 190)
	test.Frame()
	if err := test.Click("插件按钮 example.interactive pause"); err != nil {
		t.Fatal(err)
	}
	if command != "pluginActionInvoke" || args["pluginId"] != "example.interactive" || args["surface"] != "overview" || args["actionId"] != "pause" {
		t.Fatalf("unexpected overview button dispatch: %s %v", command, args)
	}
	command = ""
	button["enabled"] = false
	a.Refresh()
	test.Frame()
	_ = test.Click("插件按钮 example.interactive pause")
	if command != "" {
		t.Fatal("disabled plugin button executed")
	}
}

func TestExtensionImportFooterStaysOutsideScroll(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	var plugins []any
	for i := 1; i <= 32; i++ {
		id := fmt.Sprintf("example.plugin-%02d", i)
		plugins = append(plugins, map[string]any{"id": id, "name": fmt.Sprintf("示例插件 %02d", i), "description": "用于验证扩展列表边界", "enabled": true})
	}
	a.ApplyPacket(map[string]any{"plugins": plugins}, true, "")
	a.openSettings(tabExtensions)
	test := ui.NewTester(a.View, WindowW60, WindowH60)
	test.Frame()
	test.Frame()
	before, ok := test.Find("导入插件")
	if !ok || before.H <= 0 {
		t.Fatal("fixed import button not visible")
	}
	if out := os.Getenv("DOTISLE_EXTENSION_CAPTURE"); out != "" {
		if err := saveCapture60(out, "plugins-top", test.Image(), test.Texts()); err != nil {
			t.Fatal(err)
		}
	}
	test.Scroll(ui.Point{X: 780, Y: 400}, 0, 100000)
	test.Frame()
	after, ok := test.Find("导入插件")
	if !ok || before != after {
		t.Fatalf("footer moved: %v -> %v", before, after)
	}
	last, ok := test.Find("示例插件 32 · 已启用")
	if !ok || last.H <= 0 || last.Y+last.H > after.Y-13 {
		t.Fatalf("last switch not fully above footer: %+v", last)
	}
	if out := os.Getenv("DOTISLE_EXTENSION_CAPTURE"); out != "" {
		if err := saveCapture60(out, "plugins-bottom", test.Image(), test.Texts()); err != nil {
			t.Fatal(err)
		}
	}
}
