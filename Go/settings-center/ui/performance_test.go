package ui

import (
	"fmt"
	"os"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// Runs only on request. The fixture measures history/todo load, not empty cards.
func TestInteractionProfile(t *testing.T) {
	if os.Getenv("DOTISLE_PROFILE_UI") == "" {
		t.Skip("explicit profiling only")
	}
	RegisterFonts()
	for _, page := range []int{PageHome, PageTodos, PageNotifications, PageSettings, PageFocus60, PageQuota60} {
		a := newTestApp(t)
		a.Page = page
		a.packetAt = time.Now()
		a.State["pendingPage"] = ""
		a.State["today"] = "2026-11-15"
		a.State["now"] = "09:00"
		if page == PageFocus60 || page == PageQuota60 {
			a.Shell60 = true
		}
		todos, history := []any{}, []any{}
		for i := 0; i < 100; i++ {
			todos = append(todos, map[string]any{
				"id":        fmt.Sprint(i),
				"title":     fmt.Sprintf("测试待办 %d", i),
				"date":      "2026-11-15",
				"time":      fmt.Sprintf("%02d:%02d", 8+(i%12), (i*7)%60),
				"completed": i%4 == 0,
			})
		}
		for i := 0; i < 500; i++ {
			history = append(history, map[string]any{"id": fmt.Sprint(i), "title": "测试通知", "body": "用于重现列表滚动负载", "appName": "点屿", "kind": "notice", "date": "2026-11-15", "clock": "09:00"})
		}
		catalog := []any{
			map[string]any{"id": "antigravity", "name": "Antigravity", "mode": "local"},
			map[string]any{"id": "codex", "name": "Codex", "mode": "local"},
			map[string]any{"id": "claude", "name": "Claude", "mode": "local"},
			map[string]any{"id": "cursor", "name": "Cursor", "mode": "local"},
			map[string]any{"id": "newapi", "name": "New API", "mode": "relay"},
			map[string]any{"id": "openrouter", "name": "OpenRouter", "mode": "relay"},
			map[string]any{"id": "gemini", "name": "Gemini", "mode": "key"},
			map[string]any{"id": "deepseek", "name": "DeepSeek", "mode": "key"},
		}
		for i := 0; i < 24; i++ {
			catalog = append(catalog, map[string]any{"id": fmt.Sprintf("provider-%d", i), "name": fmt.Sprintf("Provider %d", i), "mode": "key"})
		}
		providers := []string{"antigravity", "codex", "claude", "cursor", "newapi", "openrouter", "gemini", "deepseek"}
		readings := make([]any, 0, 50)
		for i := 0; i < 50; i++ {
			prov := providers[i%len(providers)]
			readings = append(readings, map[string]any{
				"id":       fmt.Sprintf("reading-%d", i),
				"provider": prov,
				"name":     fmt.Sprintf("来源 %d (%s)", i, prov),
				"plan":     "Pro Plan",
				"status":   "已连接",
				"metrics":  []any{map[string]any{"label": "剩余额度", "value": fmt.Sprintf("%d%%", (i*17)%101)}},
			})
		}
		a.State["todos"], a.State["notificationHistory"] = todos, history
		a.State["aiQuota"] = map[string]any{
			"settings": map[string]any{"enabled": true, "fiveHour": float64(20), "weekly": float64(10)},
			"catalog":  catalog,
			"readings": readings,
		}
		builds := 0
		buildTime := time.Duration(0)
		tt := ui.NewTester(func(c *ui.Context) { start := time.Now(); a.View(c); buildTime += time.Since(start); builds++ }, 1200, 800)
		builds, buildTime = 0, 0
		start := time.Now()
		for i := 0; i < 20; i++ {
			tt.Scroll(800, 500, 0, 24)
			tt.Frame()
		}
		if builds == 0 {
			t.Fatal("no builds measured")
		}
		t.Logf("PROFILE page=%d build_us=%.1f interaction_ms=%.2f builds=%d", page, float64(buildTime.Microseconds())/float64(builds), float64(time.Since(start).Microseconds())/20000, builds)
	}
}
