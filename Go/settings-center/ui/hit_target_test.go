package ui

import (
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestMinHitBounds(t *testing.T) {
	hitX, hitY, hitW, hitH, padX, padY := MinHitBounds(10, 14, 16, 16)
	if hitX != 6 || hitY != 10 || hitW != 24 || hitH != 24 || padX != 4 || padY != 4 {
		t.Fatalf("MinHitBounds(10,14,16,16) = (%v,%v,%v,%v, pad=%v,%v), want (6,10,24,24, pad=4,4)",
			hitX, hitY, hitW, hitH, padX, padY)
	}
	hitX, hitY, hitW, hitH, padX, padY = MinHitBounds(20, 10, 42, 22)
	if hitX != 20 || hitY != 9 || hitW != 42 || hitH != 24 || padX != 0 || padY != 1 {
		t.Fatalf("MinHitBounds(20,10,42,22) = (%v,%v,%v,%v, pad=%v,%v), want (20,9,42,24, pad=0,1)",
			hitX, hitY, hitW, hitH, padX, padY)
	}
	hitX, hitY, hitW, hitH, padX, padY = MinHitBounds(5, 6, 40, 32)
	if hitX != 5 || hitY != 6 || hitW != 40 || hitH != 32 || padX != 0 || padY != 0 {
		t.Fatalf("MinHitBounds(5,6,40,32) = (%v,%v,%v,%v, pad=%v,%v), want (5,6,40,32, pad=0,0)",
			hitX, hitY, hitW, hitH, padX, padY)
	}
}

func TestLegacySwitchMinHitHeight(t *testing.T) {
	a := newTestApp(t)
	pal := BuildPalette(&a.Prefs, a.settings(), a.State)
	on := false
	tt := ui.NewTester(func(c *ui.Context) {
		ui.Box(c).Width(200).Height(80).Children(func() {
			Switch(c, &pal, "测试开关", 20, 20, on, func() { on = !on })
		})
	}, 200, 80)
	tt.Frame()
	r, ok := tt.Find("测试开关")
	if !ok {
		t.Fatal("missing legacy switch")
	}
	if r.W < 42 || r.H < MinHitTargetDIP {
		t.Fatalf("legacy switch bounds = %.1fx%.1f, want >= 42x%.0f", r.W, r.H, MinHitTargetDIP)
	}
	// Click near top edge of the 24 DIP wrapper (inside padding above the 22 DIP track).
	tt.ClickAt(r.X+r.W/2, r.Y+0.5)
	tt.Frame()
	if !on {
		t.Fatal("clicking top edge of 24 DIP switch hit box did not toggle")
	}
}

func TestTodoCheckboxMinHitBoxAndNoRowSelection(t *testing.T) {
	today := time.Now().Format("2006-01-02")
	for _, tc := range []struct {
		name string
		page int
	}{
		{"overview60", PageOverview60},
		{"focus_todos60", PageFocus60},
	} {
		t.Run(tc.name, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.Page = tc.page
			a.State["pendingPage"] = ""
			a.State["today"] = today
			a.State["todos"] = []any{
				map[string]any{
					"id":        "todo-1",
					"title":     "提交季度报告",
					"date":      today,
					"completed": false,
				},
				map[string]any{
					"id":        "todo-2",
					"title":     "整理会议纪要",
					"date":      today,
					"completed": false,
				},
			}
			a.focusTaskID60 = "todo-2"

			toggled := false
			a.onCommand = func(name string, value any) {
				if name != "todoComplete" {
					return
				}
				payload, _ := value.(map[string]any)
				if payload["id"] == "todo-1" && payload["completed"] == true {
					toggled = true
				}
			}

			tt := ui.NewTester(a.View, WindowW60, WindowH60)
			tt.Frame()

			r, ok := tt.Find("完成：提交季度报告")
			if !ok {
				t.Fatalf("%s: missing todo checkbox", tc.name)
			}
			if r.W < MinHitTargetDIP || r.H < MinHitTargetDIP {
				t.Fatalf("%s: checkbox bounds = %.1fx%.1f, want >= %.0fx%.0f",
					tc.name, r.W, r.H, MinHitTargetDIP, MinHitTargetDIP)
			}
			// Click 2 DIP inside the top-left of the 24x24 hit box (outside the 16x16 visual circle).
			tt.ClickAt(r.X+2, r.Y+2)
			tt.Frame()
			if !toggled {
				t.Fatalf("%s: clicking 24x24 checkbox hit padding did not emit todoComplete", tc.name)
			}
			if a.focusTaskID60 != "todo-2" {
				t.Fatalf("%s: checkbox click leaked into parent row selection (focusTaskID60=%q)", tc.name, a.focusTaskID60)
			}
		})
	}
}

func TestTextInputBaseMinHitHeightAndFocus(t *testing.T) {
	cases := []struct {
		name  string
		setup func(*App)
		label string
	}{
		{
			name: "overview60",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageOverview60
				a.layoutLoaded = true
				a.layout.QuickStartDismissed = true
			},
			label: "添加今日待办",
		},
		{
			name: "focus_todos60",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageFocus60
			},
			label: "添加新待办",
		},
		{
			name: "extensions60_hydration_interval",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageHydration60
			},
			label: "喝水间隔分钟",
		},
		{
			name: "extensions60_hydration_goal",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageHydration60
			},
			label: "每日喝水目标",
		},
		{
			name: "extensions60_hydration_serving",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageHydration60
			},
			label: "单杯容量",
		},
		{
			name: "extensions60_sedentary_minutes",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageSedentary60
			},
			label: "久坐分钟",
		},
		{
			name: "quota60",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageQuota60
			},
			label: "搜索 AI 额度来源",
		},
		{
			name: "settings_panel",
			setup: func(a *App) {
				a.Shell60 = true
				a.Page = PageOverview60
				a.openSettings(TabRoot)
			},
			label: "搜索设置",
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			a := newTestApp(t)
			a.State["pendingPage"] = ""
			tc.setup(a)
			tt := ui.NewTester(a.View, WindowW60, WindowH60)
			tt.Frame()

			r, ok := tt.Find(tc.label)
			if !ok {
				t.Fatalf("%s: missing TextInputBase %q", tc.name, tc.label)
			}
			if r.H < MinHitTargetDIP {
				t.Fatalf("%s: %q height = %.1f, want >= %.0f", tc.name, tc.label, r.H, MinHitTargetDIP)
			}
			// Click inside the expanded upper portion of the input container to confirm focus.
			tt.ClickAt(r.X+12, r.Y+3)
			tt.Frame()
			if !tt.Focused(tc.label) {
				t.Fatalf("%s: clicking upper hit area of %q did not focus input", tc.name, tc.label)
			}
		})
	}
}
