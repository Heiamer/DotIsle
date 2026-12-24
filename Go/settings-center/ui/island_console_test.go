package ui

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

func islandConsoleApp(t *testing.T) *App {
	t.Helper()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	a.Connected = true
	return a
}

func TestStartupSettingsOpenIslandPage(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	if err := os.WriteFile(filepath.Join(a.Data, "settings.json"), []byte(`{"ControlCenterStartPage":"overview"}`), 0644); err != nil {
		t.Fatal(err)
	}
	a.LoadStartupSettings()
	if a.Page != PageOverview60 {
		t.Fatalf("saved overview start page = %d", a.Page)
	}

	fresh := newTestApp(t)
	fresh.Shell60 = true
	fresh.Page = PageIsland60
	fresh.LoadStartupSettings()
	if fresh.Page != PageIsland60 {
		t.Fatalf("missing start page should stay on island, got %d", fresh.Page)
	}

	island := newTestApp(t)
	island.Shell60 = true
	island.Page = PageOverview60
	if err := os.WriteFile(filepath.Join(island.Data, "settings.json"), []byte(`{"ControlCenterStartPage":"island"}`), 0644); err != nil {
		t.Fatal(err)
	}
	island.LoadStartupSettings()
	if island.Page != PageIsland60 {
		t.Fatalf("island start page = %d", island.Page)
	}
}

func TestPendingSettingsWithoutPageLandsOnIsland(t *testing.T) {
	a := islandConsoleApp(t)
	a.Page = PageOverview60
	a.State["pendingPage"] = "settings-home"
	a.State["pendingRequestId"] = float64(4)
	a.applyPendingPage()
	if a.Page != PageIsland60 {
		t.Fatalf("unknown shell page landed on %d", a.Page)
	}
}

func TestIslandConsoleFirstScreenAndImmediateControls(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.State["title"] = "夜曲"
	a.State["artist"] = "周杰伦"
	a.State["isPlaying"] = true
	a.State["canSeek"] = true
	a.State["duration"] = float64(200)
	a.State["position"] = float64(40)
	sent := map[string]any{}
	commands := []string{}
	a.onCommand = func(name string, value any) {
		commands = append(commands, name)
		if name == "update" {
			payload := value.(map[string]any)
			sent[payload["key"].(string)] = payload["value"]
			a.settings()[payload["key"].(string)] = payload["value"]
		}
	}
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	for _, want := range []string{"岛此刻", "当前活动", "显示在屏幕上", "现在放在哪", "全屏时收起", "夜曲"} {
		if !tt.HasText(want) {
			t.Fatalf("island first screen missing %q: %v", want, tt.Texts())
		}
	}
	if tt.HasText("应用更改") {
		t.Fatal("island page still shows the draft apply bar")
	}
	if err := tt.Click("隐藏岛"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	foundToggle := false
	for _, name := range commands {
		if name == "toggleVisibility" {
			foundToggle = true
		}
	}
	if !foundToggle {
		t.Fatalf("show/hide did not send toggleVisibility: %v", commands)
	}
	hide, ok := tt.AccessByRole(ui.RoleButton, "全屏时收起")
	if !ok {
		t.Fatal("fullscreen hide switch missing")
	}
	tt.ClickAt(hide.Bounds.X+hide.Bounds.W/2, hide.Bounds.Y+hide.Bounds.H/2)
	tt.Frame()
	if sent["HideIslandWhenFullscreen"] != false {
		t.Fatalf("fullscreen hide = %#v", sent["HideIslandWhenFullscreen"])
	}
	if err := tt.Click("暂停播放"); err != nil {
		t.Fatal(err)
	}
}

func TestIslandConsoleCapabilitiesAndOverviewSplit(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.settings()["TodoIslandEnabled"] = true
	a.settings()["NotificationsEnabled"] = true
	tt := ui.NewTester(a.View, WindowW60, 3600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	for _, want := range []string{"岛能做什么", "待办", "通知与验证码", "侧边与任务栏", "AI 额度", "未启用 · 去扩展管理"} {
		if !tt.HasText(want) {
			t.Fatalf("capability list missing %q", want)
		}
	}
	sent := ""
	a.onCommand = func(name string, value any) {
		if name != "update" {
			return
		}
		payload := value.(map[string]any)
		if payload["key"] == "TodoIslandEnabled" {
			sent = "TodoIslandEnabled"
			a.settings()["TodoIslandEnabled"] = payload["value"]
		}
	}
	info, ok := tt.AccessByRole(ui.RoleButton, "待办")
	if !ok {
		t.Fatal("todo capability toggle missing")
	}
	tt.ClickAt(info.Bounds.X+info.Bounds.W/2, info.Bounds.Y+info.Bounds.H/2)
	tt.Frame()
	if sent != "TodoIslandEnabled" || a.leafBool("TodoIslandEnabled", true) {
		t.Fatalf("todo island switch did not apply immediately: sent=%q on=%v", sent, a.leafBool("TodoIslandEnabled", true))
	}

	a.Page = PageOverview60
	tt.Frame()
	if tt.HasText("上一首") || tt.HasText("灵动岛显示") || tt.HasText("全屏自动隐藏") {
		t.Fatalf("overview still hosts island or music master controls: %v", tt.Texts())
	}
	if !tt.HasText("今日用机时长") {
		t.Fatal("overview lost daily usage")
	}
}

func TestIslandSettingsDuplicateControlsAreSummaries(t *testing.T) {
	RegisterFonts()
	a := islandConsoleApp(t)
	a.openSettings(130)
	tt := ui.NewTester(a.View, WindowW60, 1600)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	if !tt.HasText("返回灵动岛") || !tt.HasText("去灵动岛") {
		t.Fatalf("settings leaf missing island return links: %v", tt.Texts())
	}
	if _, ok := tt.Find("HideIslandWhenFullscreen"); ok {
		t.Fatal("fullscreen hide is still writable in island interaction settings")
	}
	if err := tt.Click("返回灵动岛"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.Page != PageIsland60 {
		t.Fatalf("return link landed on %d", a.Page)
	}
}
