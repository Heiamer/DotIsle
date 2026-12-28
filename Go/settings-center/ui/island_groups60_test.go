package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func islandClick60(t *testing.T, tt *ui.Tester, name string) ui.Rect {
	t.Helper()
	node, ok := tt.AccessByRole(ui.RoleButton, name)
	if !ok {
		node, ok = tt.AccessByRole(ui.RoleTab, name)
	}
	if !ok {
		node, ok = tt.AccessByRole(ui.RoleSwitch, name)
	}
	b := node.Bounds
	if !ok || b.W <= 0 || b.H <= 0 || b.Y < couiDesktopTopH || b.Y+b.H > WindowH60-14 {
		t.Fatalf("%q not in visible content: %+v, got %v", name, b, tt.Texts())
	}
	tt.ClickAt(b.Center())
	tt.Frame()
	return b
}

func TestIslandGroupsSearchAndStrip60(t *testing.T) {
	var target ui.Rect
	for _, route := range []string{"strip", "search"} {
		t.Run(route, func(t *testing.T) {
			a, tt := navigationTester60(t)
			var enabled any
			a.Connected = true
			a.onCommand = func(name string, value any) {
				payload, _ := value.(map[string]any)
				if name == "update" && payload["key"] == "MultiMonitor" {
					enabled = payload["value"].(map[string]any)["enabled"]
				}
			}
			if err := tt.Click("灵动岛"); err != nil {
				t.Fatal(err)
			}
			tt.Frame()
			islandClick60(t, tt, "模块")
			tt.Frame()
			if !tt.HasText("屏幕小条") || !tt.HasText("上岛模块与顺序") {
				t.Fatal("module group is incomplete")
			}
			a.Scroll[PageIsland60].ScrollTo(0, 100)
			tt.Frame()
			if a.Scroll[PageIsland60].Y() == 0 {
				t.Fatal("test requires a scrolled module group")
			}
			if route == "strip" {
				islandClick60(t, tt, "更多设置")
			} else {
				if err := tt.Click("搜索功能与设置"); err != nil {
					t.Fatal(err)
				}
				tt.Type("交互与提示")
				tt.Frame()
				islandClick60(t, tt, "交互与提示")
			}
			tt.Frame()
			if a.Page != PageIsland60 || a.islandBaseTab != 2 || a.Scroll[PageIsland60].Y() != 0 || !tt.HasText("多显示器与副屏灵动岛") || !tt.HasText("高级") || tt.HasText("更多设置") {
				t.Fatalf("not at advanced/130: page=%d tab=%d y=%v %v", a.Page, a.islandBaseTab, a.Scroll[PageIsland60].Y(), tt.Texts())
			}
			recordUIFixFrame(t, "advanced-"+route, tt)
			want := !a.multiMonitorConfig().Enabled
			b := islandClick60(t, tt, "副屏灵动岛总开关")
			if enabled != want {
				t.Fatalf("no effective MultiMonitor toggle: got %v want %v", enabled, want)
			}
			if target.W != 0 && target != b {
				t.Fatalf("different target bounds: %v and %v", target, b)
			}
			target = b
		})
	}
}

func TestIslandGroupsLegacyMore60(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = false
	tok := theme60(&a.Palette)
	tt := ui.NewTester(a.viewDynamic(func() { a.islandPersistent60(&tok, 0, 0, 900) }), 920, 1500)
	tt.Frame()
	if err := tt.Click("更多设置"); err != nil {
		t.Fatal(err)
	}
	if a.Page != PageSettings || a.SettingsTab != 130 {
		t.Fatalf("legacy page=%d tab=%d", a.Page, a.SettingsTab)
	}
}

func TestIslandGroupsAdvancedTargets60(t *testing.T) {
	// Install the existing native layout fixture, then navigate from the shell.
	editorFixture(t)
	a, tt := navigationTester60(t)
	if err := tt.Click("灵动岛"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	recordUIFixFrame(t, "basic", tt)
	if tt.HasText("多屏与交互") || tt.HasText("纯净听歌党") || !tt.HasText("顶部悬空距") {
		t.Fatal(tt.Texts())
	}
	islandClick60(t, tt, "高级设置")
	for _, tc := range []struct {
		label, marker string
		base, sub     int
	}{
		{"尺寸与排版", "随歌词调整灵动岛宽度", 3, 0},
		{"材质与取色", "灵动岛颜色来源", 3, 1},
		{"光效与动效", "音乐光晕", 3, 2},
		{"布局编辑器", "启用自定义布局", 4, 0},
		{"多屏与交互", "副屏灵动岛", 2, 0},
	} {
		islandClick60(t, tt, tc.label)
		_, found := tt.Find(tc.marker)
		if a.Page != PageIsland60 || a.islandBaseTab != tc.base || a.islandAdvSubTab != tc.sub || !found || a.onLayoutEditor() != (tc.base == 4) {
			t.Fatalf("%s landed at %d/%d: %v", tc.label, a.islandBaseTab, a.islandAdvSubTab, tt.Texts())
		}
	}
	islandClick60(t, tt, "尺寸与排版")
	islandClick60(t, tt, "岛屿形态与位置")
	if a.islandBaseTab != 0 || !tt.HasText("显示所在屏幕") {
		t.Fatal("missing link back to basic position controls")
	}
}

func TestIslandGroupsQuickConfig60(t *testing.T) {
	a, tt := navigationTester60(t)
	sent, _ := recordIslandWrites60(a)
	if err := tt.Click("灵动岛"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	islandClick60(t, tt, "快速配置")
	recordUIFixFrame(t, "quick-config", tt)
	if len(sent) != 0 || !tt.HasText("点击后立即生效。三套配置都会开启全屏自动隐藏。") {
		t.Fatal("quick configuration must explain effects before writing")
	}
	for _, tc := range []struct {
		title, detail, size string
		dual                bool
	}{
		{"游戏防误触", "迷你胶囊，关闭双胶囊", "Mini", false},
		{"桌面效率党", "标准岛，开启双胶囊、验证码和设备提醒", "Classic", true},
		{"纯净听歌党", "标准岛，关闭双胶囊", "Classic", false},
	} {
		clear(sent)
		if !tt.HasText(tc.detail) {
			t.Fatal(tc.detail)
		}
		islandClick60(t, tt, "场景预设 "+tc.title)
		if sent["IslandSizeMode"] != tc.size || sent["IslandDualSatellite"] != tc.dual || sent["HideIslandWhenFullscreen"] != true {
			t.Fatalf("%s: %v", tc.title, sent)
		}
		if tc.dual && (sent["DeviceRemindersEnabled"] != true || sent["VerificationCodeEnabled"] != true) {
			t.Fatal(sent)
		}
	}
	islandClick60(t, tt, "返回基础")
	if !tt.HasText("全屏应用自动隐藏") {
		t.Fatal(tt.Texts())
	}
}

func TestIslandGroupsNarrow60(t *testing.T) {
	a := applyTestApp60(t)
	a.State["pendingPage"] = ""
	sent, _ := recordIslandWrites60(a)
	const width = 520 + couiDesktopSideW + 2*couiDesktopPadX
	tt := ui.NewTester(a.View, width, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, HighContrast: true, TextScale: 1})
	tt.Frame()
	tt.Frame()
	recordUIFixFrame(t, "narrow-basic", tt)
	islandClick60(t, tt, "迷你胶囊")
	if sent["IslandSizeMode"] != "Mini" {
		t.Fatal(sent)
	}
	before := a.islandDraft.hideFullscreen
	islandClick60(t, tt, "全屏应用自动隐藏")
	if sent["HideIslandWhenFullscreen"] != !before {
		t.Fatal(sent)
	}
	islandClick60(t, tt, "快速配置")
	recordUIFixFrame(t, "narrow-quick", tt)
	var lastBottom float32
	for _, name := range []string{"纯净听歌党", "桌面效率党", "游戏防误触"} {
		button, ok := tt.AccessByRole(ui.RoleButton, "场景预设 "+name)
		b := button.Bounds
		if !ok || b.Y < lastBottom || b.W <= 0 || b.X+b.W > width || b.H <= 0 || b.Y+b.H > WindowH60-14 {
			t.Fatalf("%s out of bounds or overlapping: %v", name, b)
		}
		lastBottom = b.Y + b.H
	}
	islandClick60(t, tt, "高级设置")
	islandClick60(t, tt, "光效与动效")
	if !tt.HasText("音乐光晕") {
		t.Fatal(tt.Texts())
	}
	recordUIFixFrame(t, "narrow-motion", tt)
}
