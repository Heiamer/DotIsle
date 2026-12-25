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

func koreSeekVisual(p *Palette, w, h float32, fraction float64, enabled, pressed bool) {
	progressLine(p, 0, (h-5)/2, w, fraction)
}
