package ui

import (
	"fmt"
	"testing"

	"github.com/egoist/mygo/ui"
)

func layoutTester60(t *testing.T, page int, w, h float32) (*App, *ui.Tester) {
	t.Helper()
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60, a.Page = true, page
	a.State["pendingPage"] = ""
	a.State["aiQuota"] = map[string]any{"settings": map[string]any{"enabled": true}}
	a.State["calendarSync"] = map[string]any{"settings": map[string]any{"enabled": true}}
	a.State["reminderPlugins"] = map[string]any{"hydration": map[string]any{"enabled": true}}
	tt := ui.NewTester(a.View, w, h)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()
	tt.Frame()
	return a, tt
}

// Every destination stays on screen with all modules enabled, folded or not.
func TestLayoutSidebarShowsEveryDestination(t *testing.T) {
	for _, size := range [][2]float32{{1220, 760}, {900, 680}} {
		a, tt := layoutTester60(t, PageIsland60, size[0], size[1])
		count, bottom := 0, float32(0)
		for _, group := range a.sideNavGroups60() {
			for _, item := range group.items {
				count++
				node, ok := tt.AccessByRole(ui.RoleButton, item.label)
				if !ok || node.Bounds.Y < bottom {
					t.Fatalf("%v: %s missing or overlapping: %+v", size, item.label, node.Bounds)
				}
				bottom = node.Bounds.Y + node.Bounds.H
			}
		}
		sponsor, _ := tt.AccessByRole(ui.RoleButton, "赞助支持点屿")
		if count != 9 || bottom > sponsor.Bounds.Y {
			t.Fatalf("%v: %d destinations end at %v, sponsor card at %v", size, count, bottom, sponsor.Bounds.Y)
		}
	}
}

// The highlight of a pinned item must not animate from where another window height put it.
func TestLayoutSidebarHighlightFollowsWindowHeight(t *testing.T) {
	a := newTestApp(t)
	a.Shell60, a.Page = true, PageSettings
	a.State["pendingPage"] = ""
	for _, h := range []float32{760, 1100} {
		tt := ui.NewTester(a.viewDynamic(a.view60), 1220, h)
		tt.Frame()
		if spring := a.signals().springs[fmt.Sprintf("side20-pill-%d", PageModules60)]; spring == nil || !spring.settled() {
			t.Fatalf("height %v: highlight is still moving", h)
		}
	}
}

func TestLayoutInboxLivesInNotifications(t *testing.T) {
	a, tt := layoutTester60(t, PageNotifications, 1220, 760)
	if tt.HasText("收件箱是空的") {
		t.Fatal("records tab must open first")
	}
	if err := tt.Click("通知收件箱"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if !tt.HasText("收件箱是空的") || a.notifTab60 != 1 {
		t.Fatal("inbox tab did not open")
	}
	a.navigate(PageShelf60)
	tt.Frame()
	if tt.HasText("通知收件箱") {
		t.Fatal("shelf page still carries the inbox")
	}
}

func TestLayoutWidgetInspectorStaysWhileGalleryScrolls(t *testing.T) {
	a, tt := layoutTester60(t, PageWidgets, 1220, 760)
	before, ok := tt.Find("WidgetLibraryOpacity")
	if !ok {
		t.Fatal("inspector missing")
	}
	a.Scroll[PageWidgets].ScrollTo(0, 1500)
	tt.Frame()
	tt.Frame()
	if after, _ := tt.Find("WidgetLibraryOpacity"); a.Scroll[PageWidgets].Y() != 1500 || after != before {
		t.Fatalf("inspector moved with the gallery: %v -> %v", before, after)
	}
}

func TestLayoutStripKeepsAllOptions(t *testing.T) {
	a, _ := layoutTester60(t, PageIsland60, 1220, 760)
	a.Connected = true
	a.showIslandGroup60(2, 1)
	tt := ui.NewTester(a.View, 1220, 2600)
	tt.Frame()
	tt.Frame()
	if a.persistentConfigSnapshot()["mode"] == "active_only" {
		if err := tt.Click("开启常驻模式"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
	}
	for _, label := range []string{"精简刘海胶囊", "桌面信息长条", "贴边隐身唤醒", "悬停触发延迟", "停靠位置", "窗口最大化时自动变淡", "播放音乐时自动收拢", "滚轮快速切换指标"} {
		if !tt.HasText(label) {
			t.Fatalf("persistent option %q is gone", label)
		}
	}
	if err := tt.Click("静息形态 桌面信息长条"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	for _, label := range []string{"长条最多同屏显示", "已选显示项"} {
		if !tt.HasText(label) {
			t.Fatalf("strip option %q is gone", label)
		}
	}
}

func TestLayoutWidePagesAreCapped(t *testing.T) {
	_, tt := layoutTester60(t, PageSettings, 1920, 1080)
	node, ok := tt.AccessByRole(ui.RoleButton, "AutoStart")
	if !ok {
		t.Fatal("missing settings row")
	}
	left := couiDesktopSideExpandedW + settingsNavW60
	if right := node.Bounds.X + node.Bounds.W; right > left+(1920-left+pageMaxW60(PageSettings))/2 {
		t.Fatalf("settings rows stretch to %v", right)
	}
}

func TestLayoutEachOptionHasOneHome(t *testing.T) {
	seen := map[string][]string{}
	visit := func(name string, setup func(*App)) {
		a, _ := layoutTester60(t, PageIsland60, 1220, 760)
		a.Connected = true
		setup(a)
		tt := ui.NewTester(a.View, 1220, 4200)
		tt.Frame()
		tt.Frame()
		found := map[string]bool{}
		for _, node := range tt.AccessAll() {
			if !found[node.Name] {
				found[node.Name] = true
				seen[node.Name] = append(seen[node.Name], name)
			}
		}
	}
	for _, section := range islandSections60 {
		visit("island/"+section.name, func(a *App) {
			a.islandBaseTab, a.islandAdvSubTab = section.base, section.sub
			if section.base == 3 {
				a.settings()["IslandColorSource"] = "Custom"
			}
			if section.base > 2 {
				a.islandAdvSubTab = 1
			}
		})
	}
	for _, category := range settingsCategories {
		for _, section := range category.sections {
			if category.name != "灵动岛" && category.name != "效率工具" {
				visit("settings/"+section.name, func(a *App) { a.openSettings(section.tab) })
			}
		}
	}
	for _, label := range []string{
		"灵动岛显示", "全屏应用自动隐藏", "逐字高亮", "封面取色", "音乐光晕", "OnlineSongInfo", "CompactTranslation",
		"ChineseTwoLine", "TranslationButton", "Translation", "外观深色", "一句话提醒快捷键", "弹簧质量", "选主色",
	} {
		if len(seen[label]) != 1 {
			t.Errorf("%s appears on %v, want exactly one page", label, seen[label])
		}
	}
}

func TestLayoutPluginCardMovesToFocusPageAndBack(t *testing.T) {
	a, _ := layoutTester60(t, PageIsland60, 1220, 760)
	a.Connected = true
	a.State["plugins"] = []any{map[string]any{"id": "example.hello", "name": "示例", "enabled": true,
		"views": map[string]any{"overview": []any{map[string]any{"kind": "metric", "text": "42", "label": "记录"}}}}}
	a.navigate(PagePlugins)
	tt := ui.NewTester(a.View, 1220, 2000)
	tt.Frame()
	tt.Frame()
	if err := tt.Click("添加插件到专注页 示例"); err != nil {
		t.Fatal(err)
	}
	a.navigate(PageFocus60)
	tt.Frame()
	tt.Frame()
	if !tt.HasText("42") {
		t.Fatal("plugin card is not on the focus page")
	}
	if err := tt.Click("移出专注页 plugin:example.hello"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if tt.HasText("42") {
		t.Fatal("plugin card cannot be removed")
	}
}
