package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func generalClick60(t *testing.T, tt *ui.Tester, name string) {
	t.Helper()
	n, ok := tt.AccessByRole(ui.RoleButton, name)
	b := n.Bounds
	if !ok || n.Disabled || b.W <= 0 || b.H <= 0 || b.Y < 0 || b.Y+b.H > WindowH60-14 {
		t.Fatalf("missing visible action %q: %+v", name, b)
	}
	tt.ClickAt(b.Center())
	tt.Frame()
	tt.Frame()
}

func generalClickContent60(t *testing.T, tt *ui.Tester, minX float32, name string) {
	t.Helper()
	var n ui.AccessInfo
	ok := false
	for _, cand := range tt.AccessAll() {
		if cand.Role == ui.RoleButton && cand.Name == name && cand.Bounds.X >= minX {
			n = cand
			ok = true
			break
		}
	}
	b := n.Bounds
	if !ok || n.Disabled || b.W <= 0 || b.H <= 0 || b.Y < 0 || b.Y+b.H > WindowH60-14 {
		t.Fatalf("missing visible content action %q (minX=%v): %+v", name, minX, b)
	}
	tt.ClickAt(b.Center())
	tt.Frame()
	tt.Frame()
}

func TestSettingsGeneral60Search(t *testing.T) {
	for _, tc := range []struct{ query, result, action string }{
		{"所在城市", "启动与窗口", "设置城市"},
		{"备份", "配置备份与恢复", "执行导出备份"},
	} {
		t.Run(tc.query, func(t *testing.T) {
			a, tt := navigationTester60(t)
			a.openSettings(tabExtensions)
			tt.Frame()
			tt.Frame()
			if err := tt.Click("搜索功能与设置"); err != nil {
				t.Fatal(err)
			}
			tt.Type(tc.query)
			tt.Frame()
			tt.Frame()
			generalClick60(t, tt, tc.result)
			tt.Frame()
			if a.Page != PageSettings || a.SettingsTab != 4 || a.topSearchQuery20 != "" {
				t.Fatalf("wrong result page=%d tab=%d query=%q", a.Page, a.SettingsTab, a.topSearchQuery20)
			}
			n, ok := tt.AccessByRole(ui.RoleButton, tc.action)
			if !ok || n.Bounds.H <= 0 || n.Bounds.Y < couiDesktopTopH || n.Bounds.Y+n.Bounds.H > WindowH60-14 {
				t.Fatalf("search did not reveal %s, bounds=%v y=%v max=%v", tc.action, n.Bounds, a.Scroll[PageSettings].Y(), a.Scroll[PageSettings].MaxY())
			}
			recordUIFixFrame(t, "search-"+tc.query, tt)
			if a.settingsPanel.generalTarget != 0 {
				t.Fatal("search target was not consumed")
			}
			if tc.query != "备份" {
				return
			}
			scroll := &a.Scroll[PageSettings]
			atTarget := scroll.Y()
			tt.Scroll(ui.Point{X: 700, Y: 400}, 0, -atTarget/2)
			tt.Frame()
			y := scroll.Y()
			if y <= 0 || y >= atTarget {
				t.Fatalf("manual scroll did not move away from backup: %v -> %v", atTarget, y)
			}
			a.Refresh()
			tt.Frame()
			tt.Frame()
			generalClick60(t, tt, "功能中心")
			generalClick60(t, tt, "通用设置")
			if scroll.Y() != y || a.settingsPanel.generalTarget != 0 || !a.general60.backupOpen {
				t.Fatalf("backup search replayed on redraw or return: got %v, want %v", scroll.Y(), y)
			}
		})
	}
}

func TestSettingsGeneral60SupersededSearch(t *testing.T) {
	a, tt := navigationTester60(t)
	a.openBackupSettings60()
	if a.settingsPanel.generalTarget != generalBackup60 {
		t.Fatal("missing pending backup request")
	}
	a.openSettings(0)
	tt.Frame()
	tt.Frame()
	if a.settingsPanel.generalTarget != 0 {
		t.Fatal("appearance did not cancel pending backup request")
	}
	generalClick60(t, tt, "功能中心")
	generalClick60(t, tt, "通用设置")
	if a.SettingsTab != 4 || a.Scroll[PageSettings].Y() != 0 || a.settingsPanel.generalTarget != 0 {
		t.Fatal("ordinary entry replayed a superseded search")
	}
}

func TestSettingsGeneral60Navigation(t *testing.T) {
	a, tt := navigationTester60(t)
	click := func(name string) { t.Helper(); generalClick60(t, tt, name) }
	click("通用设置")
	if a.SettingsTab != 4 || tt.HasText("配置备份与恢复") || tt.HasText("查看用机时长") || tt.HasText("字体作用范围") {
		t.Fatal("unexpected initial settings groups")
	}
	recordUIFixFrame(t, "general", tt)
	scroll := &a.Scroll[PageSettings]
	scroll.ScrollTo(0, scroll.MaxY())
	tt.Frame()
	click("展开天气与日常")
	if !tt.HasText("查看用机时长") || !a.general60.dailyOpen {
		t.Fatal("daily group did not open")
	}
	click("展开备份与恢复")
	if !tt.HasText("配置备份与恢复") || !a.general60.backupOpen {
		t.Fatal("backup group did not open")
	}
	y := scroll.MaxY() / 2
	scroll.ScrollTo(0, y)
	tt.Frame()
	if y <= 0 || scroll.Y() != y {
		t.Fatal("failed to scroll to middle")
	}
	click("功能中心")
	click("通用设置")
	if !a.general60.dailyOpen || !a.general60.backupOpen || scroll.Y() != y {
		t.Fatalf("lost group or scroll on return: %+v %v want %v", a.general60, scroll.Y(), y)
	}
	scroll.ScrollTo(0, 0)
	tt.Frame()
	if _, ok := tt.AccessByRole(ui.RoleButton, "设置分类 效率工具"); ok {
		t.Fatal("shelf options must live on the shelf page only")
	}
	a.openSettings(tabShelfClipboardInbox)
	if a.Page != PageShelf60 || !a.shelfConfigOpen60 {
		t.Fatal("the old shelf settings route must open the shelf options")
	}
	tt.Frame()
	click("通用设置")
	click("设置分类 关于与更新")
	if a.SettingsTab != 3 {
		t.Fatal("about route")
	}
	for _, tc := range []struct {
		name string
		tab  uint8
	}{
		{"设置分类 音乐与歌词", 132}, {"设置分组 歌词与本地文件", 1}, {"设置分类 通知与提醒", 2}, {"设置分组 设备连接", 5}, {"设置分组 提醒音效", 6}, {"设置分组 按应用提醒", 7}, {"设置分类 计时与待办", 8}, {"设置分类 插件管理", 10},
	} {
		click(tc.name)
		if a.SettingsTab != tc.tab || scroll.Y() != 0 {
			t.Fatalf("%s -> %d y=%v", tc.name, a.SettingsTab, scroll.Y())
		}
	}
	if !tt.HasText("导入插件") || extensionFooterHeight != 67 {
		t.Fatal("extension footer missing")
	}
	scroll.ScrollTo(0, scroll.MaxY())
	tt.Frame()
	click("功能中心")
	click("通用设置")
	if a.SettingsTab != 4 || scroll.Y() != 0 {
		t.Fatalf("changed leaf retained offset %v", scroll.Y())
	}
	scroll.ScrollTo(0, scroll.MaxY())
	tt.Frame()
	click("收起备份与恢复")
	click("查看用机时长")
	if a.Page != PageFocus60 || !tt.HasText("今日用机时长") {
		t.Fatalf("overview route=%d", a.Page)
	}
	other, otherTT := navigationTester60(t)
	generalClick60(t, otherTT, "通用设置")
	if other.general60 != (generalSettingsState60{}) || other.Scroll[PageSettings].Y() != 0 {
		t.Fatal("new window inherited settings position")
	}
}

func TestSettingsGeneral60Aliases(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	count := 0
	for _, cat := range settingsCategories {
		count += len(cat.sections)
	}
	if count != 19 {
		t.Fatalf("public settings leaves=%d", count)
	}
	for _, tc := range []struct{ in, leaf, want uint8 }{{TabRoot, 4, 4}, {240, 128, 128}, {241, 132, 132}, {242, 2, 2}, {243, 8, 8}, {244, 4, 4}, {245, 3, 3}, {246, 9, 4}, {9, 9, 4}} {
		a.openSettings(tc.in)
		if settingLeaf(tc.in) != tc.leaf || a.SettingsTab != tc.want {
			t.Fatalf("legacy route %d -> %d, want %d", tc.in, a.SettingsTab, tc.want)
		}
	}
}

func TestSettingsGeneral60Save(t *testing.T) {
	a, tt := navigationTester60(t)
	a.Connected = true
	var calls int
	var key string
	var value any
	a.onCommand = func(name string, v any) {
		if name != "update" {
			t.Fatalf("unexpected command %q", name)
		}
		calls++
		p := v.(map[string]any)
		key = p["key"].(string)
		value = p["value"]
		if (p["syncReducedMotion"] == true) != (key == "Animation") {
			t.Fatalf("unexpected motion sync flag on %s", key)
		}
	}
	generalClick60(t, tt, "通用设置")
	check := func(label, k string, want any) {
		t.Helper()
		before := calls
		generalClickContent60(t, tt, a.desktopSideWidth20(), label)
		if calls != before+1 || key != k || value != want {
			t.Fatalf("%s dispatched %d %s=%v", label, calls-before, key, value)
		}
	}
	check("AutoStart", "AutoStart", true)
	check("StartupSignatureEnabled", "StartupSignatureEnabled", false)
	if tt.HasText("开机问候") {
		t.Fatal("StartupGreetingEnabled 开关已下线，不应继续展示在通用设置中")
	}
	check("专注与待办", "ControlCenterStartPage", "timers")
	generalClick60(t, tt, "设置分组 外观与主题")
	check("外观深色", "SettingsTheme", "Dark")
	if !a.Prefs.Dark {
		t.Fatal("theme preference not saved")
	}
	a.PrefsReadOnly = true
	before := calls
	generalClick60(t, tt, "外观浅色")
	if !a.Prefs.Dark || calls != before {
		t.Fatal("failed local save changed theme")
	}
	if a.SettingsTab != 0 || !tt.HasText("备份并覆盖") || !tt.HasText("重新加载") || tt.HasText("自定义图片背景") {
		t.Fatal("appearance recovery or wallpaper visibility")
	}
	a.PrefsReadOnly = false
	a.Refresh()
	tt.Frame()
	tt.Frame()
	check("增强颜色对比", "DynamicColorHighContrast", true)
	check("减少动态效果", "Animation", false)
	if !a.Prefs.ReducedMotion {
		t.Fatal("reduced motion preference lost")
	}
	// Older online updates could leave both flags true. One click must restore motion.
	a.settings()["Animation"] = true
	a.settings()["ReduceMotionEnabled"] = true
	a.Refresh()
	tt.Frame()
	tt.Frame()
	check("减少动态效果", "Animation", true)
	if a.Prefs.ReducedMotion {
		t.Fatal("motion did not recover from conflicting flags")
	}
	a.settings()["ReduceMotionEnabled"] = false
	a.settings()["ControlCenterDynamicColorEnabled"] = true
	a.settings()["ControlCenterColorSource"] = "Custom"
	a.Refresh()
	tt.Frame()
	tt.Frame()
	if !tt.HasText("取色来源") || !tt.HasText("马卡龙色彩") {
		t.Fatal("custom palette missing")
	}
	recordUIFixFrame(t, "appearance", tt)
}
