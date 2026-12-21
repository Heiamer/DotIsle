package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestImAggregatorCard7PlatformsAndWeChatCompliance(t *testing.T) {
	var sent []struct {
		name  string
		value any
	}

	RegisterFonts()
	app := newTestApp(t)
	app.Connected = true
	app.onCommand = func(name string, value any) {
		sent = append(sent, struct {
			name  string
			value any
		}{name: name, value: value})
	}
	app.State = map[string]any{
		"settings": map[string]any{
			"NotificationsEnabled": true,
		},
		"imMessages": map[string]any{
			"settings": map[string]any{
				"enabled":     true,
				"uiaReadBody": false,
				"wechat":      false,
				"qq":          true,
				"discord":     true,
				"telegram":    true,
				"dingtalk":    true,
				"feishu":      true,
				"wecom":       true,
			},
			"totalUnread": float64(5),
			"uiaStatus":   "uia_disabled",
			"uiaReason":   "UIA 正文读取已关闭",
			"conversations": []any{
				map[string]any{
					"id":           "feishu:研发群",
					"platform":     "feishu",
					"platformName": "飞书",
					"sender":       "研发群",
					"body":         "版本已发布",
					"bodySource":   "toast",
					"uiaStatus":    "uia_disabled",
					"unreadCount":  float64(2),
					"canFocus":     true,
				},
				map[string]any{
					"id":           "qq:李四",
					"platform":     "qq",
					"platformName": "QQ",
					"sender":       "李四",
					"body":         "",
					"bodySource":   "none",
					"uiaStatus":    "uia_timeout",
					"uiaReason":    "UIA 读取超时，已跳过正文读取",
					"unreadCount":  float64(1),
					"canFocus":     true,
				},
				map[string]any{"id": "discord:#dev", "platform": "discord", "platformName": "Discord", "sender": "#dev", "body": "PR OK", "unreadCount": float64(1), "canFocus": true},
				map[string]any{"id": "telegram:bob", "platform": "telegram", "platformName": "Telegram", "sender": "Bob", "body": "Ping", "unreadCount": float64(1), "canFocus": true},
				map[string]any{"id": "wecom:运维群", "platform": "wecom", "platformName": "企业微信", "sender": "运维群", "body": "监控恢复", "unreadCount": float64(1), "canFocus": true},
			},
		},
	}

	tester := ui.NewTester(func(c *ui.Context) {
		tokens := theme60(&app.Palette)
		app.imAggregatorCard60(c, &tokens, 24, 24, 680)
	}, 960, 1100)
	tester.Frame()

	// 1. 验证 7 大平台均已渲染（含企业微信）
	for _, lbl := range []string{"微信", "QQ", "Discord", "Telegram", "钉钉", "飞书", "企业微信"} {
		if !tester.HasText(lbl) {
			t.Fatalf("missing platform toggle button text: %s (got: %v)", lbl, tester.Texts())
		}
	}

	// 2. 合规验证：微信处于关闭状态时点击「IM平台 微信」，严禁直接发出 imConfigure{"wechat":true}
	if err := tester.Click("IM平台 微信"); err != nil {
		t.Fatalf("click IM平台 微信 failed: %v", err)
	}
	if len(sent) != 0 {
		t.Fatalf("clicking disabled WeChat must NOT bypass risk warning with direct imConfigure, got: %+v", sent)
	}

	// 3. 点击企业微信开关 -> 正常发出 imConfigure{"wecom": false}
	if err := tester.Click("IM平台 企业微信"); err != nil {
		t.Fatalf("click IM平台 企业微信 failed: %v", err)
	}
	if len(sent) != 1 || sent[0].name != "imConfigure" {
		t.Fatalf("expected imConfigure for wecom, got: %+v", sent)
	}
	if payload, ok := sent[0].value.(map[string]any); !ok || payload["wecom"] != false {
		t.Fatalf("expected wecom=false, got: %+v", sent[0].value)
	}

	// 4. 点击刷新、跳回原窗口、标记已读、全部标记已读
	for _, btn := range []string{"刷新 IM 聚合", "跳回原窗口 feishu:研发群", "标记已读 qq:李四", "全部标记已读"} {
		if err := tester.Click(btn); err != nil {
			t.Fatalf("click %q failed: %v", btn, err)
		}
	}

	wantNames := []string{"imConfigure", "imRefresh", "imFocus", "imDismiss", "imDismiss"}
	if len(sent) != len(wantNames) {
		t.Fatalf("command count mismatch: got %d (%+v), want %d", len(sent), sent, len(wantNames))
	}
	for i, want := range wantNames {
		if sent[i].name != want {
			t.Fatalf("command[%d] = %q, want %q", i, sent[i].name, want)
		}
	}
	if p, ok := sent[2].value.(map[string]any); !ok || p["id"] != "feishu:研发群" || p["platform"] != "feishu" {
		t.Fatalf("unexpected imFocus payload: %+v", sent[2].value)
	}
	if p, ok := sent[4].value.(map[string]any); !ok || p["all"] != true {
		t.Fatalf("unexpected imDismiss(all) payload: %+v", sent[4].value)
	}
}
