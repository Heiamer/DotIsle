package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func navigationTester60(t *testing.T) (*App, *ui.Tester) {
	t.Helper()
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = false
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()
	return a, tt
}

func TestShellNavigationHomeAndOverview(t *testing.T) {
	a, tt := navigationTester60(t)
	click := func(label string) {
		t.Helper()
		if err := tt.Click(label); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	checkHome := func() {
		t.Helper()
		if a.Page != PageHome || !tt.HasText("常用入口") || a.navSelected60(PageOverview60) || a.layoutEdit60 {
			t.Fatal("home must be independent of the overview and its editor")
		}
		for _, label := range []string{"卡片视图", "滚动视图", "编辑布局"} {
			if _, ok := tt.Find(label); ok {
				t.Fatalf("overview action %q appeared on home", label)
			}
		}
		for _, text := range tt.Texts() {
			if len(text) == 3 && text[1:] == "/6" {
				t.Fatalf("sidebar still shows an extension count %q", text)
			}
		}
	}
	checkHome()
	click("功能概览：查看音乐、专注、待办与系统状态")
	if a.Page != PageOverview60 || !tt.HasText("今日用机时长") {
		t.Fatal("home shortcut did not open the overview")
	}
	click("滚动视图")
	if a.layout.OverviewView != "scroll" {
		t.Fatal("scroll view selection did not take effect")
	}
	click("卡片视图")
	if a.layout.OverviewView != "cards" {
		t.Fatal("card view selection did not take effect")
	}
	click("编辑布局")
	if !a.layoutEdit60 {
		t.Fatal("overview editor did not open")
	}
	click("取消")
	click("首页")
	checkHome()
}

func TestShellNavigationHomeStatus(t *testing.T) {
	a, tt := navigationTester60(t)
	for _, tc := range []struct {
		connected     bool
		badge, detail string
	}{
		{false, "等待连接", "请启动点屿主程序，连接后即可查看实时预览。"},
		{true, "已连接", "打开灵动岛设置，调整位置并查看实时预览。"},
	} {
		a.Connected = tc.connected
		a.Refresh()
		tt.Frame()
		if !tt.HasText(tc.badge) || !tt.HasText(tc.detail) || tt.HasText("欢迎使用点屿") {
			t.Fatalf("unexpected home status for connected=%v: %v", tc.connected, tt.Texts())
		}
		for _, label := range []string{"灵动岛：位置、外观、交互与预览", "功能中心：启用需要的功能，进入各自配置", "功能概览：查看音乐、专注、待办与系统状态", "通用设置：主题、启动、隐私与快捷键"} {
			if node, ok := tt.AccessByRole(ui.RoleButton, label); !ok || node.Bounds.H == 0 {
				t.Fatalf("missing home shortcut %q", label)
			}
		}
		recordUIFixFrame(t, "home-"+tc.badge, tt)
	}
	if err := tt.Click("打开灵动岛设置"); err != nil || a.Page != PageIsland60 {
		t.Fatalf("home status action failed: page=%d err=%v", a.Page, err)
	}
}

func TestShellNavigationGlobalSearch(t *testing.T) {
	for _, tc := range []struct {
		query, result string
		page          int
		tab           uint8
		base, sub     int
	}{
		{"首页", "首页", PageHome, 0, 0, 0},
		{"概览", "概览", PageOverview60, 0, 0, 0},
		{"功能概览", "概览", PageOverview60, 0, 0, 0},
		{"功能中心", "功能中心", PageModules60, 0, 0, 0},
		{"扩展模块", "功能中心", PageModules60, 0, 0, 0},
		{"通用设置", "通用设置", PageSettings, 4, 0, 0},
		{"备份", "配置备份与恢复", PageSettings, 4, 0, 0},
		{"播放器与同步", "播放器与同步", PageSettings, 132, 0, 0},
		{"歌词柔光", "歌词与本地文件", PageSettings, 1, 0, 0},
		{"尺寸与排版", "尺寸与排版", PageIsland60, 0, 3, 0},
		{"材质与取色", "材质与取色", PageIsland60, 0, 3, 1},
		{"交互与提示", "交互与提示", PageIsland60, 0, 2, 0},
		{"圆角", "光效与动效", PageIsland60, 0, 3, 2},
		{"布局编辑器", "布局编辑器", PageIsland60, 0, 4, 0},
	} {
		t.Run(tc.query, func(t *testing.T) {
			a, tt := navigationTester60(t)
			if tc.page == PageHome {
				if err := tt.Click("功能中心"); err != nil {
					t.Fatal(err)
				}
				tt.Frame()
			}
			if err := tt.Click("搜索功能与设置"); err != nil {
				t.Fatal(err)
			}
			tt.Type(tc.query)
			tt.Frame()
			if !tt.HasText("全局搜索") || a.topSearchQuery20 != tc.query {
				t.Fatalf("search inactive for %q, got %q", tc.query, a.topSearchQuery20)
			}
			// A result can have the same name as a sidebar button.
			var result ui.Rect
			for _, node := range tt.AccessAll() {
				if node.Role == ui.RoleButton && node.Name == tc.result && node.Bounds.X >= couiDesktopSideW && node.Bounds.H > 0 {
					result = node.Bounds
					break
				}
			}
			if result.W == 0 {
				t.Fatalf("no visible result for %q: %v", tc.result, tt.Texts())
			}
			tt.ClickAt(result.Center())
			tt.Frame()
			if a.topSearchQuery20 != "" || tt.HasText("全局搜索") || a.Page != tc.page {
				t.Fatalf("after click: query=%q page=%d, want page=%d", a.topSearchQuery20, a.Page, tc.page)
			}
			if tc.page == PageSettings && a.SettingsTab != tc.tab {
				t.Fatalf("settings tab=%d, want %d", a.SettingsTab, tc.tab)
			}
			if tc.page == PageIsland60 && (a.islandBaseTab != tc.base || a.islandAdvSubTab != tc.sub) {
				t.Fatalf("island segment=%d/%d, want %d/%d", a.islandBaseTab, a.islandAdvSubTab, tc.base, tc.sub)
			}
			if tc.page == PageModules60 && tt.HasText("扩展模块") {
				t.Fatal("feature hub still uses the former page title")
			}
		})
	}
}
