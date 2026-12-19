package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestSettingsSingletonSearchAndTwoLevels(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.Page = PageNotifications
	a.openSettings(TabRoot)
	tt := ui.NewTester(a.View, 900, 680)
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
	if a.SettingsTab != 1 || !tt.HasText("当前歌词柔光") {
		t.Fatal("lyrics leaf not reached directly")
	}
	click("搜索设置")
	tt.Type("歌词柔光")
	tt.Frame()
	// A generic open request reuses the panel, including an active query.
	a.openSettings(TabRoot)
	if a.settingsPanel.query != "歌词柔光" || a.SettingsTab != 1 {
		t.Fatal("reopen reset the active panel")
	}
	click("设置搜索结果 歌词与本地文件")
	if a.SettingsTab != 1 || !tt.HasText("当前歌词柔光") {
		t.Fatal("search did not open the leaf")
	}
	// Legacy island tab 130 redirects directly to PageIsland60 interaction section.
	a.openSettings(130)
	tt.Frame()
	if a.Page != PageIsland60 || a.islandSection60 != islandSectionInteraction {
		t.Fatalf("legacy tab 130 routed to page=%d section=%d, want PageIsland60 interaction", a.Page, a.islandSection60)
	}
}

func TestSettingsInlineInShell60KeepsSidebarVisible(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.openSettings(TabRoot)
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	if !tt.HasText("灵动岛") || !tt.HasText("概览") || !tt.HasText("系统设置") {
		t.Fatalf("primary sidebar60 must remain visible on PageSettings: %v", tt.Texts())
	}
	if _, found := tt.Find("关闭设置"); found {
		t.Fatal("Shell60 PageSettings must render inline without modal close button")
	}
	if _, found := tt.Find("设置分类 灵动岛"); found {
		t.Fatal("灵动岛 category must not appear in System Settings")
	}
	if !tt.HasText("启动与窗口") || !tt.HasText("天气与日常") || !tt.HasText("快捷键与提醒") {
		t.Fatalf("General & Window must expose focused subcategories: %v", tt.Texts())
	}
	if tt.HasText("Rossela") || tt.HasText("界面主题") || tt.HasText("字体作用范围") {
		t.Fatalf("启动与窗口 must not contain Rossela copy or duplicate theme/font controls: %v", tt.Texts())
	}
}

func TestSettingsRoutesAreUniqueAndReachable(t *testing.T) {
	seen := map[uint8]bool{}
	for _, category := range settingsCategories {
		if category.name == "灵动岛" {
			t.Fatal("灵动岛 category must be removed from settingsCategories")
		}
		for _, section := range category.sections {
			if seen[section.tab] {
				t.Fatalf("tab %d belongs to multiple categories", section.tab)
			}
			seen[section.tab] = true
		}
	}
	for _, tab := range []uint8{0, 1, 2, 3, 4, 5, 6, 7, 8, tabExtensions, tabWeatherDaily, tabHotkeysReminders, 132} {
		if !seen[tab] {
			t.Fatalf("missing settings tab %d", tab)
		}
	}
	for _, removed := range []uint8{9, 128, 129, 130, 131, 133, 134, 135} {
		if seen[removed] {
			t.Fatalf("removed or relocated tab %d must not remain in settingsCategories", removed)
		}
	}
	// Verify all legacy IPC island tab routes redirect to PageIsland60 sections.
	legacy := map[uint8]int{
		240: islandSectionOverview,
		128: islandSectionAppearance,
		129: islandSectionAppearance,
		130: islandSectionInteraction,
		131: islandSectionMotion,
		135: islandSectionAppearance,
	}
	for tab, wantSection := range legacy {
		a := newTestApp(t)
		a.Shell60 = true
		a.openSettings(tab)
		if a.Page != PageIsland60 || a.islandSection60 != wantSection {
			t.Fatalf("openSettings(%d) -> page=%d section=%d, want PageIsland60/%d", tab, a.Page, a.islandSection60, wantSection)
		}
	}
}
