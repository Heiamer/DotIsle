package ui

import (
	"testing"
	"time"

	"dotisle/settings/prefs"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func TestSignaturePaintAndOpeningLifecycle(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	tt := ui.NewTester(func() {
		ui.Box().Style(s.Width(s.Fill), s.Height(s.Fill), s.Background(s.RGB(255, 255, 255)))
		a.drawSignature(136, 60, 328, 166, .28, false)
	}, 600, 220)
	dark := 0
	img := tt.Image()
	for y := 45; y < 215; y++ {
		for x := 130; x < 470; x++ {
			r, g, b, _ := img.At(x, y).RGBA()
			if r < 32000 && g < 32000 && b < 32000 {
				dark++
			}
		}
	}
	if dark < 50 {
		t.Fatalf("partial signature missing: %d ink pixels", dark)
	}
	for _, reduced := range []bool{false, true} {
		a = newTestApp(t)
		a.Shell60 = true
		a.Prefs.ReducedMotion = reduced
		a.StartSignature()
		tt = ui.NewTester(a.View, WindowW60, WindowH60)
		if _, ok := tt.Find("跳过开屏动画"); !ok {
			t.Fatal("opening was never connected to the view")
		}
		tt.Advance(time.Duration((signatureDuration(reduced) + .02) * float64(time.Second)))
		tt.Frame()
		if !a.signatureStart.IsZero() {
			t.Fatal("opening did not settle")
		}
		a.StartSignature()
		tt.Frame()
		tt.Key(0, ui.KeyEscape)
		tt.Frame()
		if !a.signatureStart.IsZero() {
			t.Fatal("escape did not skip opening")
		}
	}
}

func TestSeekbarTracksFirstEnabledPacket(t *testing.T) {
	p := BuildPalette(&prefs.Preferences{}, nil, nil)
	value, enabled := 0.0, false
	tt := ui.NewTester(func() { Seekbar(&p, "packet-sync-regression", 10, 10, 200, 20, value, enabled, nil) }, 230, 40)
	value, enabled = .6, true
	tt.Frame()
	tt.Frame()
	r, g, b, _ := tt.Image().At(60, 20).RGBA()
	if b <= r || b <= g {
		t.Fatal("newly enabled seekbar did not paint its current blue fraction")
	}
}
