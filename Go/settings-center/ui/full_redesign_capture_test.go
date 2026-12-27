package ui

import (
	"image/png"
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestFullRedesignCaptures 在指定 DOTISLE_REDESIGN_CAPTURE_DIR 时导出全套 100% 重做后的深空精密控制中心所有核心页面截图。
func TestFullRedesignCaptures(t *testing.T) {
	outDir := os.Getenv("DOTISLE_REDESIGN_CAPTURE_DIR")
	if outDir == "" {
		t.Skip("redesign capture only runs when DOTISLE_REDESIGN_CAPTURE_DIR is set")
	}
	RegisterFonts()
	if err := os.MkdirAll(outDir, 0755); err != nil {
		t.Fatal(err)
	}

	makeFixtureApp := func(page int, dark bool) *App {
		a := newTestApp(t)
		a.Shell60 = true
		a.Connected = true
		a.Page = page
		a.Prefs.Dark = dark
		a.State["pendingPage"] = ""
		if dark {
			a.settings()["SettingsTheme"] = "Dark"
		} else {
			a.settings()["SettingsTheme"] = "Light"
		}
		a.State["today"] = "2026-12-27"
		a.State["now"] = "11:52"
		a.State["title"] = "Faint Dream"
		a.State["artist"] = "初音ミク / Bernis"
		a.State["source"] = "NetEase Cloud"
		a.State["lyric"] = "虹に向かって、ずっと、ずっと…"
		a.State["isPlaying"] = true
		a.State["position"] = float64(230)
		a.State["duration"] = float64(432)
		a.State["screenTime"] = map[string]any{"todayMs": float64(4*3600*1000 + 28*60*1000), "yesterdayMs": float64(3*3600*1000 + 58*60*1000)}
		a.State["weather"] = map[string]any{"city": "上海", "temperature": float64(16), "condition": "多云", "high": float64(18), "low": float64(9)}
		a.State["systemMetrics"] = map[string]any{"cpu": float64(36.7), "memory": float64(64.2)}
		a.State["timers"] = []any{map[string]any{
			"id": "t1", "mode": "pomodoro", "name": "重构控制中心 UI", "todoId": "td1",
			"focus": float64(1500), "rest": float64(300), "elapsedMs": float64(378000),
			"stageMs": float64(1500000), "remainingMs": float64(1122000), "running": true,
		}}
		a.State["todos"] = []any{
			map[string]any{"id": "td1", "title": "重做深空精密控制中心全部页面", "date": "2026-12-27", "time": "11:30", "completed": false},
			map[string]any{"id": "td2", "title": "验收灵动岛物理液态玻璃着色器", "date": "2026-12-27", "time": "12:00", "completed": false},
			map[string]any{"id": "td3", "title": "验证 Claude Code HTTP Hook 审批", "date": "2026-12-27", "time": "14:00", "completed": true},
			map[string]any{"id": "td4", "title": "打包发布便携 Debug 验证包", "date": "2026-12-27", "time": "16:30", "completed": false},
		}
		a.State["aiSessions"] = map[string]any{
			"settings": map[string]any{"enabled": true, "claude": true, "codex": true, "gemini": true},
			"sessions": []any{
				map[string]any{"id": "claude-1", "agentId": "claude", "displayName": "Claude Code", "project": "DotIsle", "status": "tool_use", "statusText": "tool_use", "currentTool": "编辑 renderer.cpp"},
				map[string]any{"id": "codex-1", "agentId": "codex", "displayName": "Codex CLI", "project": "island-core", "status": "thinking", "statusText": "thinking", "currentTool": "运行 cmake --build"},
			},
		}
		a.State["aiQuota"] = map[string]any{
			"settings": map[string]any{"enabled": true, "codexQuestions": true, "fiveHour": float64(20), "weekly": float64(10)},
			"readings": []any{
				map[string]any{"id": "codex", "provider": "codex", "name": "Codex", "plan": "Plus · 5h/每周窗口", "status": "已更新", "percentLeft": float64(70)},
				map[string]any{"id": "cursor", "provider": "cursor", "name": "Cursor", "plan": "Pro · 套餐总额度", "status": "已更新", "percentLeft": float64(54)},
				map[string]any{"id": "antigravity", "provider": "antigravity", "name": "Antigravity", "plan": "Gemini & Claude 组", "status": "已更新", "percentLeft": float64(88)},
			},
			"catalog": []any{
				map[string]any{"id": "claude", "name": "Claude Code", "mode": "local"},
				map[string]any{"id": "codex", "name": "Codex", "mode": "local"},
				map[string]any{"id": "antigravity", "name": "Antigravity", "mode": "local"},
				map[string]any{"id": "cursor", "name": "Cursor", "mode": "local"},
				map[string]any{"id": "gemini", "name": "Gemini CLI", "mode": "local"},
				map[string]any{"id": "openrouter", "name": "OpenRouter", "mode": "relay"},
				map[string]any{"id": "openai", "name": "OpenAI", "mode": "key"},
				map[string]any{"id": "deepseek", "name": "DeepSeek", "mode": "key"},
			},
		}
		a.State["reminderPlugins"] = map[string]any{
			"hydration": map[string]any{"enabled": true, "minutes": float64(60), "goalMl": float64(2000), "servingMl": float64(250)},
			"sedentary": map[string]any{"enabled": true, "minutes": float64(45)},
		}
		a.State["hydrationToday"] = map[string]any{"drankMl": float64(1250)}
		return a
	}

	pages := []struct {
		file  string
		page  int
		dark  bool
		setup func(*App)
	}{
		{"01-home-dark.png", PageHome, true, nil},
		{"02-overview-dark.png", PageOverview60, true, nil},
		{"03-island-dark.png", PageIsland60, true, nil},
		{"04-quota-dark.png", PageQuota60, true, nil},
		{"05-widgets-dark.png", PageWidgets, true, nil},
		{"06-focus-dark.png", PageFocus60, true, nil},
		{"07-modules-dark.png", PageModules60, true, nil},
		{"08-settings-dark.png", PageSettings, true, func(a *App) { a.SettingsTab = 4 }},
		{"09-health-dark.png", PageHydration60, true, nil},
	}

	for _, tc := range pages {
		t.Run(tc.file, func(t *testing.T) {
			a := makeFixtureApp(tc.page, tc.dark)
			if tc.setup != nil {
				tc.setup(a)
			}
			tt := ui.NewTester(a.View, WindowW60, WindowH60)
			tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
			tt.Frame()
			tt.Frame()
			img := tt.Image()
			f, err := os.Create(filepath.Join(outDir, tc.file))
			if err != nil {
				t.Fatal(err)
			}
			defer f.Close()
			if err := png.Encode(f, img); err != nil {
				t.Fatal(err)
			}
		})
	}
}
