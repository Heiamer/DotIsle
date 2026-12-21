package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestImAggregatorCardTogglesAndFocusCommands(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.Page = PageNotifications
	a.State["imMessages"] = map[string]any{
		"totalUnread": float64(2),
		"uiaStatus":   "uia_disabled",
		"uiaReason":   "UIA 正文读取已关闭",
		"settings": map[string]any{
			"enabled":     true,
			"uiaReadBody": false,
			"wechat":      true,
			"qq":          true,
			"discord":     true,
			"telegram":    true,
			"dingtalk":    true,
			"feishu":      true,
		},
		"conversations": []any{
			map[string]any{
				"id":           "wechat:张三",
				"platform":     "wechat",
				"platformName": "微信",
				"sender":       "张三",
				"body":         "",
				"bodySource":   "none",
				"uiaStatus":    "uia_disabled",
				"uiaReason":    "UIA 正文读取已关闭",
				"unreadCount":  float64(2),
				"canFocus":     true,
			},
		},
	}

	type cmdCall struct {
		name  string
		value any
	}
	var calls []cmdCall
	a.onCommand = func(name string, value any) {
		calls = append(calls, cmdCall{name: name, value: value})
	}

	visual := ui.NewTester(func(c *ui.Context) {
		t60 := theme60(&a.Palette)
		a.imAggregatorCard60(c, &t60, 20, 20, 760)
	}, 820, 420)
	visual.Frame()

	// 验证诚实降级展示（未读取到正文，绝不伪造正文）
	if !visual.HasText("微信 · 张三（2 条未读）") {
		t.Fatal("missing aggregated WeChat conversation title")
	}
	if !visual.HasText("未读取到正文（UIA 正文读取已关闭）") {
		t.Fatal("missing honest degraded empty-body indicator")
	}

	// 1. 点击 UIA 正文读取开关 -> imConfigure {uiaReadBody: true}
	if err := visual.Click("UIA 实时正文读取开关"); err != nil {
		t.Fatalf("click UIA toggle failed: %v", err)
	}
	// 2. 点击分平台按钮（QQ / Discord / Telegram / 钉钉 / 飞书 / 微信）
	for _, plat := range imAggregatorPlatforms {
		if err := visual.Click("IM平台 " + plat.Label); err != nil {
			t.Fatalf("click platform %s failed: %v", plat.Label, err)
		}
	}
	// 3. 点击跳回原窗口 -> imFocus
	if err := visual.Click("跳回原窗口 wechat:张三"); err != nil {
		t.Fatalf("click focus button failed: %v", err)
	}
	// 4. 点击标记已读 -> imDismiss
	if err := visual.Click("标记已读 wechat:张三"); err != nil {
		t.Fatalf("click dismiss button failed: %v", err)
	}
	// 5. 点击总开关 -> imConfigure {enabled: false}
	if err := visual.Click("IM 消息聚合总开关"); err != nil {
		t.Fatalf("click master toggle failed: %v", err)
	}
	// 6. 点击刷新 -> imRefresh
	if err := visual.Click("刷新 IM 聚合"); err != nil {
		t.Fatalf("click refresh failed: %v", err)
	}

	if len(calls) != 11 {
		t.Fatalf("expected 11 command calls, got %d: %+v", len(calls), calls)
	}
	if calls[0].name != "imConfigure" || calls[0].value.(map[string]any)["uiaReadBody"] != true {
		t.Fatalf("unexpected UIA toggle command: %+v", calls[0])
	}
	for i, plat := range imAggregatorPlatforms {
		c := calls[1+i]
		if c.name != "imConfigure" || c.value.(map[string]any)[plat.Key] != false {
			t.Fatalf("unexpected platform toggle %s: %+v", plat.Key, c)
		}
	}
	if calls[7].name != "imFocus" || calls[7].value.(map[string]any)["id"] != "wechat:张三" {
		t.Fatalf("unexpected focus command: %+v", calls[7])
	}
	if calls[8].name != "imDismiss" || calls[8].value.(map[string]any)["id"] != "wechat:张三" {
		t.Fatalf("unexpected dismiss command: %+v", calls[8])
	}
	if calls[9].name != "imConfigure" || calls[9].value.(map[string]any)["enabled"] != false {
		t.Fatalf("unexpected master toggle command: %+v", calls[9])
	}
	if calls[10].name != "imRefresh" {
		t.Fatalf("unexpected refresh command: %+v", calls[10])
	}
}
