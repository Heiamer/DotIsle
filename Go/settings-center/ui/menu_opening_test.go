package ui

import (
	"github.com/egoist/mygo/ui"
	"testing"
	"time"
)

func TestOpeningExitAndOpaquePageCulling(t *testing.T) {
	if signatureDuration(false) > 1.8 {
		t.Fatal("opening delays the interface")
	}
	_, alpha := sigInk(sigWrite+sigHold+sigExit/2, false)
	if alpha <= 0 || alpha >= 1 {
		t.Fatal("exit did not crossfade")
	}
	a := newTestApp(t)
	a.Page = PageOverview60
	a.StartSignature()
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	if tt.HasText("概览") {
		t.Fatal("opaque cover still builds background page")
	}
	if !tt.HasText("5.0.0") {
		t.Fatal("opening lost current runtime version")
	}
	tt.Advance(1400 * time.Millisecond)
	tt.Frame()
	if !tt.HasText("概览") {
		t.Fatal("fade must composite over the real page")
	}
}

func TestOpeningPureTypographyCascadeAndNoPill(t *testing.T) {
	RegisterFonts()
	absDiff := func(a, b uint8) int {
		if a > b {
			return int(a - b)
		}
		return int(b - a)
	}
	for _, theme := range []string{"Light", "Dark"} {
		t.Run(theme, func(t *testing.T) {
			a := newTestApp(t)
			a.Page = PageOverview60
			a.settings()["SettingsTheme"] = theme
			a.StartSignature()
			tt := ui.NewTester(a.View, WindowW60, WindowH60)

			wordW := min(float32(328), float32(WindowW60)-96)
			wordH := wordW * signatureHeight / signatureWidth
			wordX := (float32(WindowW60) - wordW) / 2
			wordY := (float32(WindowH60) - wordH - 36) / 2

			measureInk := func() int {
				img := tt.Image()
				ink := 0
				for y := int(wordY) - 24; y <= int(wordY+wordH)+24; y++ {
					for x := int(wordX) - 24; x <= int(wordX+wordW)+24; x++ {
						p := img.RGBAAt(x, y)
						luma := (int(p.R)*299 + int(p.G)*587 + int(p.B)*114) / 1000
						if (theme == "Light" && luma < 165) || (theme == "Dark" && luma > 130) {
							ink++
						}
					}
				}
				return ink
			}
			checkNoPill := func(secs float64) {
				img := tt.Image()
				y0 := max(TitlebarH+10, int(wordY)-64)
				y1 := max(y0+1, int(wordY)-16)
				x0, x1 := WindowW60/2-70, WindowW60/2+70
				for y := y0; y < y1; y++ {
					for x := x0; x < x1; x++ {
						p := img.RGBAAt(x, y)
						if theme == "Light" && (p.R < 210 || p.G < 210 || p.B < 210) {
							t.Fatalf("%s t=%.2fs: unexpected dark element above wordmark at (%d,%d): %+v", theme, secs, x, y, p)
						}
						if theme == "Dark" && (p.R > 95 || p.G > 95 || p.B > 95) {
							t.Fatalf("%s t=%.2fs: unexpected bright pill/ring element above wordmark at (%d,%d): %+v", theme, secs, x, y, p)
						}
						if x+1 < x1 {
							pn := img.RGBAAt(x+1, y)
							if absDiff(p.R, pn.R) > 12 || absDiff(p.G, pn.G) > 12 || absDiff(p.B, pn.B) > 12 {
								t.Fatalf("%s t=%.2fs: sharp edge above wordmark at (%d,%d): %+v -> %+v", theme, secs, x, y, p, pn)
							}
						}
					}
				}
				if a.openingCanvas == nil {
					t.Fatalf("%s t=%.2fs: expected optical light-field canvas during opening", theme, secs)
				}
			}

			tt.Advance(120 * time.Millisecond)
			tt.Frame()
			c0 := measureInk()

			tt.Advance(300 * time.Millisecond) // 0.42s
			tt.Frame()
			c1 := measureInk()

			tt.Advance(60 * time.Millisecond) // 0.48s
			tt.Frame()
			checkNoPill(0.48)

			tt.Advance(420 * time.Millisecond) // 0.90s
			tt.Frame()
			c2 := measureInk()

			tt.Advance(100 * time.Millisecond) // 1.00s
			tt.Frame()
			checkNoPill(1.00)

			if c0 <= 0 || !(c0 < c1 && c1 < c2) {
				t.Fatalf("%s: expected strictly increasing wordmark ink across cascade (0.12s, 0.42s, 0.90s), got [%d, %d, %d]", theme, c0, c1, c2)
			}

			tt.Advance(600 * time.Millisecond) // 1.60s
			tt.Frame()
			if a.openingCanvas != nil {
				t.Fatalf("%s: openingCanvas leaked after splash settled", theme)
			}
		})
	}
}
