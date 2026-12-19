package ui

import (
	"slices"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestShell60SemanticRolesAndCaptions(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.Page = PageIsland60
	tt := ui.NewTester(a.View, 1180, 1400)
	tt.Frame()

	// Caption buttons expose localized zh-CN accessible names, not raw English.
	for _, want := range []string{"最小化", "关闭"} {
		info, ok := tt.Access(want)
		if !ok {
			t.Fatalf("missing localized caption button %q", want)
		}
		if info.Role != ui.RoleButton {
			t.Fatalf("caption button %q role = %v, want RoleButton", want, info.Role)
		}
	}
	for _, raw := range []string{"minimize", "maximize", "close"} {
		if _, ok := tt.Access(raw); ok {
			t.Fatalf("raw English caption label %q must not be exposed", raw)
		}
	}

	// Sidebar navigation uses RoleNavigation landmark and RoleTab with CurrentPage on active item.
	if _, ok := tt.AccessByRole(ui.RoleNavigation, "侧边导航"); !ok {
		t.Fatal("missing RoleNavigation container for Shell 6.0 sidebar")
	}
	activeTab, ok := tt.AccessByRole(ui.RoleTab, "灵动岛")
	if !ok {
		t.Fatal("missing RoleTab for active page 灵动岛")
	}
	if activeTab.Current != ui.CurrentPage || !activeTab.Selected {
		t.Fatalf("active tab 灵动岛 state = (current=%v, selected=%v), want (CurrentPage, true)", activeTab.Current, activeTab.Selected)
	}
	inactiveTab, ok := tt.AccessByRole(ui.RoleTab, "概览")
	if !ok {
		t.Fatal("missing RoleTab for inactive page 概览")
	}
	if inactiveTab.Current != ui.CurrentNone || inactiveTab.Selected {
		t.Fatalf("inactive tab 概览 state = (current=%v, selected=%v), want (CurrentNone, false)", inactiveTab.Current, inactiveTab.Selected)
	}

	// segmented60 exposes RoleRadioGroup and RoleRadio options with Checked == (i == selected).
	if _, ok := tt.AccessByRole(ui.RoleRadioGroup, ""); !ok {
		t.Fatal("missing RoleRadioGroup for segmented60")
	}
	segLabels := []string{"收起", "双活", "展开"}
	for i, name := range segLabels {
		radio, ok := tt.AccessByRole(ui.RoleRadio, name)
		if !ok {
			t.Fatalf("missing RoleRadio option %q", name)
		}
		if want := i == a.islandPreview60; radio.Checked != want {
			t.Fatalf("segmented60 radio %q checked = %v, want %v", name, radio.Checked, want)
		}
	}
	if err := tt.Click("展开"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if radio, ok := tt.AccessByRole(ui.RoleRadio, "展开"); !ok || !radio.Checked {
		t.Fatalf("segmented60 radio 展开 after click = (%+v, %v), want Checked=true", radio, ok)
	}
	if radio, ok := tt.AccessByRole(ui.RoleRadio, "收起"); !ok || radio.Checked {
		t.Fatalf("segmented60 radio 收起 after click = (%+v, %v), want Checked=false", radio, ok)
	}

	// Shell 6.0 switches expose RoleSwitch, Checked == on, and unique non-generic names.
	before, ok := tt.AccessByRole(ui.RoleSwitch, "全屏应用自动隐藏")
	if !ok {
		t.Fatal("missing RoleSwitch for 全屏应用自动隐藏")
	}
	wantChecked := a.readIslandNative60().hideFullscreen
	if before.Checked != wantChecked {
		t.Fatalf("全屏应用自动隐藏 checked = %v, want %v", before.Checked, wantChecked)
	}
	if err := tt.Click("全屏应用自动隐藏"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	after, ok := tt.AccessByRole(ui.RoleSwitch, "全屏应用自动隐藏")
	if !ok || after.Checked != !wantChecked {
		t.Fatalf("全屏应用自动隐藏 after click = (%+v, %v), want Checked=%v", after, ok, !wantChecked)
	}

	// Verify zero generic "开关" labels across Shell 6.0 pages.
	for _, page := range []int{PageOverview60, PageIsland60, PageQuota60, PageMail60, PageHydration60, PageSedentary60} {
		a.Page = page
		tt.Frame()
		seen := map[string]bool{}
		for _, node := range tt.AccessAll() {
			if node.Role != ui.RoleSwitch {
				continue
			}
			if node.Name == "" || node.Name == "开关" {
				t.Fatalf("page %d exposed generic/empty switch label %q", page, node.Name)
			}
			if seen[node.Name] {
				t.Fatalf("page %d exposed duplicate switch label %q", page, node.Name)
			}
			seen[node.Name] = true
		}
	}
}

func TestKitControlsAndSidebarAccessibility(t *testing.T) {
	p := BuildPalette(&newTestApp(t).Prefs, map[string]any{}, map[string]any{})
	swOn := false
	chipSel := false
	tt := ui.NewTester(func(c *ui.Context) {
		Switch(c, &p, "测试开关", 20, 20, swOn, func() { swOn = !swOn })
		Chip(c, &p, "测试选项", 20, 70, 120, 36, "测试选项", chipSel, func() { chipSel = !chipSel })
	}, 320, 160)
	tt.Frame()

	sw, ok := tt.AccessByRole(ui.RoleSwitch, "测试开关")
	if !ok || sw.Checked {
		t.Fatalf("initial Kit Switch = (%+v, %v), want RoleSwitch Checked=false", sw, ok)
	}
	if err := tt.Click("测试开关"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	sw, ok = tt.AccessByRole(ui.RoleSwitch, "测试开关")
	if !ok || !sw.Checked {
		t.Fatalf("toggled Kit Switch = (%+v, %v), want RoleSwitch Checked=true", sw, ok)
	}

	ch, ok := tt.AccessByRole(ui.RoleToggleButton, "测试选项")
	if !ok || ch.Checked {
		t.Fatalf("initial Kit Chip = (%+v, %v), want RoleToggleButton Checked=false", ch, ok)
	}
	if err := tt.Click("测试选项"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	ch, ok = tt.AccessByRole(ui.RoleToggleButton, "测试选项")
	if !ok || !ch.Checked {
		t.Fatalf("toggled Kit Chip = (%+v, %v), want RoleToggleButton Checked=true", ch, ok)
	}

	// Drawer navigation (sidebar.go) exposes RoleNavigation + RoleTab + CurrentPage.
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.Page = PageNotifications
	a.ToggleNavigation()
	drawer := ui.NewTester(a.View, 1200, 800)
	drawer.Frame()
	if _, ok := drawer.AccessByRole(ui.RoleNavigation, "页面导航"); !ok {
		t.Fatal("missing RoleNavigation container in drawer sidebar")
	}
	activeNav, ok := drawer.AccessByRole(ui.RoleTab, "切换到通知")
	if !ok || activeNav.Current != ui.CurrentPage || !activeNav.Selected {
		t.Fatalf("drawer active tab 切换到通知 = (%+v, %v), want CurrentPage + Selected", activeNav, ok)
	}
	otherNav, ok := drawer.AccessByRole(ui.RoleTab, "切换到概览")
	if !ok || otherNav.Current != ui.CurrentNone || otherNav.Selected {
		t.Fatalf("drawer inactive tab 切换到概览 = (%+v, %v), want CurrentNone + unselected", otherNav, ok)
	}
}

func TestValidationErrorsEmitRoleAlertWithoutMovingFocus(t *testing.T) {
	t.Run("quickReminderDialog", func(t *testing.T) {
		saved := dialogUI
		t.Cleanup(func() { dialogUI = saved })

		a := newTestApp(t)
		a.State["pendingPage"] = ""
		a.openQuickReminder()
		tt := ui.NewTester(a.View, 960, 720)
		tt.Frame()
		tt.UseScreenReader()

		if err := tt.Click("例如：20分钟后取快递"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
		field, ok := tt.Access("例如：20分钟后取快递")
		if !ok || !field.Focused {
			t.Fatalf("quick reminder input should be focused before error: %+v (%v)", field, ok)
		}

		const errMsg = "无法解析提醒时间"
		dialogUI.quickErr = errMsg
		tt.Frame()

		if _, ok := tt.AccessByRole(ui.RoleAlert, errMsg); !ok {
			t.Fatalf("missing RoleAlert node for quickReminderDialog error %q", errMsg)
		}
		if alerts := tt.Alerts(); !slices.Contains(alerts, errMsg) {
			t.Fatalf("quickReminderDialog alerts = %q, want %q", alerts, errMsg)
		}
		if field, ok := tt.Access("例如：20分钟后取快递"); !ok || !field.Focused {
			t.Fatalf("quickReminderDialog error stole focus from input: %+v (%v)", field, ok)
		}
	})

	t.Run("ruleDialog", func(t *testing.T) {
		saved := dialogUI
		t.Cleanup(func() { dialogUI = saved })

		a := newTestApp(t)
		a.State["pendingPage"] = ""
		a.openRuleDialog("")
		tt := ui.NewTester(a.View, 960, 760)
		tt.Frame()
		tt.UseScreenReader()

		// Verify trigger Chip uses RoleCheckBox with Checked == ruleDaily.
		trigger, ok := tt.AccessByRole(ui.RoleCheckBox, "按前台累计时长触发")
		if !ok || trigger.Checked {
			t.Fatalf("ruleDialog trigger checkbox = (%+v, %v), want RoleCheckBox Checked=false", trigger, ok)
		}
		if err := tt.Click("按前台累计时长触发"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
		trigger, ok = tt.AccessByRole(ui.RoleCheckBox, "按前台累计时长触发")
		if !ok || !trigger.Checked {
			t.Fatalf("ruleDialog trigger checkbox after click = (%+v, %v), want Checked=true", trigger, ok)
		}

		if err := tt.Click("规则名称"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
		const errMsg = "请填写规则名称"
		dialogUI.ruleErr = errMsg
		tt.Frame()

		if _, ok := tt.AccessByRole(ui.RoleAlert, errMsg); !ok {
			t.Fatalf("missing RoleAlert node for ruleDialog error %q", errMsg)
		}
		if alerts := tt.Alerts(); !slices.Contains(alerts, errMsg) {
			t.Fatalf("ruleDialog alerts = %q, want %q", alerts, errMsg)
		}
		if field, ok := tt.Access("规则名称"); !ok || !field.Focused {
			t.Fatalf("ruleDialog error stole focus from input: %+v (%v)", field, ok)
		}
	})

	t.Run("colorPickerView", func(t *testing.T) {
		a := newTestApp(t)
		a.State["pendingPage"] = ""
		a.openPicker("IslandDynamicSeedColor", "主题色", 0xA9E6CD, 0xA9E6CD)
		tt := ui.NewTester(a.View, 960, 760)
		tt.Frame()
		tt.UseScreenReader()

		if err := tt.Click("HEX 色值"); err != nil {
			t.Fatal(err)
		}
		tt.Frame()
		a.picker.hex = "#ZZZ"
		tt.Frame()
		tt.Key(0, ui.KeyEnter)
		tt.Frame()

		const wantErr = "请输入 6 位 HEX 色值"
		if _, ok := tt.AccessByRole(ui.RoleAlert, wantErr); !ok {
			t.Fatalf("missing RoleAlert node for colorPickerView error %q", wantErr)
		}
		if alerts := tt.Alerts(); !slices.Contains(alerts, wantErr) {
			t.Fatalf("colorPickerView alerts = %q, want %q", alerts, wantErr)
		}
		if field, ok := tt.Access("HEX 色值"); !ok || !field.Focused {
			t.Fatalf("colorPickerView error stole focus from HEX input: %+v (%v)", field, ok)
		}
	})
}
