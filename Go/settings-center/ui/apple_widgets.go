package ui

import (
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"math"
)

func appleWidgetSurface(p *Palette, r overviewRect) {
	// macOS 15 Sequoia 自由曲率玻璃卡片（22px 连续圆角 + 顶部微亮高光描边）
	// TODO(mygo 1.0): .Left(r.x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(r.y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(r.w) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Height(r.h) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	card := ui.Box().Style(s.Position(s.Absolute), s.Left(r.x), s.Top(r.y), s.Width(r.w), s.Height(r.h))
	continuousCardStyle(&card, p, p.Scheme.Container, 22)
}

func widgetCircle(x, y, size float32, fraction float64, ink, track uint32) {
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
		stroke := float32(5)
		radius := (r.W - stroke) / 2
		for i, amount := range []float64{1, clamp01(fraction)} {
			if amount <= 0 {
				continue
			}
			color := track
			if i == 1 {
				color = ink
			}
			var path ui.Path
			steps := int(math.Ceil(80 * amount))
			for step := 0; step <= steps; step++ {
				a := -math.Pi/2 + 2*math.Pi*amount*float64(step)/float64(steps)
				xx := r.X + r.W/2 + float32(math.Cos(a))*radius
				yy := r.Y + r.H/2 + float32(math.Sin(a))*radius
				if step == 0 {
					path.MoveTo(xx, yy)
				} else {
					path.LineTo(xx, yy)
				}
			}
			pc.StrokePath(&path, stroke, Col(color))
		}
	})
}

func widgetTextAction(p *Palette, label, text string, x, y, w float32, action func()) {
	button := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(32), s.Radius(10), s.Cursor(s.CursorPointer)).Label(label)
	hovered := ui.NewSignal(false)
	button.OnHover(func(in bool) { hovered.Set(in) })
	ink := p.Scheme.OnSurfaceVariant
	if p.HighContrast {
		ink = p.Scheme.Primary
	}
	hoverLayer(&button, s.Transparent, p.Scheme.OnSurface, true)
	button.OnClick(func() {
		action()
	})
	button.Children(func() {
		lbl := Label(text, 0, 6, 12, ink, true, w-4)
		if !p.HighContrast {
			lbl.Style(s.TextColor(func() s.Color {
				if hovered.Get() {
					return Col(p.Scheme.OnSurface)
				}
				return Col(p.Scheme.OnSurfaceVariant)
			}))
		}
	})
}

func widgetCheck(p *Palette, label string, x, y float32, action func()) {
	button := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(32), s.Height(36), s.Radius(16), s.Cursor(s.CursorPointer)).Label(label)
	hoverLayer(&button, s.Transparent, p.Scheme.Primary, true)
	button.OnClick(func() {
		action()
	})
	button.Children(func() {
		// TODO(mygo 1.0): .Border(Col(p.Scheme.Outline)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(6), s.Top(8), s.Width(20), s.Height(20), s.Radius(10), s.BorderWidth(1.5), s.BorderColor(Col(p.Scheme.Outline)))
	})
}
