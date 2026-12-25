package ui

import (
	"encoding/json"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"io"
	"math"
	"os"
	"path/filepath"
	"testing"

	"github.com/egoist/mygo/ui"
)

// TestShell60Captures renders the DotIsle 1.0 production views through the real
// MyGo App.View in software. These are offscreen MyGo renders of a labelled
// fixture, not native HWND or hardware screenshots.
func TestShell60Captures(t *testing.T) {
	output := os.Getenv("DOTISLE_DESIGN_CAPTURE_60")
	if output == "" {
		t.Skip("shell 6.0 captures requested explicitly")
	}
	RegisterFonts()
	if err := os.MkdirAll(output, 0755); err != nil {
		t.Fatal(err)
	}
	cover := writeCoverFixture60(t)
	type captureCase struct {
		name          string
		page          int
		dark          bool
		width, height int
		setup         func(*App)
		want          []string
	}
	cases := []captureCase{
		{name: "B-overview-light", page: PageOverview60, width: WindowW60, height: WindowH60, want: []string{"今日用机时长", "今日待办", "专注计时", "正在播放"}},
		{name: "B-overview-dark", page: PageOverview60, dark: true, width: WindowW60, height: WindowH60, want: []string{"今日用机时长", "今日待办"}},
		{name: "B-overview-scroll", page: PageOverview60, width: WindowW60, height: WindowH60, setup: func(a *App) { a.homeView60 = 1 }, want: []string{"今日用机时长", "专注计时"}},
		{name: "B-overview-long-strings", page: PageOverview60, width: WindowW60, height: WindowH60, setup: func(a *App) {
			a.State["title"] = "在每一个平凡而又值得记住的漫长日子里听见自己的声音"
			a.State["artist"] = "一位名字非常非常长的独立音乐人 · 来自远方的现场录音"
			a.State["todos"] = []any{
				map[string]any{"id": "long-1", "title": "核对 Windows 100% 缩放与 200% 高 DPI 下中文排版、卡片裁切与长文本省略", "date": "2026-12-02", "time": "18:42", "completed": false},
				map[string]any{"id": "long-2", "title": "整理所有设备连接提醒、验证码、专注与喝水模块的边界状态", "date": "2026-12-02", "time": "16:00", "completed": false},
			}
		}, want: []string{"在每一个平凡而又值得记住的漫长日子里听见自己的声音"}},
		{name: "B-overview-missing-data", page: PageOverview60, width: WindowW60, height: WindowH60, setup: func(a *App) {
			for _, key := range []string{"title", "artist", "todos", "timers", "screenTime", "weather", "systemMetrics", "hydrationToday", "aiQuota", "widgetData"} {
				delete(a.State, key)
			}
		}, want: []string{"正在连接", "等待用机数据", "今天还没有待办", "选择一件待办，开始专注"}},
		{name: "B-overview-compact", page: PageOverview60, width: 900, height: 680, want: []string{"今日待办"}},
		{name: "D-focus-light", page: PageFocus60, width: WindowW60, height: WindowH60, want: []string{"专注中", "待办清单", "整理季度复盘 PPT"}},
		{name: "D-focus-dark", page: PageFocus60, dark: true, width: WindowW60, height: WindowH60, want: []string{"专注中", "待办清单"}},
		{name: "D-focus-plan", page: PageFocus60, width: WindowW60, height: WindowH60, setup: func(a *App) { a.todoFilter60 = 1 }, want: []string{"待办清单", "计划", "预约周六牙医"}},
		{name: "D-focus-completed", page: PageFocus60, width: WindowW60, height: WindowH60, setup: func(a *App) { a.todoFilter60 = 2 }, want: []string{"待办清单", "已完成"}},
		{name: "D-focus-idle", page: PageFocus60, width: WindowW60, height: WindowH60, setup: func(a *App) { a.State["timers"] = []any{} }, want: []string{"等待开始", "开始专注"}},
		{name: "E-island-dual", page: PageIsland60, width: WindowW60, height: WindowH60, want: []string{"外观与几何", "上岛模块", "预览"}},
		{name: "E-island-collapsed", page: PageIsland60, width: WindowW60, height: WindowH60, setup: func(a *App) { a.islandPreview60 = 0 }, want: []string{"收起", "双活", "展开"}},
		{name: "E-island-expanded", page: PageIsland60, width: WindowW60, height: WindowH60, setup: func(a *App) { a.islandPreview60 = 2 }, want: []string{"预览", "音乐与歌词"}},
		{name: "E-island-dark", page: PageIsland60, dark: true, width: WindowW60, height: WindowH60, want: []string{"外观与几何", "上岛模块"}},
		{name: "C-quota-light", page: PageQuota60, width: WindowW60, height: WindowH60, want: []string{"上岛", "已接入来源"}},
		{name: "C-quota-dark", page: PageQuota60, dark: true, width: WindowW60, height: WindowH60, want: []string{"上岛", "已接入来源"}},
		{name: "C-quota-off-default", page: PageQuota60, width: WindowW60, height: WindowH60, setup: func(a *App) {
			quota := a.State["aiQuota"].(map[string]any)
			quota["settings"] = map[string]any{"enabled": false, "fiveHour": float64(20), "weekly": float64(10), "relayCurrency": "USD"}
			quota["readings"] = []any{}
		}, want: []string{"可选扩展模块", "还没有已接入的额度来源"}},
		{name: "C-quota-long-names", page: PageQuota60, width: WindowW60, height: WindowH60, setup: func(a *App) {
			quota := a.State["aiQuota"].(map[string]any)
			readings := quota["readings"].([]any)
			first := readings[0].(map[string]any)
			first["name"] = "Antigravity 多账户聚合池 · 企业共享订阅（超长名称边界测试）"
			first["plan"] = "多账户池剩余 92% · 组织策略与席位额度混合计算"
		}, want: []string{"已接入来源"}},
		{name: "D-focus-workflow", page: PageFocus60, width: WindowW60, height: WindowH60, setup: func(a *App) {
			a.State["timers"] = []any{}
			focusUI.mode = 3
		}, want: []string{"专注中", "工作流", "开始流程"}},
		{name: "C-mail-light", page: PageMail60, width: WindowW60, height: WindowH60, want: []string{"邮箱验证", "邮箱验证码自动提取", "QQ 邮箱"}},
		{name: "C-hydration-light", page: PageHydration60, width: WindowW60, height: WindowH60, want: []string{"喝水提醒", "今日饮水进度", "提醒节奏与杯量计划"}},
		{name: "C-sedentary-light", page: PageSedentary60, width: WindowW60, height: WindowH60, want: []string{"久坐提醒", "久坐起身提醒", "连续工作计时阈值"}},
		{name: "S-settings-general", page: PageSettings, width: WindowW60, height: WindowH60, setup: func(a *App) {
			a.SettingsTab = 4
		}, want: []string{"通用与窗口", "启动与窗口", "开机启动"}},
		{name: "S-settings-layouts", page: PageSettings, width: WindowW60, height: WindowH60, setup: func(a *App) {
			a.SettingsTab = 128
			a.settingsPanel.bodyHeight = 1400
			a.settingsPanel.scroll.ScrollTo(0, 260)
		}, want: []string{"双栏均衡", "宽幅歌词", "居中沉浸"}},
		{name: "W-widgets-solid-dark", page: PageWidgets, width: WindowW60, height: WindowH60, setup: func(a *App) {
			a.setWidgetLibraryValue("_material", "solidDark")
		}, want: []string{"桌面组件库", "两档材质对比", "纯黑曜石"}},
		{name: "W-widgets-appfolder", page: PageWidgets, width: WindowW60, height: WindowH60, setup: func(a *App) {
			a.setWidgetLibraryValue("_material", "solidLight")
			a.widgetLibraryState().query = "appFolder"
			a.contentH[PageWidgets] = 1600
			a.Scroll[PageWidgets].ScrollTo(0, 380)
		}, want: []string{"应用文件夹", "添加到桌面"}},
	}
	manifest := []map[string]any{}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.Page = tc.page
			a.Prefs.Dark = tc.dark
			a.State["pendingPage"] = ""
			a.State["settings"].(map[string]any)["SettingsTheme"] = map[bool]string{true: "Dark", false: "Light"}[tc.dark]
			installFixture60(a, cover)
			a.ensureIslandDraft60()
			if tc.setup != nil {
				tc.setup(a)
			}
			tt := ui.NewTester(a.View, float32(tc.width), float32(tc.height))
			tt.Frame()
			tt.Frame()
			for _, text := range tc.want {
				if !tt.HasText(text) {
					t.Fatalf("missing text %q in %s", text, tc.name)
				}
			}
			if len(tt.Texts()) < 8 {
				t.Fatal("view did not produce page content")
			}
			if err := saveCapture60(output, tc.name, tt.Image(), tt.Texts()); err != nil {
				t.Fatal(err)
			}
			manifest = append(manifest, map[string]any{
				"name": tc.name, "page": tc.page, "dark": tc.dark,
				"width": tc.width, "height": tc.height,
				"renderer": "MyGo software / production App.View",
				"fixture":  "labelled synthetic fixture (not native HWND evidence)",
			})
		})
	}
	meta, _ := json.MarshalIndent(manifest, "", "  ")
	if err := os.WriteFile(filepath.Join(output, "coverage60.json"), meta, 0644); err != nil {
		t.Fatal(err)
	}
}

func saveCapture60(output, name string, img image.Image, texts []string) error {
	f, err := os.Create(filepath.Join(output, name+".png"))
	if err != nil {
		return err
	}
	if err := png.Encode(f, img); err != nil {
		f.Close()
		return err
	}
	f.Close()
	raw, _ := json.MarshalIndent(texts, "", "  ")
	return os.WriteFile(filepath.Join(output, name+".texts.json"), raw, 0644)
}

func installFixture60(a *App, cover string) {
	settings := a.settings()
	settings["IslandSizeMode"] = "Classic"
	settings["HideIslandWhenFullscreen"] = true
	settings["DeviceRemindersEnabled"] = true
	settings["VerificationCodeEnabled"] = true
	settings["TodoIslandEnabled"] = true
	today := "2026-12-02"
	tomorrow := "2026-12-03"
	a.State["today"] = today
	a.State["now"] = "14:15"
	a.State["title"] = "夜曲"
	a.State["artist"] = "周杰伦"
	a.State["player"] = "Spotify"
	a.State["isPlaying"] = true
	a.State["canSeek"] = true
	a.State["duration"] = float64(248)
	a.State["position"] = float64(42)
	a.State["musicPreview"] = map[string]any{
		"coverPath": cover,
		"lyricFrame": map[string]any{
			"currentLine":        "为你弹奏萧邦的夜曲",
			"currentTranslation": "纪念我死去的爱情",
			"nextLine":           "纪念我死去的爱情",
			"wordScanProgress":   float64(.42),
		},
	}
	a.State["todos"] = []any{
		map[string]any{"id": "t1", "title": "回复周报邮件", "date": today, "time": "09:40", "completed": true, "completedDate": today},
		map[string]any{"id": "t2", "title": "取快递", "date": today, "time": "11:15", "completed": true, "completedDate": today},
		map[string]any{"id": "t3", "title": "整理季度复盘 PPT", "date": today, "time": "", "completed": false},
		map[string]any{"id": "t4", "title": "健身", "date": today, "time": "18:00", "completed": false},
		map[string]any{"id": "t5", "title": "给妈妈打电话", "date": today, "time": "20:00", "completed": false},
		map[string]any{"id": "t6", "title": "预约周六牙医", "date": tomorrow, "time": "", "completed": false},
	}
	a.State["timers"] = []any{map[string]any{
		"id": "timer-focus", "name": "整理季度复盘 PPT", "mode": "pomodoro", "duration": float64(1500),
		"focus": float64(1500), "rest": float64(300), "rounds": float64(4), "round": float64(2),
		"phase": "focus", "elapsedMs": float64(378000), "running": true, "finished": false,
		"revision": float64(3), "todoId": "t3",
	}}
	a.State["screenTime"] = map[string]any{
		"todayMs": float64(16080000), "yesterdayMs": float64(14357143), "todayObservedMs": float64(17000000),
		"week": []any{float64(9600000), float64(11200000), float64(10200000), float64(14400000), float64(12600000), float64(13800000), float64(16080000)},
		"hourlyActive": []any{
			float64(180000), float64(120000), float64(60000), float64(30000), float64(0), float64(0),
			float64(600000), float64(1200000), float64(1500000), float64(1800000), float64(1620000), float64(2040000),
			float64(1560000), float64(1320000), float64(1080000), float64(1140000), float64(1260000), float64(1500000),
			float64(1980000), float64(2100000), float64(1980000), float64(1620000), float64(1320000), float64(900000),
		},
		"hourlyFocus": []any{
			float64(0), float64(0), float64(0), float64(0), float64(0), float64(0),
			float64(0), float64(0), float64(300000), float64(600000), float64(480000), float64(720000),
			float64(540000), float64(360000), float64(240000), float64(360000), float64(420000), float64(600000),
			float64(780000), float64(840000), float64(720000), float64(540000), float64(300000), float64(120000),
		},
	}
	a.State["widgetData"] = map[string]any{"focusStats": map[string]any{"todayMs": float64(8100000), "week": []any{float64(3600000), float64(5400000), float64(4800000), float64(7200000), float64(6300000), float64(8100000), float64(8100000)}}}
	a.State["weather"] = map[string]any{"city": "上海", "temperature": float64(16), "code": float64(2), "high": float64(18), "low": float64(9), "stale": false}
	a.State["systemMetrics"] = map[string]any{"wirelessDevices": []any{map[string]any{"id": "airpods", "name": "AirPods Pro", "kind": "headphones", "connected": true, "batteryPercent": float64(92)}}}
	a.State["hydrationToday"] = map[string]any{"drankMl": float64(750)}
	a.State["reminderPlugins"] = map[string]any{"hydration": map[string]any{"goalMl": float64(2000), "servingMl": float64(250)}}
	a.State["aiQuota"] = quotaFixture60()
}

func quotaFixture60() map[string]any {
	readings := []any{
		map[string]any{"id": "antigravity", "provider": "antigravity", "name": "Antigravity", "status": "已连接", "plan": "本机多账户池", "fiveHour": float64(92), "weekly": float64(64), "metrics": []any{map[string]any{"label": "剩余 TOKEN / 总量", "value": "4.6M / 5.0M Tokens", "tokenQuota": map[string]any{"remaining": float64(4600000), "total": float64(5000000)}}}},
		map[string]any{"id": "codex", "provider": "codex", "name": "Codex CLI", "status": "已连接", "plan": "5 小时速率窗口", "fiveHour": float64(88), "metrics": []any{map[string]any{"label": "5 小时请求", "value": "142 / 160 次请求"}}},
		map[string]any{"id": "gemini", "provider": "gemini", "name": "Gemini 2.5 Pro", "status": "已连接", "plan": "Google Official 专属池", "fiveHour": float64(82), "metrics": []any{map[string]any{"label": "重置配额", "value": "今日 16:00 重置配额"}}},
		map[string]any{"id": "openrouter", "provider": "openrouter", "name": "OpenRouter", "status": "已连接", "plan": "Cloud API 按量计费", "fiveHour": float64(66), "metrics": []any{map[string]any{"label": "余额", "value": "余额 $33.00 / $50.00"}}},
		map[string]any{"id": "newapi", "provider": "newapi", "name": "New API", "status": "已连接", "plan": "聚合中转余额计费", "fiveHour": float64(34), "metrics": []any{map[string]any{"label": "余额", "value": "余额 ¥34.00 / ¥100.00"}}},
		map[string]any{"id": "claude-gpt", "provider": "claude", "name": "Claude / GPT", "status": "已连接", "plan": "OAuth 令牌多模型聚合", "fiveHour": float64(16), "metrics": []any{map[string]any{"label": "余额", "value": "余额 $3.20 / $20.00"}}},
		map[string]any{"id": "deepseek", "provider": "deepseek", "name": "DeepSeek", "status": "已连接", "plan": "官方开放平台 V3 与 R1", "fiveHour": float64(12), "metrics": []any{map[string]any{"label": "余额", "value": "余额 ¥6.00 / ¥50.00"}}},
		map[string]any{"id": "cursor", "provider": "cursor", "name": "Cursor", "status": "登录凭证失效，需重新授权", "plan": "需要重新授权"},
	}
	names := []string{"Antigravity", "Codex", "Claude", "Cursor", "Grok Bot", "ZCode", "DeepSeek Harness", "Kimi Code", "OpenCode", "CodeAgent", "Command Code", "WorkBuddy", "WorkBuddy AI", "Xiaomi MiMo 桌面订阅", "Xiaomi MiMo 已关联套餐", "Qoder", "Qoder CN", "千问办公", "QwenWork", "TRAE", "TRAE CN", "千问", "QwenCloud", "豆包", "Dola", "智谱 GLM", "Z.ai GLM", "Xiaomi MiMo API", "Xiaomi MiMo Token Plan", "DeepSeek", "Kimi Code API", "Kimi 开放平台", "OpenCode Go", "Command Code API", "OpenRouter", "New API 中转站", "Sub2API 中转站", "火山方舟", "BytePlus ModelArk", "阿里云账户余额"}
	catalog := []any{}
	for i, name := range names {
		mode := "profile"
		switch {
		case i < 3:
			mode = "local"
		case i >= 25 && i < 33:
			mode = "key"
		case i >= 33 && i < 35:
			mode = "relay"
		case i >= 37:
			mode = "cloud-ak"
		}
		catalog = append(catalog, map[string]any{"id": fmt.Sprintf("source-%02d", i), "name": name, "mode": mode, "suggestedAgent": mode == "local" || mode == "profile"})
	}
	// The list above is intentionally the real catalog shape; pad to the product
	// count only when the fixture's name table is shorter than the snapshot.
	for len(catalog) < 39 {
		catalog = append(catalog, map[string]any{"id": fmt.Sprintf("source-%02d", len(catalog)), "name": fmt.Sprintf("扩展来源 %d", len(catalog)+1), "mode": "custom"})
	}
	return map[string]any{
		"settings": map[string]any{"enabled": true, "codex": true, "claude": true, "antigravity": true, "codexQuestions": false, "fiveHour": float64(20), "weekly": float64(10), "relayCurrency": "USD"},
		"readings": readings, "catalog": catalog, "profiles": []any{}, "pending": false, "nativeSources": true,
	}
}

func writeCoverFixture60(t *testing.T) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), "cover.png")
	// P0-4 & §8：优先加载仓库真实的 DemoCover.png 海边暮色摄影封面
	if root := assetsRoot(); root != "" {
		if src, err := os.Open(filepath.Join(root, "DemoCover.png")); err == nil {
			defer src.Close()
			dst, err := os.Create(path)
			if err != nil {
				t.Fatal(err)
			}
			if _, err := io.Copy(dst, src); err != nil {
				dst.Close()
				t.Fatal(err)
			}
			dst.Close()
			return path
		}
	}
	img := image.NewRGBA(image.Rect(0, 0, 512, 512))
	for y := 0; y < 512; y++ {
		for x := 0; x < 512; x++ {
			fx, fy := float64(x)/511, float64(y)/511
			dusk := math.Pow(1-fy, .7)
			r := uint8(120 + 90*dusk + 25*fx)
			g := uint8(118 + 70*dusk + 10*fx)
			b := uint8(150 + 50*dusk + 20*(1-fx))
			if y > 320 {
				r = uint8(70 + 25*fx)
				g = uint8(82 + 18*fx)
				b = uint8(92 + 18*fx)
			}
			img.Set(x, y, color.RGBA{r, g, b, 255})
		}
	}
	f, err := os.Create(path)
	if err != nil {
		t.Fatal(err)
	}
	if err := png.Encode(f, img); err != nil {
		f.Close()
		t.Fatal(err)
	}
	f.Close()
	return path
}
