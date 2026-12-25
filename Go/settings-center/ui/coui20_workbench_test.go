package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestCOUI17AllUpgradedPagesRenderCleanly 回归覆盖全部 COUI 17 桌面重构页面：
// 概览、灵动岛工作台、专注与待办双栏、合并后的健康提醒（喝水+久坐）、AI 额度 41 来源+会话追踪、智能邮箱。
func TestCOUI17AllUpgradedPagesRenderCleanly(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.State["reminderPlugins"] = map[string]any{
		"hydration": map[string]any{"enabled": true, "minutes": float64(60), "goalMl": float64(2000), "servingMl": float64(250)},
		"sedentary": map[string]any{"enabled": true, "minutes": float64(45)},
	}
	a.State["hydrationToday"] = map[string]any{"drankMl": float64(500)}
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": true},
		"catalog": []any{
			map[string]any{"id": "claude", "name": "Claude Code", "mode": "local"},
			map[string]any{"id": "openai", "name": "OpenAI", "mode": "key"},
		},
		"readings": []any{},
	}
	a.State["aiSessions"] = map[string]any{
		"settings": map[string]any{"enabled": true, "claude": true, "codex": true, "gemini": true},
		"sessions": []any{},
	}

	pages := []struct {
		name     string
		render   func(c *ui.Context)
		wantText string
	}{
		{"island20", func(c *ui.Context) { a.island20Page(c, 16, 16, 940) }, "30 秒教程"},
		{"modulesHub", func(c *ui.Context) { a.modulesHubPage(c, 16, 16, 940) }, "灵动岛是基座"},
		{"settingsInline", func(c *ui.Context) { a.settingsInlinePage60(c, 16, 16, 940) }, "通用与窗口"},
		{"focus20", func(c *ui.Context) { a.focus20Page(c, 16, 16, 940) }, "待办清单"},
		{"health20", func(c *ui.Context) { a.health20Page(c, 16, 16, 940) }, "喝水提醒"},
		{"quota20", func(c *ui.Context) { a.quota20Page(c, 16, 16, 940) }, "AI 会话追踪"},
		{"calendar60", func(c *ui.Context) { a.calendar60Page(c, 16, 16, 940) }, "日历同步与灵动岛日程倒计时"},
		{"mail20", func(c *ui.Context) { a.mail20Page(c, 16, 16, 940) }, "智能邮箱助手"},
	}

	for _, tc := range pages {
		t.Run(tc.name, func(t *testing.T) {
			tt := ui.NewTester(tc.render, 980, 760)
			tt.Frame()
			if !tt.HasText(tc.wantText) {
				t.Fatalf("page %s missing expected text %q; got texts: %v", tc.name, tc.wantText, tt.Texts())
			}
		})
	}
}
