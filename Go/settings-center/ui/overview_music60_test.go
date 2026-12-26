package ui

import (
	"math"
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

func musicOverview60TestApp(t *testing.T) *App {
	t.Helper()
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.State["pendingPage"] = ""
	a.State["title"] = "夜曲"
	a.State["artist"] = "周杰伦"
	a.State["player"] = "网易云音乐"
	a.State["isPlaying"] = true
	a.State["canSeek"] = true
	a.State["duration"] = float64(200)
	a.State["position"] = float64(50)
	return a
}

func resetOverviewSeekSlider60() {
	delete(sliderDrags, "概览播放进度")
}

func musicSeekCommands60(t *testing.T, a *App) *[]float64 {
	t.Helper()
	seeks := []float64{}
	a.onCommand = func(name string, value any) {
		if name != "media" {
			return
		}
		payload, _ := value.(map[string]any)
		if payload["action"] != "seek" {
			t.Fatalf("unexpected media action: %#v", payload)
		}
		seconds, ok := payload["seconds"].(float64)
		if !ok {
			t.Fatalf("seek payload has no numeric seconds: %#v", payload)
		}
		seeks = append(seeks, seconds)
	}
	return &seeks
}

func TestOverviewSeekbar60CommitsOneBoundedSeek(t *testing.T) {
	a := musicOverview60TestApp(t)
	resetOverviewSeekSlider60()
	defer resetOverviewSeekSlider60()
	seeks := musicSeekCommands60(t, a)
	tt := ui.NewTester(a.View, WindowW60, 1280)
	tt.Frame()
	tt.Advance(motionStandard)
	tt.Frame()
	r, ok := tt.Find("概览播放进度")
	if !ok {
		t.Fatal("missing overview seek control")
	}
	y := r.Y + r.H/2

	tt.Press(ui.Point{X: r.X + r.W*.25, Y: y}, 0)
	tt.Frame()
	if len(*seeks) != 0 {
		t.Fatalf("seek committed during the press: %v", *seeks)
	}
	tt.Release(ui.Point{X: r.X + r.W*.25, Y: y})
	tt.Frame()
	tt.Frame()
	if len(*seeks) != 1 {
		t.Fatalf("click release committed %d seeks, want 1: %v", len(*seeks), *seeks)
	}
	if want := 50.0; math.Abs((*seeks)[0]-want) > 6 {
		t.Fatalf("click seek = %.1fs, want about %.0fs", (*seeks)[0], want)
	}

	*seeks = (*seeks)[:0]
	tt.Press(ui.Point{X: r.X + r.W*.2, Y: y}, 0)
	tt.Frame()
	tt.MoveTo(ui.Point{X: r.X + r.W*.7, Y: y})
	tt.Frame()
	if len(*seeks) != 0 {
		t.Fatalf("drag committed before release: %v", *seeks)
	}
	tt.Release(ui.Point{X: r.X + r.W*.7, Y: y})
	tt.Frame()
	tt.Frame()
	if len(*seeks) != 1 {
		t.Fatalf("drag release committed %d seeks, want 1: %v", len(*seeks), *seeks)
	}
	if want := 140.0; math.Abs((*seeks)[0]-want) > 8 {
		t.Fatalf("drag seek = %.1fs, want about %.0fs", (*seeks)[0], want)
	}
	if (*seeks)[0] < 0 || (*seeks)[0] > 200 {
		t.Fatalf("seek seconds out of the track bounds: %.1f", (*seeks)[0])
	}
}

func TestOverviewMusic60UnsupportedControlsAreInert(t *testing.T) {
	cases := []struct {
		name  string
		setup func(*App)
	}{
		{"no-track", func(a *App) {
			delete(a.State, "title")
			delete(a.State, "artist")
			delete(a.State, "player")
		}},
		{"cannot-seek", func(a *App) { a.State["canSeek"] = false }},
		{"no-duration", func(a *App) { delete(a.State, "duration") }},
		{"disconnected", func(a *App) { a.Connected = false }},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			a := musicOverview60TestApp(t)
			tc.setup(a)
			resetOverviewSeekSlider60()
			defer resetOverviewSeekSlider60()
			commands := 0
			a.onCommand = func(name string, value any) {
				if name == "media" {
					commands++
				}
			}
			tt := ui.NewTester(a.View, WindowW60, 1280)
			tt.Frame()
			r, ok := tt.Find("概览播放进度")
			if !ok {
				t.Fatal("missing disabled seek control label")
			}
			y := r.Y + r.H/2
			tt.Press(ui.Point{X: r.X + r.W*.6, Y: y}, 0)
			tt.Frame()
			tt.Release(ui.Point{X: r.X + r.W*.6, Y: y})
			tt.Frame()
			if commands != 0 {
				t.Fatalf("disabled seek sent %d media commands", commands)
			}
			if tc.name == "no-track" {
				for _, label := range []string{"上一首", "继续播放", "下一首"} {
					ct, ok := tt.Find(label)
					if !ok {
						t.Fatalf("missing disabled control %q", label)
					}
					tt.ClickAt(ui.Point{X: ct.X + ct.W/2, Y: ct.Y + ct.H/2})
					tt.Frame()
				}
				if commands != 0 {
					t.Fatalf("no-track transport sent %d media commands", commands)
				}
				if tt.HasText("喜欢暂不支持") {
					t.Fatal("forbidden copy '喜欢暂不支持' must not appear")
				}
				if _, ok := tt.Find("喜欢（原生暂不支持）"); ok {
					t.Fatal("unsupported heart button must be hidden")
				}
			}
		})
	}
}

func TestOverviewMusic60EmptyStatusIsNotPlaying(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.View, WindowW60, 1280)
	tt.Frame()
	if !tt.HasText("等待播放器") || !tt.HasText("岛上无歌曲") {
		t.Fatalf("no-track status missing: %v", tt.Texts())
	}
	for _, fake := range []string{"正在播放", "岛上播放中", "岛上已暂停"} {
		if tt.HasText(fake) {
			t.Fatalf("empty card claims %q", fake)
		}
	}

	a.State["title"], a.State["artist"], a.State["isPlaying"] = "夜曲", "周杰伦", false
	a.Refresh()
	tt.Frame()
	if !tt.HasText("已暂停") || !tt.HasText("岛上已暂停") {
		t.Fatalf("paused status missing: %v", tt.Texts())
	}
	if tt.HasText("正在播放") || tt.HasText("岛上播放中") {
		t.Fatal("paused card claims playback")
	}
}

func TestOverviewMusic60MediaButtonsRouteAndHeartDoesNot(t *testing.T) {
	a := musicOverview60TestApp(t)
	actions := []string{}
	a.onCommand = func(name string, value any) {
		if name != "media" {
			return
		}
		payload, _ := value.(map[string]any)
		action, _ := payload["action"].(string)
		actions = append(actions, action)
	}
	tt := ui.NewTester(a.View, WindowW60, 1280)
	tt.Frame()
	for _, label := range []string{"上一首", "暂停播放", "下一首"} {
		r, ok := tt.Find(label)
		if !ok {
			t.Fatalf("missing media control %q", label)
		}
		tt.ClickAt(ui.Point{X: r.X + r.W/2, Y: r.Y + r.H/2})
		tt.Frame()
	}
	if got := strings.Join(actions, ","); got != "previous,toggle,next" {
		t.Fatalf("media actions = %q", got)
	}
	if _, ok := tt.Find("喜欢（原生暂不支持）"); ok {
		t.Fatal("unsupported heart control must remain hidden")
	}
}
