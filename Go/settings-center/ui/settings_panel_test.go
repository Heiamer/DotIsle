package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestSettingsSingletonSearchAndTwoLevels(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.Page = PageNotifications
	a.openSettings(TabRoot)
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	click := func(label string) {
		t.Helper()
		if err := tt.Click(label); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	click("设置分类 音乐与歌词")
	click("设置分组 歌词与本地文件")
	if a.SettingsTab != 1 || !tt.HasText("聆听偏好") {
		t.Fatal("lyrics leaf not reached directly")
	}
	if hits := a.searchSettings("歌词路径", nil); len(hits) == 0 {
		t.Fatal("settings search did not match lyrics path")
	}
	a.openSettings(130)
	tt.Frame()
	if a.SettingsTab != 130 || a.centerPage() != PageNotifications {
		t.Fatal("deep link did not reuse the panel")
	}
	a.closeSettings()
	tt.Frame()
	if a.Page != PageNotifications {
		t.Fatal("closeSettings did not return to previous page")
	}
}

func TestSettingsRoutesAreUniqueAndReachable(t *testing.T) {
	seen := map[uint8]bool{}
	for _, category := range settingsCategories {
		for _, section := range category.sections {
			if seen[section.tab] {
				t.Fatalf("tab %d belongs to multiple categories", section.tab)
			}
			seen[section.tab] = true
		}
	}
	for tab := uint8(0); tab <= 8; tab++ {
		if !seen[tab] {
			t.Fatalf("missing settings tab %d", tab)
		}
	}
	if seen[9] {
		t.Fatal("module management tab must stay hidden")
	}
	for _, tab := range []uint8{128, 129, 130, 131, 132, 135} {
		if !seen[tab] {
			t.Fatalf("missing island tab %d", tab)
		}
	}
}
