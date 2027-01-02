package ui

import (
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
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
	a.Shell60 = true
	a.Page = PageIsland60
	a.StartSignature()
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	if tt.HasText("实时预览") {
		t.Fatal("opaque cover still builds background page")
	}
	if !tt.HasText("5.0.0") {
		t.Fatal("opening lost current runtime version")
	}
	tt.Advance(1400 * time.Millisecond)
	tt.Frame()
	if !tt.HasText("灵动岛") {
		t.Fatal("fade must composite over the real page")
	}
}

func TestOpeningPureTypographyCascadeAndNoPill(t *testing.T) {
	RegisterFonts()
	for _, theme := range []string{"Light", "Dark"} {
		t.Run(theme, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.settings()["SettingsTheme"] = theme
			a.StartSignature()
			tt := ui.NewTester(a.View, WindowW60, WindowH60)

			wordW := min(float32(WindowW60)*0.62, float32(460))
			wordH := wordW * float32(matrixViewBoxH/matrixViewBoxW)
			wordX := (float32(WindowW60) - wordW) / 2
			wordY := (float32(WindowH60) - wordH) / 2

			measureInk := func() int {
				img := tt.Image()
				ink := 0
				for y := int(wordY); y <= int(wordY+wordH); y++ {
					for x := int(wordX); x <= int(wordX+wordW); x++ {
						p := img.RGBAAt(x, y)
						luma := (int(p.R)*299 + int(p.G)*587 + int(p.B)*114) / 1000
						if (theme == "Light" && luma < 140) || (theme == "Dark" && luma > 150) {
							ink++
						}
					}
				}
				return ink
			}

			tt.Advance(240 * time.Millisecond)
			tt.Frame()
			c0 := measureInk()
			if a.openingMatrix == nil {
				t.Fatalf("%s t=0.24s: expected openingMatrix cache during matrix splash", theme)
			}

			tt.Advance(180 * time.Millisecond)
			tt.Frame()
			c1 := measureInk()

			tt.Advance(220 * time.Millisecond)
			tt.Frame()
			c2 := measureInk()

			tt.Advance(420 * time.Millisecond)
			tt.Frame()
			c3 := measureInk()

			if c0 <= 0 || !(c0 < c1 && c1 <= c2 && c2 < c3) {
				t.Fatalf("%s: expected progressive matrix decode (0.24s < 0.42s <= 0.64s) and crisp vector morph (1.06s > matrix), got [%d, %d, %d, %d]", theme, c0, c1, c2, c3)
			}

			tt.Advance(540 * time.Millisecond)
			tt.Frame()
			if a.openingCanvas != nil || a.openingMatrix != nil {
				t.Fatalf("%s: opening cache leaked after splash settled", theme)
			}
		})
	}
}
