package ui

import (
	"testing"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestToggleSecondaryDisplaySymmetricDeviceRemoval(t *testing.T) {
	// 配置文件中存的是 device 名，通过 id+device 对称移除后必须彻底清空
	cfg := prefs.MultiMonitorSettings{
		Enabled:         true,
		RoutingMode:     "Mirror",
		EnabledDisplays: []string{`\\.\DISPLAY2`},
	}
	after := toggleSecondaryDisplay(cfg, "MONITOR_ID_2", `\\.\DISPLAY2`)
	if len(after.EnabledDisplays) != 0 {
		t.Fatalf("expected symmetric removal of device-keyed display, got: %v", after.EnabledDisplays)
	}
	// 再次切换应正常重新添加 id
	reAdded := toggleSecondaryDisplay(after, "MONITOR_ID_2", `\\.\DISPLAY2`)
	if len(reAdded.EnabledDisplays) != 1 || reAdded.EnabledDisplays[0] != "MONITOR_ID_2" {
		t.Fatalf("expected re-added display id, got: %v", reAdded.EnabledDisplays)
	}
}

func TestCOUI17MultiMonitorAndPluginCardsReachable(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["displays"] = []any{
		map[string]any{"id": "MON1", "device": `\\.\DISPLAY1`, "label": "显示器 1 · 主屏 (2560×1440)", "primary": true},
		map[string]any{"id": "MON2", "device": `\\.\DISPLAY2`, "label": "显示器 2 (1920×1080)", "primary": false},
	}
	a.State["pluginCards"] = map[string]any{
		"enabled":           true,
		"directory":         `C:\DotIsle\Data\PluginCards`,
		"discoveredPlugins": float64(2),
		"validPlugins":      float64(1),
		"rejectedPlugins":   float64(1),
		"cards": []any{
			map[string]any{
				"pluginId":   "demo-clock",
				"pluginName": "世界时钟",
				"version":    "1.0.0",
				"title":      "东京时间",
				"value":      "18:30",
				"detail":     "UTC+9",
			},
		},
		"diagnostics": []any{
			map[string]any{"pluginId": "bad-plugin", "code": "UNSUPPORTED_SCHEMA", "message": "schemaVersion != 1"},
		},
	}

	var gotCmd string
	a.onCommand = func(name string, _ any) {
		gotCmd = name
	}

	// 1. 验证 COUI 17 island20Page 切换到「多屏与交互」分段后真实渲染多显示器卡片与副屏列表
	a.islandBaseTab = 2
	ttIsland := ui.NewTester(func(c *ui.Context) {
		a.island20Page(c, 16, 16, 940)
	}, 980, 1400)
	ttIsland.Frame()
	for _, want := range []string{"多显示器与副屏灵动岛", "副屏灵动岛", "显示器 2 (1920×1080)"} {
		if !ttIsland.HasText(want) {
			t.Fatalf("island20Page missing multi-monitor text %q; got %v", want, ttIsland.Texts())
		}
	}

	// 2. 验证系统设置扩展管理页在无旧版插件时依然无条件渲染轻量插件卡片，并支持点击「重新扫描插件卡片」
	ttExt := ui.NewTester(func(c *ui.Context) {
		tkn := theme60(&a.Palette)
		a.extensionPluginRows(c, &tkn, 16, 16, 860)
	}, 920, 720)
	ttExt.Frame()
	for _, want := range []string{"轻量插件卡片（沙箱 JSON 协议）", "东京时间（demo-clock）", "[UNSUPPORTED_SCHEMA] bad-plugin: schemaVersion != 1"} {
		if !ttExt.HasText(want) {
			t.Fatalf("extensionPluginRows missing plugin cards text %q; got %v", want, ttExt.Texts())
		}
	}
	if err := ttExt.Click("重新扫描插件卡片"); err != nil {
		t.Fatalf("failed to click 重新扫描插件卡片: %v", err)
	}
	if gotCmd != "pluginCardsRefresh" {
		t.Fatalf("expected pluginCardsRefresh command, got %q", gotCmd)
	}
}
