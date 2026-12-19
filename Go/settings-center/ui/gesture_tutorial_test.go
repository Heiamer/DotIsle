package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestGestureTutorialEntryAndPractice(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.Page, a.SettingsTab, a.IslandTab = PageSettings, 130, 2
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if err := tt.Click("练习手势"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.gestureTutorial == nil || !tt.HasText("在你的灵动岛上试一试") {
		t.Fatal("tutorial welcome did not open")
	}
	guide := a.gestureTutorial
	packet := func(id, step string, index int) map[string]any {
		return map[string]any{"gesturePractice": map[string]any{"id": id, "step": step, "index": float64(index), "total": float64(5)}}
	}
	a.syncGesturePractice(packet("other", "recover", 4))
	if guide.step != "" {
		t.Fatal("another session changed the instructions")
	}
	a.syncGesturePractice(packet(guide.id, "clickExpand", 0))
	tt.Frame()
	if !tt.HasText("点击胶囊，展开卡片") || !tt.HasText("操作要点") || !tt.HasText("实用技巧") || tt.HasText("教程演示灵动岛") {
		t.Fatal("tutorial is not tied to native outcomes")
	}
	if err := tt.Click("完成教程"); err == nil {
		t.Fatal("unfinished tutorial offered completion")
	}
	a.syncGesturePractice(packet(guide.id, "swipe", 2))
	tt.Frame()
	if !tt.HasText("滚动鼠标滚轮，切换活动") {
		t.Fatal("wheel switch step copy missing")
	}
	a.settings()["HiddenDisplay"] = "Strip"
	a.syncGesturePractice(packet(guide.id, "recover", 4))
	tt.Frame()
	if !tt.HasText("点击顶部蓝色边条恢复") {
		t.Fatal("blue strip recover copy missing")
	}
	a.settings()["HiddenDisplay"] = "None"
	a.settings()["IslandToggleVisibleHotkey"] = ""
	a.syncGesturePractice(packet(guide.id, "recover", 4))
	a.syncGesturePractice(packet(guide.id, "hide", 3))
	tt.Frame()
	if !tt.HasText("从任务栏托盘找回点屿") || !tt.HasText("灵动岛快捷键") {
		t.Fatal("tray instruction or shortcut settings pointer missing when hotkey is unset")
	}
	a.settings()["IslandToggleVisibleHotkey"] = "Ctrl+Alt+W"
	tt.Frame()
	if !tt.HasText("Ctrl+Alt+W") {
		t.Fatal("configured toggle-visible hotkey was not shown in recovery copy")
	}
	a.syncGesturePractice(packet(guide.id, "done", 5))
	tt.Frame()
	if !tt.HasText("实操完成，可以开始使用了") {
		t.Fatal("native completion was not reflected")
	}
	a.syncGesturePractice(map[string]any{})
	if guide.step != "" || guide.error == "" {
		t.Fatal("expired session did not recover")
	}
}

func TestFirstLaunchRoutesToTutorialWelcome(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = "gestureTutorial"
	a.applyPendingPage()
	if a.Page != PageHome || a.gestureTutorial == nil || a.gestureTutorial.step != "" {
		t.Fatal("first launch must ask before starting practice")
	}
	a.EndCenterVisit()
	if a.gestureTutorial != nil {
		t.Fatal("closing the center left the lesson open")
	}
}

func TestShell60IslandPageLaunchesGestureTutorialAndUsesUpdatedCopy(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.View, 1200, 800)
	tt.Frame()
	if err := tt.Click("练习手势"); err != nil {
		t.Fatalf("Shell60 灵动岛 page missing 练习手势 button: %v", err)
	}
	tt.Frame()
	if a.gestureTutorial == nil || !tt.HasText("在你的灵动岛上试一试") {
		t.Fatal("Shell60 灵动岛 replay button did not open tutorial")
	}
	guide := a.gestureTutorial
	a.syncGesturePractice(map[string]any{
		"gesturePractice": map[string]any{"id": guide.id, "step": "done", "index": float64(5), "total": float64(5)},
	})
	tt.Frame()
	if !tt.HasText("系统设置 → 灵动岛 → 交互与提示 → 练习手势") {
		t.Fatal("tutorial completion copy did not cite Shell60 replay path")
	}
}
