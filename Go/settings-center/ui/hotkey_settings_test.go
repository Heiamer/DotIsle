package ui

import (
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestIslandHotkeySettingsDisplayAndConflictFeedback(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.settings()["QuickReminderHotkey"] = "Ctrl+Alt+R"
	a.settings()["IslandExpandHotkey"] = "Ctrl+Alt+E"
	a.settings()["IslandToggleVisibleHotkey"] = "Ctrl+Alt+W"
	a.settings()["IslandCycleHotkey"] = ""
	a.State["quickHotkeyActive"] = true
	a.State["islandExpandHotkeyActive"] = true
	a.State["islandToggleVisibleHotkeyActive"] = false
	a.State["islandCycleHotkeyActive"] = false

	if got := a.hotkeyDetail("QuickReminderHotkey", "quickHotkeyActive"); got != "Ctrl+Alt+R · 已生效" {
		t.Fatalf("quick hotkey detail = %q", got)
	}
	if got := a.hotkeyDetail("IslandToggleVisibleHotkey", "islandToggleVisibleHotkeyActive"); !strings.Contains(got, "未生效") {
		t.Fatalf("conflict hotkey detail = %q", got)
	}
	if got := a.hotkeyDetail("IslandCycleHotkey", "islandCycleHotkeyActive"); got != "尚未设置" {
		t.Fatalf("empty hotkey detail = %q", got)
	}

	a.Page, a.SettingsTab = PageSettings, tabHotkeysReminders
	tt := ui.NewTester(a.View, 1200, 900)
	tt.Frame()
	for _, want := range []string{"灵动岛快捷键", "展开 / 收起灵动岛", "显示 / 隐藏灵动岛", "切换岛面活动", "Ctrl+Alt+E · 已生效", "Ctrl+Alt+W · 未生效"} {
		if !tt.HasText(want) {
			t.Fatalf("settings tab %d missing %q", tabHotkeysReminders, want)
		}
	}

	a.applyCommandReply("update", map[string]any{"success": false, "message": "该快捷键已被其他功能占用，请更换组合"}, nil)
	if !strings.Contains(a.toast, "该快捷键已被其他功能占用") {
		t.Fatalf("backend update rejection was not surfaced as toast: %q", a.toast)
	}
}
