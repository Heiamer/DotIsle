package ui

import (
	"testing"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func TestIsUnifiedIslandSettingTabExcludes132AndIncludes135(t *testing.T) {
	included := []uint8{128, 129, 130, 131, TabLayoutEditor}
	for _, tab := range included {
		if !isUnifiedIslandSettingTab(tab) {
			t.Errorf("isUnifiedIslandSettingTab(%d) = false, want true", tab)
		}
	}
	excluded := []uint8{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, tabExtensions, 132, 133, 134, 240, 241}
	for _, tab := range excluded {
		if isUnifiedIslandSettingTab(tab) {
			t.Errorf("isUnifiedIslandSettingTab(%d) = true, want false", tab)
		}
	}
}

func TestShell60SettingsSearchRoutingAndNoHijack132(t *testing.T) {
	t.Run("Shell60 keeps 132 in settings and routes 128..131 and 135 to unified island", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.State["pendingPage"] = ""
		a.Page = PageOverview60

		// Tab 132 ("播放器与同步") belongs to "音乐与歌词" and must NOT be hijacked.
		a.openSettingsSearchMatch(132)
		if a.Page != PageSettings || a.SettingsTab != 132 {
			t.Fatalf("tab 132 under Shell60: got (page=%d, tab=%d), want (PageSettings=%d, 132)",
				a.Page, a.SettingsTab, PageSettings)
		}

		// Tabs 128..131 and 135 must route to PageIsland60 with the expected segment tabs.
		islandCases := []struct {
			tab         uint8
			wantBaseTab int
			wantAdvSub  int
			checkAdvSub bool
		}{
			{128, 3, 0, true},
			{129, 3, 1, true},
			{130, 2, 0, false},
			{131, 3, 2, true},
			{TabLayoutEditor, 4, 0, false},
		}
		for _, tc := range islandCases {
			a.openSettings(TabRoot)
			a.openSettingsSearchMatch(tc.tab)
			if a.Page != PageIsland60 {
				t.Fatalf("tab %d under Shell60: got page=%d, want PageIsland60 (%d)", tc.tab, a.Page, PageIsland60)
			}
			if a.islandBaseTab != tc.wantBaseTab {
				t.Fatalf("tab %d under Shell60: got islandBaseTab=%d, want %d", tc.tab, a.islandBaseTab, tc.wantBaseTab)
			}
			if tc.checkAdvSub && a.islandAdvSubTab != tc.wantAdvSub {
				t.Fatalf("tab %d under Shell60: got islandAdvSubTab=%d, want %d", tc.tab, a.islandAdvSubTab, tc.wantAdvSub)
			}
		}
	})

	t.Run("Legacy shell keeps all tabs in settings panel", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = false
		a.State["pendingPage"] = ""
		a.Page = PageHome

		for _, tab := range []uint8{128, 129, 130, 131, 132, TabLayoutEditor} {
			a.openSettingsSearchMatch(tab)
			if a.Page != PageSettings || a.SettingsTab != tab {
				t.Fatalf("tab %d under legacy shell: got (page=%d, tab=%d), want (PageSettings=%d, %d)",
					tab, a.Page, a.SettingsTab, PageSettings, tab)
			}
		}
	})
}

func TestShell60SettingsSearchClickAndEnterKeyRouting(t *testing.T) {
	RegisterFonts()

	t.Run("clicking search result 播放器与同步 keeps tab 132 in PageSettings", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.State["pendingPage"] = ""
		a.Page = PageOverview60
		a.openSettings(TabRoot)

		tt := ui.NewTester(a.viewDynamic(func() {
			ui.Box().Style(style.Width(style.Fill), style.Height(style.Fill)).Children(func() {
				a.settingsPanelView(1024, 720)
			})
		}), 1024, 720)
		tt.Frame()

		if err := tt.Click("搜索设置"); err != nil {
			t.Fatal(err)
		}
		tt.Type("播放器与同步")
		tt.Frame()
		if err := tt.Click("设置搜索结果 播放器与同步"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
		if a.Page != PageSettings || a.SettingsTab != 132 {
			t.Fatalf("clicking search result 播放器与同步 under Shell60: got (page=%d, tab=%d), want (PageSettings=%d, 132)",
				a.Page, a.SettingsTab, PageSettings)
		}
	})

	t.Run("pressing Enter on search 布局编辑器 routes to PageIsland60 tab 4", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.State["pendingPage"] = ""
		a.Page = PageOverview60
		a.openSettings(TabRoot)

		tt := ui.NewTester(a.viewDynamic(func() {
			ui.Box().Style(style.Width(style.Fill), style.Height(style.Fill)).Children(func() {
				a.settingsPanelView(1024, 720)
			})
		}), 1024, 720)
		tt.Frame()

		if err := tt.Click("搜索设置"); err != nil {
			t.Fatal(err)
		}
		tt.Type("布局编辑器")
		tt.Key(0, ui.KeyEnter)
		tt.Frame()
		if a.Page != PageIsland60 || a.islandBaseTab != 4 {
			t.Fatalf("pressing Enter on search 布局编辑器 under Shell60: got (page=%d, baseTab=%d), want (PageIsland60=%d, 4)",
				a.Page, a.islandBaseTab, PageIsland60)
		}
	})
}

func TestOnLayoutEditorAndPreviewLifecycleInShell60(t *testing.T) {
	a := newTestApp(t)
	a.Connected = true
	a.Shell60 = true

	// Shell60 PageIsland60 + islandBaseTab == 4 must be recognized as layout editor.
	a.Page = PageIsland60
	a.islandBaseTab = 4
	if !a.onLayoutEditor() {
		t.Fatal("onLayoutEditor() = false for Shell60 PageIsland60 islandBaseTab==4, want true")
	}

	preview := &layoutPreviewFrame{Width: 400, Height: 120}
	a.musicEditor = &musicEditor{
		Baseline: layoutJSON(musicLayout{}),
		Preview:  preview,
	}
	a.releaseLayoutPreview()
	if a.musicEditor == nil || a.musicEditor.Preview != preview {
		t.Fatal("releaseLayoutPreview() dropped preview while active on Shell60 unified layout editor")
	}

	// Leaving islandBaseTab 4 disables onLayoutEditor() and allows releaseLayoutPreview() to release.
	for _, tab := range []int{0, 1, 2, 3} {
		a.islandBaseTab = tab
		if a.onLayoutEditor() {
			t.Fatalf("onLayoutEditor() = true for PageIsland60 islandBaseTab==%d, want false", tab)
		}
	}
	a.releaseLayoutPreview()
	if a.musicEditor != nil {
		t.Fatal("releaseLayoutPreview() did not release clean musicEditor after leaving layout editor tab")
	}

	// Legacy settings tab 135 remains recognized regardless of Shell60.
	a.Shell60 = false
	a.Page = PageIsland60
	a.islandBaseTab = 4
	if a.onLayoutEditor() {
		t.Fatal("onLayoutEditor() = true for non-Shell60 PageIsland60, want false")
	}
	a.Page = PageSettings
	a.SettingsTab = TabLayoutEditor
	if !a.onLayoutEditor() {
		t.Fatal("onLayoutEditor() = false for PageSettings TabLayoutEditor, want true")
	}
}

func TestUnifiedIslandTab4RendersLayoutEditor(t *testing.T) {
	RegisterFonts()
	a := editorFixture(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.islandBaseTab = 4

	tt := ui.NewTester(a.viewDynamic(func() { a.island20Page(16, 16, 940) }), 980, 1200)
	tt.Frame()

	if a.musicEditor == nil {
		t.Fatal("unified Island hub tab 4 did not initialize musicEditor")
	}
	if _, found := tt.Find("启用自定义布局"); !found {
		t.Fatal("unified Island hub tab 4 did not render layout editor toggle (启用自定义布局)")
	}
	if _, found := tt.Find("布局预览面板"); !found {
		t.Fatal("unified Island hub tab 4 did not render layout preview panel (布局预览面板)")
	}
}

func TestApplyPendingPageLayoutAndFallback(t *testing.T) {
	t.Run("Shell60 routes pendingPage layout to PageIsland60 tab 4", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageOverview60

		a.State["pendingPage"] = "  LaYoUt  "
		a.State["pendingRequestId"] = float64(101)
		a.applyPendingPage()
		if a.Page != PageIsland60 || a.islandBaseTab != 4 {
			t.Fatalf("pendingPage=layout under Shell60: got (page=%d, baseTab=%d), want (PageIsland60=%d, 4)",
				a.Page, a.islandBaseTab, PageIsland60)
		}
		if !a.onLayoutEditor() {
			t.Fatal("onLayoutEditor() should be true immediately after pendingPage=layout in Shell60")
		}
	})

	t.Run("Legacy shell routes pendingPage layout to PageSettings TabLayoutEditor", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = false
		a.Page = PageHome

		a.State["pendingPage"] = "layout"
		a.State["pendingRequestId"] = float64(102)
		a.applyPendingPage()
		if a.Page != PageSettings || a.SettingsTab != TabLayoutEditor {
			t.Fatalf("pendingPage=layout under legacy shell: got (page=%d, tab=%d), want (PageSettings=%d, %d)",
				a.Page, a.SettingsTab, PageSettings, TabLayoutEditor)
		}
	})

	t.Run("Unknown pendingPage falls back and whitespace-only is ignored", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageIsland60
		var acks int
		a.onCommand = func(name string, _ any) {
			if name == "pageSeen" {
				acks++
			}
		}

		a.State["pendingPage"] = "   \t "
		a.State["pendingRequestId"] = float64(103)
		a.applyPendingPage()
		if a.Page != PageIsland60 || acks != 0 {
			t.Fatalf("whitespace-only pendingPage should be ignored: got (page=%d, acks=%d)", a.Page, acks)
		}

		a.State["pendingPage"] = "not-a-real-route"
		a.State["pendingRequestId"] = float64(104)
		a.applyPendingPage()
		if a.Page != PageOverview60 || acks != 1 {
			t.Fatalf("unknown pendingPage under Shell60: got (page=%d, acks=%d), want (PageOverview60=%d, 1)",
				a.Page, acks, PageOverview60)
		}
	})
}
