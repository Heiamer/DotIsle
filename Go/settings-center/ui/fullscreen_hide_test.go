package ui

import (
	"image/png"
	"os"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestFullscreenAutoHideSwitch(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.Page = PageIsland60
	a.islandBaseTab = 0
	const key = "HideIslandWhenFullscreen"
	var values []bool
	a.onCommand = func(name string, value any) {
		update, ok := value.(map[string]any)
		if !ok || name != "update" || update["key"] != key {
			t.Fatalf("unexpected fullscreen command: %s, %v", name, value)
		}
		checked := update["value"].(bool)
		values = append(values, checked)
		a.settings()[key] = checked
	}
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Scroll(ui.Point{X: 520, Y: 460}, 0, 420)
	tt.Frame()
	if err := tt.Click("全屏应用自动隐藏"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if dest := os.Getenv("DOTISLE_FULLSCREEN_CAPTURE"); dest != "" {
		f, err := os.Create(dest)
		if err != nil {
			t.Fatal(err)
		}
		defer f.Close()
		if err := png.Encode(f, tt.Image()); err != nil {
			t.Fatal(err)
		}
	}
	if err := tt.Click("全屏应用自动隐藏"); err != nil {
		t.Fatal(err)
	}
	if len(values) != 2 || values[0] || !values[1] {
		t.Fatalf("switch should default on and toggle independently: %v", values)
	}
}
