package ui

import (
	"testing"
	"time"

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
	a.openSettings(130)
	tt.Frame()
	if a.SettingsTab != 130 || a.centerPage() != PageNotifications {
		t.Fatal("deep link did not reuse the panel")
	}
	tt.Key(0, ui.KeyEscape)
	tt.Frame()
	if a.Page != PageNotifications {
		t.Fatal("Escape closed a nested panel instead of returning")
	}
	if _, found := tt.Find("关闭设置"); found {
		t.Fatal("another settings panel remained open")
	}
}

func TestSettingsRoutesAreUniqueAndReachable(t *testing.T) {
	seen := map[uint8]bool{}
	seenKeys := map[string]uint8{}
	seenTargets := map[string]uint8{}
	for _, category := range settingsCategories {
		for _, section := range category.sections {
			if seen[section.tab] {
				t.Fatalf("tab %d belongs to multiple categories", section.tab)
			}
			seen[section.tab] = true
			for _, ctrl := range section.controls {
				if ctrl.tab != section.tab {
					t.Fatalf("control %q has tab %d inside section %d", ctrl.key, ctrl.tab, section.tab)
				}
				if prev, dup := seenKeys[ctrl.key]; dup {
					t.Fatalf("preference key %q duplicated across tabs %d and %d", ctrl.key, prev, ctrl.tab)
				}
				seenKeys[ctrl.key] = ctrl.tab
				if prev, dup := seenTargets[ctrl.targetID]; dup {
					t.Fatalf("targetID %q duplicated across tabs %d and %d", ctrl.targetID, prev, ctrl.tab)
				}
				seenTargets[ctrl.targetID] = ctrl.tab
			}
		}
	}
	for tab := uint8(0); tab <= 10; tab++ {
		if !seen[tab] {
			t.Fatalf("missing settings tab %d", tab)
		}
	}
	for tab := uint8(128); tab <= tabIslandOverview; tab++ {
		if !seen[tab] {
			t.Fatalf("missing island tab %d", tab)
		}
	}
}

func TestOrphanedTabsRouteDirectlyWithoutFallback(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60

	for _, tc := range []struct {
		req, want uint8
	}{
		{9, 9},
		{246, 9},
		{133, 133},
		{134, 134},
		{tabIslandOverview, tabIslandOverview},
	} {
		a.openSettings(tc.req)
		if a.Page != PageSettings || a.SettingsTab != tc.want {
			t.Fatalf("openSettings(%d) routed to page=%d tab=%d, want tab=%d", tc.req, a.Page, a.SettingsTab, tc.want)
		}
	}
}

func TestCanonicalPreferenceKeysHaveSingleOwner(t *testing.T) {
	wantOwner := map[string]uint8{
		"SettingsTheme":    0,
		"IslandFontFamily": 4,
		"WordHighlight":    1,
		"Translation":      1,
		"OnlineSongInfo":   1,
	}
	found := map[string][]uint8{}
	for _, cat := range settingsCategories {
		for _, sec := range cat.sections {
			for _, ctrl := range sec.controls {
				if _, tracked := wantOwner[ctrl.key]; tracked {
					found[ctrl.key] = append(found[ctrl.key], sec.tab)
				}
			}
		}
	}
	for key, wantTab := range wantOwner {
		tabs := found[key]
		if len(tabs) != 1 || tabs[0] != wantTab {
			t.Fatalf("key %s owned by tabs %v, want [%d]", key, tabs, wantTab)
		}
	}
}

func TestShell60SettingsInShellNoDuplicateIslandAndControlSearch(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()

	// Sidebar must not have a competing top-level Island route.
	if _, ok := tt.Find("灵动岛"); ok {
		t.Fatal("sidebar still duplicates top-level Island navigation")
	}
	// Header exposes a visible search button with Ctrl+K hint.
	if _, ok := tt.Find("搜索与跳转"); !ok || !tt.HasText("Ctrl+K") {
		t.Fatal("header search button with Ctrl+K hint is missing")
	}

	// Opening System Settings renders inside the shell while keeping the sidebar visible.
	a.openSettings(TabRoot)
	tt.Frame()
	if _, ok := tt.Find("点屿设置视图"); !ok {
		t.Fatal("in-shell settings view not rendered")
	}
	if _, ok := tt.Find("概览"); !ok {
		t.Fatal("main sidebar disappeared when opening System Settings")
	}

	// Palette searches Pages60 routes, settings sections, and individual controls.
	a.paletteQuery = "IslandFontFamily"
	matches := a.paletteMatches()
	var fontMatch *paletteMatch
	for i := range matches {
		if matches[i].kind == paletteMatchControl && matches[i].targetID == "IslandFontFamily" {
			fontMatch = &matches[i]
			break
		}
	}
	if fontMatch == nil {
		t.Fatalf("palette did not return IslandFontFamily control match: %+v", matches)
	}
	a.activatePaletteMatch(*fontMatch)
	tt.Frame()
	tt.Frame()
	if a.Page != PageSettings || a.SettingsTab != 4 {
		t.Fatalf("activating IslandFontFamily routed to page=%d tab=%d", a.Page, a.SettingsTab)
	}
	if a.settingsPanel.highlightTarget != "IslandFontFamily" {
		t.Fatalf("expected highlightTarget=IslandFontFamily, got %q", a.settingsPanel.highlightTarget)
	}
	if a.settingsPanel.scroll.Y <= 0 {
		t.Fatalf("expected scroll-to-control to scroll down to IslandFontFamily, got scroll.Y=%v", a.settingsPanel.scroll.Y)
	}
	// Highlight clears after duration elapses.
	tt.Advance(settingHighlightDuration + 100*time.Millisecond)
	tt.Frame()
	if a.settingsPanel.highlightTarget != "" {
		t.Fatalf("highlight did not expire, still %q", a.settingsPanel.highlightTarget)
	}
}
