package ui

import (
	"fmt"
	"image/png"
	"os"
	"path/filepath"
	"time"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

// These captures use shipped geometry, view code and embedded fonts. The clock
// is explicit so every intermediate pose is reproducible without desktop input.
func verifyDesign(output, data, cover string, coverage *[]map[string]any) error {
	fixture := func(dark bool) *App {
		theme := "Light"
		if dark {
			theme = "Dark"
		}
		return &App{Prefs: prefs.Default(), Data: data, State: map[string]any{
			"pendingPage": "", "version": "5.2.0", "title": "此刻，正在聆听", "artist": "验收示例",
			"settings":     map[string]any{"SettingsTheme": theme, "Animation": true},
			"musicPreview": map[string]any{"coverPath": cover, "lyricFrame": map[string]any{"currentLine": "把这一刻留给自己"}},
		}}
	}
	capture := func(name string, tt *ui.Tester) error {
		f, err := os.Create(filepath.Join(output, name+".png"))
		if err != nil {
			return err
		}
		err = png.Encode(f, tt.Image())
		f.Close()
		if err == nil {
			*coverage = append(*coverage, map[string]any{"file": name + ".png", "textCount": len(tt.Texts()), "design": true})
		}
		return err
	}
	defer func() { deckPos, deckTarget, deckSpringIdle = 0, 0, true }()
	for _, dark := range []bool{false, true} {
		a := fixture(dark)
		a.wechatWarning = &wechatWarning{deadline: time.Now().Add(wechatWarningDelay)}
		warning := ui.NewTester(a.View, WindowW, WindowH)
		warning.Frame()
		if _, ok := warning.Find("取消启用微信提醒"); !ok {
			return fmt.Errorf("missing WeChat warning dialog controls")
		}
		if err := capture(fmt.Sprintf("wechat-warning-%t", dark), warning); err != nil {
			return err
		}
		a = fixture(dark)
		a.overview.loaded, a.overview.config = true, prefs.DefaultOverview()
		a.overview.config.View = "scroll"
		deckPos, deckTarget, deckSpringIdle = 0, 0, true
		tt := ui.NewTester(func() { c := ui.Current(); deckLastInput = c.Now(); a.View() }, WindowW, WindowH)
		var bounds ui.Rect
		for i, key := range a.scrollPages() {
			a.deckTo(float64(i)*deckStep, true)
			tt.Frame()
			r, ok := tt.Find("浏览" + overviewName(key) + "卡片")
			if !ok {
				return fmt.Errorf("missing scroll page %s", key)
			}
			if i == 0 {
				bounds = r
			} else if r.W != bounds.W || r.H != bounds.H || r.X != bounds.X || r.Y != bounds.Y {
				return fmt.Errorf("scroll page %s changed dimensions: %v != %v", key, r, bounds)
			}
			if err := capture(fmt.Sprintf("scroll-%s-%t", key, dark), tt); err != nil {
				return err
			}
		}
		for _, phase := range []float64{.25, .5, .75} {
			a.deckTo(phase*deckStep, true)
			tt.Frame()
			if err := capture(fmt.Sprintf("scroll-transition-%.2f-%t", phase, dark), tt); err != nil {
				return err
			}
		}
		a = fixture(dark)
		a.Shell60 = true
		a.Page, a.islandBaseTab = PageIsland60, islandMotionStage60
		tt = ui.NewTester(a.View, WindowW60, WindowH60)
		tt.Frame()
		tt.Scroll(ui.Point{X: 860, Y: 490}, 0, 1000)
		tt.Frame()
		if err := capture(fmt.Sprintf("music-progress-styles-%t", dark), tt); err != nil {
			return err
		}
		a = fixture(dark)
		a.StartSignature()
		tt = ui.NewTester(a.View, WindowW, WindowH)
		previous := 0.
		for _, seconds := range []float64{.18, .48, 1.10, 1.38, 1.55} {
			tt.Advance(time.Duration((seconds - previous) * float64(time.Second)))
			tt.Frame()
			previous = seconds
			if err := capture(fmt.Sprintf("opening-%.2f-%t", seconds, dark), tt); err != nil {
				return err
			}
		}
	}
	return nil
}
