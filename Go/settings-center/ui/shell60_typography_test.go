package ui

import (
	"image"
	"testing"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func countInkInBand(img *image.RGBA, x0, y0, x1, y1 int) int {
	n := 0
	for y := y0; y < y1; y++ {
		for x := x0; x < x1; x++ {
			r, g, b, _ := img.At(x, y).RGBA()
			if r < 0x4000 && g < 0x4000 && b < 0x4000 {
				n++
			}
		}
	}
	return n
}

// TestShell60ResolvedFontWeightsDistinct exercises the actual registered Google
// Sans Flex faces (digits) and the Noto Sans SC variable face (CJK). It keeps
// the 1.0 heading/number weight change from silently falling back to regular.
func TestShell60ResolvedFontWeightsDistinct(t *testing.T) {
	RegisterFonts()
	if assetsRoot() == "" {
		t.Skip("shared font assets unavailable")
	}
	weights := []int{400, 500, 600, 700}
	view := func() {
		ui.Box().Style(s.Width(s.Fill), s.Height(s.Fill), s.Background(s.RGB(255, 255, 255)))
		for i, weight := range weights {
			y := float32(16 + i*70)
			// TODO(mygo 1.0): .FontWeight(weight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontWeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text("25:00").Style(s.Font("Google Sans Flex"), s.FontSize(48), s.FontWeight(s.Weight(weight)), s.SingleLine(true), s.TextColor(s.RGB(0, 0, 0)), s.Position(s.Absolute), s.Left(24), s.Top(y))
			// TODO(mygo 1.0): .FontWeight(weight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontWeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text("专注计时").Style(s.Font("Noto Sans SC"), s.FontSize(48), s.FontWeight(s.Weight(weight)), s.SingleLine(true), s.TextColor(s.RGB(0, 0, 0)), s.Position(s.Absolute), s.Left(260), s.Top(y))
		}
	}
	tt := ui.NewTester(view, 540, 4*70+40)
	tt.Frame()
	img := tt.Image()
	digits := make([]int, len(weights))
	cjk := make([]int, len(weights))
	for i := range weights {
		y0, y1 := 10+i*70, 10+(i+1)*70
		digits[i] = countInkInBand(img, 10, y0, 220, y1)
		cjk[i] = countInkInBand(img, 240, y0, 520, y1)
	}
	for i := 1; i < len(weights); i++ {
		if digits[i] <= digits[i-1] {
			t.Fatalf("Google Sans Flex weight %d ink %d is not heavier than %d ink %d: %v",
				weights[i], digits[i], weights[i-1], digits[i-1], digits)
		}
		if cjk[i] <= cjk[i-1] {
			t.Fatalf("Noto Sans SC weight %d ink %d is not heavier than %d ink %d: %v",
				weights[i], cjk[i], weights[i-1], cjk[i-1], cjk)
		}
	}
	// Heading weight 600 must be visibly heavier than regular, not just present.
	if digits[2] < digits[0]+digits[0]/10 {
		t.Fatalf("600 digit ink %d is too close to 400 ink %d", digits[2], digits[0])
	}
	if cjk[2] < cjk[0]+cjk[0]/10 {
		t.Fatalf("600 CJK ink %d is too close to 400 ink %d", cjk[2], cjk[0])
	}
}

// TestShell60SegoeUIVariableAndClamps 验证 Windows 系统 Segoe UI Variable 注册、
// 400/500/600 字重差异、最小字号 12 DIP 钳位及 CJK/UI 最大字重 600 钳位。
func TestShell60SegoeUIVariableAndClamps(t *testing.T) {
	if clampSize60(9) != 12 || clampSize60(11.5) != 12 || clampSize60(13) != 13 {
		t.Fatalf("unexpected clampSize60 results")
	}
	if clampWeight60(700) != 600 || clampWeight60(600) != 600 || clampWeight60(400) != 400 {
		t.Fatalf("unexpected clampWeight60 results")
	}
	RegisterFonts()
	weights := []int{400, 500, 600}
	view := func() {
		ui.Box().Style(s.Width(s.Fill), s.Height(s.Fill), s.Background(s.RGB(255, 255, 255)))
		for i, weight := range weights {
			y := float32(16 + i*70)
			// TODO(mygo 1.0): .FontWeight(weight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontWeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text("18:42").Style(s.Font(UIFont), s.FontFeatures("tnum"), s.FontSize(48), s.FontWeight(s.Weight(weight)), s.SingleLine(true), s.TextColor(s.RGB(0, 0, 0)), s.Position(s.Absolute), s.Left(24), s.Top(y))
			// TODO(mygo 1.0): .FontWeight(weight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontWeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text("点屿 12月2日").Style(s.Font(textFamily60("点屿 12月2日")), s.FontFeatures("tnum"), s.FontSize(32), s.FontWeight(s.Weight(weight)), s.SingleLine(true), s.TextColor(s.RGB(0, 0, 0)), s.Position(s.Absolute), s.Left(220), s.Top(y))
		}
	}
	tt := ui.NewTester(view, 540, 3*70+40)
	tt.Frame()
	img := tt.Image()
	digits := make([]int, len(weights))
	mixed := make([]int, len(weights))
	for i := range weights {
		y0, y1 := 10+i*70, 10+(i+1)*70
		digits[i] = countInkInBand(img, 10, y0, 200, y1)
		mixed[i] = countInkInBand(img, 205, y0, 520, y1)
	}
	if digits[0] == 0 || mixed[0] == 0 {
		t.Fatalf("expected non-empty ink for Segoe UI Variable / mixed CJK: digits=%v mixed=%v", digits, mixed)
	}
	if digits[2] <= digits[0] || mixed[2] <= mixed[0] {
		t.Fatalf("weight 600 not heavier than 400: digits=%v mixed=%v", digits, mixed)
	}
}
