package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestIsUnifiedIslandSettingTabExcludes132AndIncludes135(t *testing.T) {
	included := []uint8{128, 129, 130, 131, tabIslandProgressStyles}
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
		a.Page = PageIsland60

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
			{131, islandMotionStage60, 1, true},
			{tabIslandProgressStyles, islandMotionStage60, 0, false},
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

}

func TestShell60SettingsSearchClickRouting(t *testing.T) {
	RegisterFonts()
	for _, tc := range []struct {
		query string
		page  int
		tab   uint8
	}{
		{"播放器与同步", PageSettings, 132},
		{"播放进度样式", PageIsland60, 0},
	} {
		t.Run(tc.query, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.State["pendingPage"] = ""
			a.Page = PageIsland60
			a.openSettings(TabRoot)
			tt := ui.NewTester(a.View, 1220, 900)
			tt.Frame()
			if err := tt.Click("搜索功能与设置"); err != nil {
				t.Fatal(err)
			}
			tt.Type(tc.query)
			tt.Frame()
			if err := tt.Click(tc.query); err != nil {
				t.Fatal(err)
			}
			tt.Frame()
			if a.Page != tc.page || (tc.page == PageSettings && a.SettingsTab != tc.tab) {
				t.Fatalf("搜索结果跳转错误：page=%d tab=%d", a.Page, a.SettingsTab)
			}
			if tc.page == PageIsland60 && a.islandBaseTab != islandMotionStage60 {
				t.Fatalf("播放进度样式未进入动效页：baseTab=%d", a.islandBaseTab)
			}
			if a.topSearchQuery20 != "" {
				t.Fatalf("跳转后未清空搜索词：%q", a.topSearchQuery20)
			}
		})
	}
}

func TestMotionStageShowsProgressStyles(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Page, a.islandBaseTab = PageIsland60, islandMotionStage60
	tt := ui.NewTester(a.viewDynamic(func() { a.island20Page(16, 16, 940) }), 980, 1200)
	tt.Frame()
	if err := tt.Click("进度条样式"); err != nil {
		t.Fatalf("open bar style menu: %v", err)
	}
	tt.Frame()
	if !tt.HasText("标准") || !tt.HasText("波浪") {
		t.Fatalf("bar style menu missing expected options: %v", tt.Texts())
	}
	if err := tt.Click("标准"); err != nil {
		t.Fatalf("pick bar style: %v", err)
	}
	tt.Frame()
	if err := tt.Click("滑块样式"); err != nil {
		t.Fatalf("open thumb style menu: %v", err)
	}
	tt.Frame()
	if !tt.HasText("无滑块") || !tt.HasText("十二叶") {
		t.Fatalf("thumb style menu missing expected options: %v", tt.Texts())
	}
	if tt.HasText("布局编辑器") {
		t.Fatal("standalone layout editor is still exposed")
	}
}

func TestApplyPendingPageLayoutAndFallback(t *testing.T) {
	t.Run("Shell60 routes pendingPage layout to PageIsland60 motion stage", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageIsland60

		a.State["pendingPage"] = "  LaYoUt  "
		a.State["pendingRequestId"] = float64(101)
		a.applyPendingPage()
		if a.Page != PageIsland60 || a.islandBaseTab != islandMotionStage60 {
			t.Fatalf("pendingPage=layout under Shell60: got (page=%d, baseTab=%d), want (PageIsland60=%d, motion stage)",
				a.Page, a.islandBaseTab, PageIsland60)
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
		if a.Page != PageIsland60 || acks != 1 {
			t.Fatalf("unknown pendingPage under Shell60: got (page=%d, acks=%d), want (PageIsland60=%d, 1)",
				a.Page, acks, PageIsland60)
		}
	})
}
