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
	seenKeys := map[string]uint8{}
	seenTargets := map[string]uint8{}
	for _, category := range settingsCategories {
		if category.name == "灵动岛" {
			t.Fatal("灵动岛 category must be removed from settingsCategories")
		}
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
	for _, tab := range []uint8{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, tabExtensions, tabWeatherDaily, tabHotkeysReminders, 132} {
		if !seen[tab] {
			t.Fatalf("missing settings tab %d", tab)
		}
	}
	for _, removed := range []uint8{128, 129, 130, 131, 133, 134, 135, tabIslandOverview} {
		if seen[removed] {
			t.Fatalf("relocated island tab %d must not remain in settingsCategories", removed)
		}
	}
	// Verify all legacy IPC island tab routes redirect to PageIsland60 sections.
	legacy := map[uint8]int{
		240:               islandSectionOverview,
		tabIslandOverview: islandSectionOverview,
		128:               islandSectionAppearance,
		129:               islandSectionAppearance,
		130:               islandSectionInteraction,
		131:               islandSectionMotion,
		135:               islandSectionAppearance,
	}
	for tab, wantSection := range legacy {
		a := newTestApp(t)
		a.openSettings(tab)
		if a.Page != PageIsland60 || a.islandSection60 != wantSection {
			t.Fatalf("openSettings(%d) -> page=%d section=%d, want PageIsland60/%d", tab, a.Page, a.islandSection60, wantSection)
		}
	}
}

func TestModuleManagerTabCapabilityGating(t *testing.T) {
	// Capability off (default / false): tab 9 and legacy tab 246 route cleanly to tab 3 (About and Updates)
	// and ModuleManager is excluded from search and visible sections.
	a := newTestApp(t)
	a.Page = PageOverview60
	a.State["capabilities"] = map[string]any{"moduleManagement": false}

	for _, req := range []uint8{9, 246} {
		a.openSettings(req)
		if a.Page != PageSettings || a.SettingsTab != 3 {
			t.Fatalf("capability-off openSettings(%d) routed to page=%d tab=%d, want PageSettings/tab=3", req, a.Page, a.SettingsTab)
		}
	}
	if items := a.searchSettingsItems("模块管理"); len(items) != 0 {
		t.Fatalf("capability-off searchSettingsItems(模块管理) returned %d items, want 0", len(items))
	}
	if matches := a.searchPaletteMatches("ModuleManager"); len(matches) != 0 {
		t.Fatalf("capability-off searchPaletteMatches(ModuleManager) returned %d items, want 0", len(matches))
	}

	// Capability on (true): tab 9 and legacy tab 246 route directly to tab 9 and appear in search.
	a.State["capabilities"] = map[string]any{"moduleManagement": true}
	for _, req := range []uint8{9, 246} {
		a.openSettings(req)
		if a.Page != PageSettings || a.SettingsTab != 9 {
			t.Fatalf("capability-on openSettings(%d) routed to page=%d tab=%d, want PageSettings/tab=9", req, a.Page, a.SettingsTab)
		}
	}
	if items := a.searchSettingsItems("模块管理"); len(items) == 0 {
		t.Fatal("capability-on searchSettingsItems(模块管理) returned 0 items, want >= 1")
	}
}

func TestCanonicalPreferenceKeysHaveSingleOwner(t *testing.T) {
	wantOwner := map[string]uint8{
		"SettingsTheme":    0,
		"IslandFontFamily": 128,
		"WordHighlight":    1,
		"Translation":      1,
		"OnlineSongInfo":   1,
	}
	found := map[string][]uint8{}
	for _, cat := range allSearchableCategories() {
		for _, sec := range cat.sections {
			for _, ctrl := range sec.controls {
				if _, tracked := wantOwner[ctrl.key]; tracked {
					found[ctrl.key] = append(found[ctrl.key], ctrl.tab)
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

func TestShell60SettingsInShellAndControlSearch(t *testing.T) {
	a := newTestApp(t)
	a.Page = PageOverview60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()

	// Sidebar exposes top-level Island hub.
	if _, ok := tt.Find("灵动岛"); !ok {
		t.Fatal("sidebar missing top-level Island hub navigation")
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

	// Palette searches Pages60 routes, settings sections, and individual controls (including Island controls).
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
	if a.Page != PageIsland60 || a.islandSection60 != islandSectionAppearance {
		t.Fatalf("activating IslandFontFamily routed to page=%d section=%d", a.Page, a.islandSection60)
	}
	if a.settingsPanel.highlightTarget != "IslandFontFamily" {
		t.Fatalf("expected highlightTarget=IslandFontFamily, got %q", a.settingsPanel.highlightTarget)
	}
	if a.islandSectionScroll60[islandSectionAppearance].Y <= 0 {
		t.Fatalf("expected scroll-to-control to scroll down to IslandFontFamily, got scroll.Y=%v", a.islandSectionScroll60[islandSectionAppearance].Y)
	}
	// Highlight clears after duration elapses.
	tt.Advance(settingHighlightDuration + 100*time.Millisecond)
	tt.Frame()
	if a.settingsPanel.highlightTarget != "" {
		t.Fatalf("highlight did not expire, still %q", a.settingsPanel.highlightTarget)
	}
}
