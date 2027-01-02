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

// verifyDesign 截取现代 6.0 壳层下的关键弹窗、音乐动效与开场动画回归图。
func verifyDesign(output, data, cover string, coverage *[]map[string]any) error {
	fixture := func(dark bool) *App {
		theme := "Light"
		if dark {
			theme = "Dark"
		}
		return &App{Shell60: true, Prefs: prefs.Default(), Data: data, State: map[string]any{
			"pendingPage": "", "version": "6.0.3", "title": "此刻，正在聆听", "artist": "验收示例",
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
	for _, dark := range []bool{false, true} {
		a := fixture(dark)
		a.wechatWarning = &wechatWarning{deadline: time.Now().Add(wechatWarningDelay)}
		warning := ui.NewTester(a.View, WindowW60, WindowH60)
		warning.Frame()
		if _, ok := warning.Find("取消启用微信提醒"); !ok {
			return fmt.Errorf("missing WeChat warning dialog controls")
		}
		if err := capture(fmt.Sprintf("wechat-warning-%t", dark), warning); err != nil {
			return err
		}
		a = fixture(dark)
		a.Page, a.islandBaseTab = PageIsland60, islandMotionStage60
		tt := ui.NewTester(a.View, WindowW60, WindowH60)
		tt.Frame()
		tt.Scroll(ui.Point{X: 860, Y: 490}, 0, 1000)
		tt.Frame()
		if err := capture(fmt.Sprintf("music-progress-styles-%t", dark), tt); err != nil {
			return err
		}
		a = fixture(dark)
		a.StartSignature()
		tt = ui.NewTester(a.View, WindowW60, WindowH60)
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
