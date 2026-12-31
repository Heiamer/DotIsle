package ui

import (
	"github.com/egoist/mygo/ui"
	"testing"
)

func uniqueHubButton(t *testing.T, tt *ui.Tester, name string) ui.AccessInfo {
	t.Helper()
	var found ui.AccessInfo
	count := 0
	for _, n := range tt.AccessAll() {
		if n.Role == ui.RoleButton && n.Name == name {
			found = n
			count++
		}
	}
	if count != 1 || found.Offscreen || found.Bounds.W <= 0 || found.Bounds.H <= 0 {
		t.Fatalf("%q: expected one visible button, got %d, bounds=%+v offscreen=%v", name, count, found.Bounds, found.Offscreen)
	}
	return found
}
func clickUniqueHubButton(t *testing.T, tt *ui.Tester, name string) {
	t.Helper()
	n := uniqueHubButton(t, tt, name)
	if n.Disabled {
		t.Fatalf("%q disabled", name)
	}
	tt.ClickAt(n.Bounds.Center())
	tt.Frame()
}
func clickHubAction(t *testing.T, tt *ui.Tester, filter, action string) {
	t.Helper()
	clickUniqueHubButton(t, tt, "功能中心")
	clickUniqueHubButton(t, tt, filter)
	clickUniqueHubButton(t, tt, action)
}

func TestHubReminderRoutes(t *testing.T) {
	for _, tc := range []struct {
		name       string
		water, sit bool
	}{{"neither", false, false}, {"water", true, false}, {"sit", false, true}, {"both", true, true}} {
		for _, target := range []struct {
			id, name string
			page     int
			enabled  bool
		}{{"hydration", "喝水提醒", PageHydration60, tc.water}, {"sedentary", "久坐提醒", PageSedentary60, tc.sit}} {
			t.Run(tc.name+"/"+target.id, func(t *testing.T) {
				a, tt := navigationTester60(t)
				reminders := map[string]any{"hydration": map[string]any{"enabled": tc.water}, "sedentary": map[string]any{"enabled": tc.sit}}
				packet := map[string]any{"settings": map[string]any{"MailExtensionEnabled": false}, "reminderPlugins": reminders}
				a.ApplyPacket(packet, true, "")
				tt.Frame()
				calls := 0
				a.onCommand = func(cmd string, v any) {
					calls++
					payload := v.(map[string]any)
					if cmd != "extensionSetEnabled" || payload["id"] != target.id || payload["enabled"] != true {
						t.Fatalf("unexpected %s %v", cmd, v)
					}
				}
				if !target.enabled {
					if !tc.water && !tc.sit {
						a.navigate(target.page)
						if a.Page != PageIsland60 {
							t.Fatal("disabled reminder opened when both reminders are off")
						}
					} else {
						a.navigate(target.page)
						if a.Page != target.page {
							t.Fatalf("combined health page should remain reachable when another reminder is enabled, got page=%d", a.Page)
						}
						a.navigate(PageIsland60)
					}
					tt.Frame()
					clickHubAction(t, tt, "筛选 健康与生态", "启用"+target.name)
					if calls != 1 || a.Page != PageModules60 || a.hubModuleEnabled(target.id) {
						t.Fatalf("did not wait for reply, page=%d calls=%d", a.Page, calls)
					}
					reminders[target.id] = map[string]any{"enabled": true}
					a.ApplyPacket(packet, true, "")
					tt.Frame()
				} else {
					clickUniqueHubButton(t, tt, "功能中心")
					clickUniqueHubButton(t, tt, "筛选 健康与生态")
				}
				before := calls
				clickUniqueHubButton(t, tt, "配置"+target.name)
				if a.Page != target.page || calls != before {
					t.Fatalf("configuration went to %d, want %d without mutation", a.Page, target.page)
				}
				a.ApplyPacket(packet, true, "")
				if a.Page != target.page {
					t.Fatal("refresh lost active reminder")
				}
				reminders[target.id] = map[string]any{"enabled": false}
				a.ApplyPacket(packet, true, "")
				otherID := "hydration"
				if target.id == otherID {
					otherID = "sedentary"
				}
				otherEnabled := reminders[otherID].(map[string]any)["enabled"] == true
				expectedPage := PageIsland60
				if otherEnabled {
					expectedPage = target.page
				}
				if a.Page != expectedPage {
					t.Fatalf("关闭一项后健康页状态错误: page=%d want=%d otherEnabled=%v", a.Page, expectedPage, otherEnabled)
				}
			})
		}
	}
}

func TestHubAvailability(t *testing.T) {
	a, tt := navigationTester60(t)
	a.State["reminderPlugins"] = map[string]any{"hydration": map[string]any{"enabled": true}, "sedentary": map[string]any{"enabled": false}}
	clickUniqueHubButton(t, tt, "功能中心")
	recordUIFixFrame(t, "hub-offline", tt)
	clickUniqueHubButton(t, tt, "筛选 健康与生态")
	a.onCommand = func(cmd string, v any) { t.Fatalf("blocked control sent %s %v", cmd, v) }
	for _, online := range []bool{false, true} {
		a.Connected = online
		if online {
			a.extensionPending = map[string]bool{"hydration": true, "sedentary": true}
		}
		a.Refresh()
		tt.Frame()
		tt.Frame()
		if online && !tt.HasText("处理中") || !online && !tt.HasText("未连接") {
			t.Fatalf("missing state, online=%v %v", online, tt.Texts())
		}
		for _, label := range []string{"喝水提醒", "久坐提醒", "配置喝水提醒", "启用久坐提醒"} {
			n := uniqueHubButton(t, tt, label)
			if !n.Disabled {
				t.Fatalf("%q should be disabled online=%v", label, online)
			}
			tt.ClickAt(n.Bounds.Center())
			tt.Frame()
			if a.Page != PageModules60 {
				t.Fatal("blocked action navigated")
			}
		}
	}
	a.Connected = false
	a.Refresh()
	tt.Frame()
	clickUniqueHubButton(t, tt, "配置第三方插件与 API")
	if a.Page != PageSettings || a.SettingsTab != tabExtensions || !uniqueHubButton(t, tt, "导入插件").Disabled {
		t.Fatal("offline list or import guard missing")
	}
}

func TestHubConnectedCards(t *testing.T) {
	a, tt := navigationTester60(t)
	a.Connected = true
	quota := map[string]any{"settings": map[string]any{"enabled": true}}
	cal := map[string]any{"settings": map[string]any{"enabled": true}}
	a.State["aiQuota"] = quota
	a.State["calendarSync"] = cal
	clickUniqueHubButton(t, tt, "功能中心")
	clickUniqueHubButton(t, tt, "筛选 连接与智能")
	for _, label := range []string{"进入配置，添加你的第一个邮箱账户。", "进入配置，导入 .ics 文件或订阅日历。", "进入配置，选择额度来源并完成授权。"} {
		if !tt.HasText(label) {
			t.Fatalf("missing setup guidance %q", label)
		}
	}
	recordUIFixFrame(t, "hub-setup", tt)
	quota["readings"] = []any{map[string]any{"status": "授权过期"}}
	cal["sources"] = []any{map[string]any{"id": "work"}}
	cal["statuses"] = []any{map[string]any{"id": "work", "error": "offline"}}
	a.mail.unreadable = true
	a.Refresh()
	tt.Frame()
	for _, label := range []string{"来源异常", "同步异常", "读取失败"} {
		if !tt.HasText(label) {
			t.Fatalf("missing error %q", label)
		}
	}
	var calls int
	a.onCommand = func(name string, v any) {
		calls++
		p := v.(map[string]any)
		if name != "extensionSetEnabled" || p["id"] != "calendar" || p["enabled"] != false {
			t.Fatalf("wrong toggle %s %v", name, p)
		}
	}
	clickUniqueHubButton(t, tt, "日历同步")
	if calls != 1 || !a.extensionEnabled(PageCalendar60) {
		t.Fatal("calendar must wait for reply")
	}
}

func TestHubDeviceAndSettings(t *testing.T) {
	a, tt := navigationTester60(t)
	a.Connected = true
	a.settings()["DeviceRemindersEnabled"] = false
	calls := 0
	a.onCommand = func(cmd string, v any) {
		calls++
		p := v.(map[string]any)
		if cmd != "update" || p["key"] != "DeviceRemindersEnabled" || p["value"] != true {
			t.Fatalf("wrong device update %s %v", cmd, p)
		}
	}
	clickHubAction(t, tt, "筛选 影音与系统", "启用蓝牙外设提醒")
	if calls != 1 || a.Page != PageModules60 {
		t.Fatal("device toggle opened settings before confirmation")
	}
	a.settings()["DeviceRemindersEnabled"] = true
	a.Refresh()
	tt.Frame()
	clickUniqueHubButton(t, tt, "配置蓝牙外设提醒")
	if calls != 1 || a.Page != PageSettings || a.SettingsTab != 5 {
		t.Fatalf("device destination=%d/%d", a.Page, a.SettingsTab)
	}
}

func TestHubPluginListActions(t *testing.T) {
	a, tt := navigationTester60(t)
	a.Connected = true
	a.State["plugins"] = []any{map[string]any{"name": "示例", "id": "example", "enabled": true, "error": "清单错误"}}
	var calls []string
	a.onCommand = func(name string, v any) {
		p := v.(map[string]any)
		if p["id"] != "example" || (name == "pluginEnable" && p["enabled"] != false) {
			t.Fatalf("unexpected plugin command %s %v", name, p)
		}
		calls = append(calls, name)
	}
	clickHubAction(t, tt, "筛选 健康与生态", "配置第三方插件与 API")
	tt.Frame()
	if !tt.HasText("已导入插件") || !tt.HasText("检查插件文件后重试") {
		t.Fatal("missing plugin diagnostics")
	}
	before := uniqueHubButton(t, tt, "导入插件").Bounds
	clickUniqueHubButton(t, tt, "示例 · 已启用")
	clickUniqueHubButton(t, tt, "移除插件 示例")
	if len(calls) != 2 || calls[0] != "pluginEnable" || calls[1] != "pluginRemove" {
		t.Fatalf("unexpected plugin actions %v", calls)
	}
	a.pluginImporting = true
	a.Refresh()
	tt.Frame()
	for _, name := range []string{"正在导入", "示例 · 已启用", "移除插件 示例"} {
		n := uniqueHubButton(t, tt, name)
		if !n.Disabled {
			t.Fatalf("%q enabled while importing", name)
		}
		tt.ClickAt(n.Bounds.Center())
		tt.Frame()
	}
	if len(calls) != 2 || before != uniqueHubButton(t, tt, "正在导入").Bounds {
		t.Fatal("busy footer moved or sent a command")
	}
	a.pluginImporting = false
	a.Refresh()
	tt.Frame()
	a.navigate(PagePlugins)
	if a.Page != PageSettings || a.SettingsTab != tabExtensions {
		t.Fatal("plugins must have a single page")
	}
}

func TestHubNarrow(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.navigate(PageModules60)
	a.State["reminderPlugins"] = map[string]any{"hydration": map[string]any{"enabled": false}, "sedentary": map[string]any{"enabled": true}}
	tt := ui.NewTester(a.View, 680, 680)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1, HighContrast: true})
	tt.Frame()
	tt.Frame()
	clickUniqueHubButton(t, tt, "筛选 健康与生态")
	tt.Frame()
	recordUIFixFrame(t, "hub-narrow", tt)
	water := uniqueHubButton(t, tt, "启用喝水提醒").Bounds
	sit := uniqueHubButton(t, tt, "配置久坐提醒").Bounds
	if water.Y+water.H > sit.Y || sit.X+sit.W > 680 {
		t.Fatalf("bad single column actions %+v %+v", water, sit)
	}
	clickUniqueHubButton(t, tt, "配置久坐提醒")
	tt.Frame()
	if a.Page != PageSedentary60 {
		t.Fatal("wrong narrow route")
	}
	recordUIFixFrame(t, "sit-narrow-landing", tt)
}
