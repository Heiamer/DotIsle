package ui

import (
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type overviewRect struct {
	key        string
	x, y, w, h float32
}

func appleWidgetSurface(p *Palette, r overviewRect) {
	// macOS 15 Sequoia 自由曲率玻璃卡片（22px 连续圆角 + 顶部微亮高光描边）
	// TODO(mygo 1.0): .Left(r.x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(r.y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(r.w) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Height(r.h) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	card := ui.Box().Style(s.Position(s.Absolute), s.Left(r.x), s.Top(r.y), s.Width(r.w), s.Height(r.h))
	continuousCardStyle(&card, p, p.Scheme.Container, 22)
}
