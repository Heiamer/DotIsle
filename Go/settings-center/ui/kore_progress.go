package ui

import (
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	// Kore ProgressIndicator: minimalist monochrome track & active fill.
)

func progressLine(p *Palette, x, y, w float32, fraction float64) {
	track := AlphaCol(0x111827, 0.09)
	fill := Col(0x16181D)
	if p != nil && p.Dark {
		track = AlphaCol(0xFFFFFF, 0.14)
		fill = Col(0xF3F4F6)
	}
	if p != nil && p.HighContrast {
		track = Col(mix(p.Scheme.Container, p.Scheme.OnSurface, .15))
		fill = Col(p.Scheme.Primary)
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(5), s.Radius(2.5), s.Background(track)).IgnoreInput(true)
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w*float32(clamp01(fraction))), s.Height(5), s.Radius(2.5), s.Background(fill)).IgnoreInput(true)
}

func koreSeekVisual(p *Palette, w, h float32, fracSig *ui.Signal[float64], pressedSig *ui.Signal[bool], enabled bool) {
	track := AlphaCol(0x111827, 0.09)
	fill := Col(0x16181D)
	if p != nil && p.Dark {
		track = AlphaCol(0xFFFFFF, 0.14)
		fill = Col(0xF3F4F6)
	}
	if p != nil && p.HighContrast {
		track = Col(mix(p.Scheme.Container, p.Scheme.OnSurface, .15))
		fill = Col(p.Scheme.Primary)
	}
	if !enabled {
		track = AlphaCol(0x111827, 0.05)
		fill = AlphaCol(0x16181D, 0.35)
		if p != nil && p.Dark {
			track = AlphaCol(0xFFFFFF, 0.08)
			fill = AlphaCol(0xF3F4F6, 0.35)
		}
	}
	y := (h - 5) / 2
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(y), s.Width(w), s.Height(5), s.Radius(2.5), s.Background(track)).IgnoreInput(true)
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(0), s.Top(y),
		s.Width(func() float32 {
			if fracSig == nil {
				return 0
			}
			return w * float32(clamp01(fracSig.Get()))
		}),
		s.Height(func() float32 {
			if pressedSig != nil && pressedSig.Get() {
				return 6
			}
			return 5
		}),
		s.Radius(2.5), s.Background(fill),
	).IgnoreInput(true)
}
