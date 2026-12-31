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
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()
	return a, tt
}

func TestShellNavigationDeduplicatedOverviewAndIsland(t *testing.T) {
	a, tt := navigationTester60(t)
	click := func(label string) {
		t.Helper()
		if err := tt.Click(label); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	for _, gone := range []string{"首页", "概览", "滚动视图", "编辑布局"} {
		if _, ok := tt.AccessByRole(ui.RoleButton, gone); ok {
			t.Fatalf("%s must be gone", gone)
		}
	}
	a.navigate(PageOverview60)
	if a.Page != PageIsland60 {
		t.Fatalf("the old overview route landed on page=%d, want the island page", a.Page)
	}
	tt.Frame()
	for _, text := range tt.Texts() {
		if len(text) == 3 && text[1:] == "/6" {
			t.Fatalf("sidebar still shows an extension count %q", text)
		}
	}

	click("灵动岛")
	if a.Page != PageIsland60 || !tt.HasText("实时预览") {
		t.Fatalf("island page missing preview: page=%d", a.Page)
	}
	click("动效")
	if a.islandBaseTab != islandMotionStage60 || (!tt.HasText("暂停示例") && !tt.HasText("播放示例")) {
		t.Fatalf("island motion stage missing: tab=%d", a.islandBaseTab)
	}
	click("专注与待办")
	for _, want := range []string{"今日用机时长", "系统与外设", "待办清单", "专注计时"} {
		if !tt.HasText(want) {
			t.Fatalf("%s is no longer reachable", want)
		}
	}
}

func TestQuotaSourcesDialogClosesViaCloseButtonAndEscape(t *testing.T) {
	a, tt := navigationTester60(t)
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{"id": "kimi", "name": "Kimi Code", "kind": "api", "auth": "apiKey"},
		},
	}
	a.navigate(PageQuota60)
	a.quotaSources.open = true
	a.Refresh()
	tt.Frame()
	if !tt.HasText("AI 额度来源") {
		t.Fatal("AI 额度来源 dialog did not render")
	}
	// 点击右上角关闭按钮应立即关闭弹窗
	if err := tt.Click("关闭额度来源"); err != nil {
		t.Fatalf("click close button failed: %v", err)
	}
	tt.Frame()
	if a.quotaSources.open || tt.HasText("全部来源目录") {
		t.Fatalf("AI 额度来源 dialog failed to close after clicking ×: open=%v hasText=%v texts=%v", a.quotaSources.open, tt.HasText("全部来源目录"), tt.Texts())
	}

	// 再次打开后，按 Esc 也必须能够立即关闭
	a.quotaSources.open = true
	a.Refresh()
	tt.Frame()
	if !tt.HasText("全部来源目录") {
		t.Fatal("AI 额度来源 dialog did not reopen")
	}
	tt.KeyPress(0, ui.KeyEscape)
	tt.Frame()
	if a.quotaSources.open || tt.HasText("全部来源目录") {
		t.Fatalf("AI 额度来源 dialog failed to close on Escape: open=%v hasText=%v", a.quotaSources.open, tt.HasText("全部来源目录"))
	}
}

func TestShellNavigationGlobalSearch(t *testing.T) {
	for _, tc := range []struct {
		query, result string
		page          int
		tab           uint8
		base, sub     int
	}{
		{"首页", "用机时长与日历", PageFocus60, 0, 0, 0},
		{"概览", "用机时长与日历", PageFocus60, 0, 0, 0},
		{"功能中心", "功能中心", PageModules60, 0, 0, 0},
		{"扩展模块", "功能中心", PageModules60, 0, 0, 0},
		{"通用设置", "通用设置", PageSettings, 4, 0, 0},
		{"备份", "配置备份与恢复", PageSettings, 4, 0, 0},
		{"播放器与同步", "播放器与同步", PageSettings, 132, 0, 0},
		{"歌词柔光", "歌词与本地文件", PageSettings, 1, 0, 0},
		{"尺寸与排版", "尺寸与排版", PageIsland60, 0, 3, 0},
		{"材质与取色", "材质与取色", PageIsland60, 0, 3, 1},
		{"多屏与交互", "多屏与交互", PageIsland60, 0, 2, 0},
		{"圆角", "光效与动效", PageIsland60, 0, islandMotionStage60, 1},
		{"滑块样式", "播放进度样式", PageIsland60, 0, islandMotionStage60, 0},
	} {
		t.Run(tc.query, func(t *testing.T) {
			a, tt := navigationTester60(t)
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
