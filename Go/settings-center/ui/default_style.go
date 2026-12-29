// Geometry and minimalist architectural glass surfaces.
package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/ui/core"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	UIFont                = "Segoe UI Variable, Segoe UI Variable Text, Segoe UI, Noto Sans SC, Microsoft YaHei UI, sans-serif"
	CardRadius    float32 = 10
	FieldRadius   float32 = 6
	ButtonRadius  float32 = 6
	OverlayRadius float32 = 12
)

// surfaceStyle 将常规控件、小卡片与文本框统一为实色底 + 发丝边。
func surfaceStyle(e *ui.Element, p *Palette, rgb uint32, radius float32) {
	flatSurface60(e, p, rgb, radius)
	if radius >= 20 {
		elevationStyle(e, p, elevationCard)
	}
}

func flatSurface60(e *ui.Element, p *Palette, rgb uint32, radius float32) {
	if radius >= 12 {
		radius = CardRadius
	}
	e.Style(style.Radius(radius), style.Background(Col(rgb)), style.BorderWidth(1), style.BorderColor(flatBorder60(p)), style.Shadow(style.BoxShadow{}))
}

func flatBorder60(p *Palette) style.Color {
	switch {
	case p != nil && p.HighContrast:
		return Col(p.Scheme.Outline)
	case p != nil && p.Dark:
		return AlphaCol(0xFFFFFF, 0.095)
	}
	return AlphaCol(0x18181B, 0.115)
}

// overlayStyle 为弹窗、悬浮面板提供实色表面与唯一的大投影。
func overlayStyle(e *ui.Element, p *Palette) {
	flatSurface60(e, p, p.Scheme.Container, OverlayRadius)
	e.Style(style.Radius(OverlayRadius))
	elevationStyle(e, p, elevationDialog)
}

func setupDialogStyle(e *ui.Element, p *Palette) { overlayStyle(e, p) }

func fieldStyle(e *ui.Element, p *Palette) {
	surfaceStyle(e, p, p.Scheme.Container, FieldRadius)
	e.Style(style.Font(UIFont), style.FontSize(14), style.TextColor(Col(p.Scheme.OnSurface))).
		FocusRingColor(Col(p.Scheme.OnSurface)).FocusRingOffset(2)
}

// sliderVisual 精密工业细轨滑块：4px 细腻轨道 + 暖金/主题强调填充 + 14px 实心旋钮。
func sliderVisual(p *Palette, w, h float32, fraction float64, enabled, pressed bool) {
	s := &p.Scheme
	trackFill := AlphaCol(0x111114, 0.14)
	fillRGB := s.Primary
	if p.Dark {
		trackFill = AlphaCol(0xFFFFFF, 0.12)
	}
	if p.HighContrast {
		trackFill = Col(s.SecondaryContainer)
		fillRGB = s.Primary
	}
	fillCol := Col(fillRGB)
	if !enabled {
		trackFill = AlphaCol(s.SecondaryContainer, .45)
		fillCol = AlphaCol(fillRGB, .40)
	}
	const trackH float32 = 4
	trackY := (h - trackH) / 2
	frac := float32(clamp01(fraction))
	dotSize := float32(14)
	if pressed {
		dotSize = 16
	}
	fillW := max(trackH, w*frac)
	kx := clampF32(w*frac-dotSize/2, 0, max(0, w-dotSize))

	track := ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(trackY), style.Width(w), style.Height(trackH), style.Radius(2), style.Background(trackFill))
	if p.HighContrast {
		track.Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(trackY), style.Width(fillW), style.Height(trackH), style.Radius(2), style.Background(fillCol))

	knob := ui.Box().Style(style.Position(style.Absolute), style.Left(kx), style.Top((h-dotSize)/2), style.Width(dotSize), style.Height(dotSize), style.Radius(dotSize/2), style.Background(Col(s.OnPrimary)), style.BorderWidth(1.5), style.BorderColor(Col(fillRGB)))
	if !p.HighContrast {
		knob.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, .30)}))
	}
}

// sliderVisualReactive 为 MyGo v1.0 保留模式滑块提供细粒度信号绑定渲染，
// 直接订阅 fracSig 与 pressedSig，拖动与键盘微调时轨道填充与圆柄即时跟手。
func sliderVisualReactive(p *Palette, w, h float32, fracSig *ui.Signal[float64], pressedSig *ui.Signal[bool], enabled bool) {
	s := &p.Scheme
	trackFill := AlphaCol(0x111114, 0.14)
	fillRGB := s.Primary
	if p.Dark {
		trackFill = AlphaCol(0xFFFFFF, 0.12)
	}
	if p.HighContrast {
		trackFill = Col(s.SecondaryContainer)
		fillRGB = s.Primary
	}
	fillCol := Col(fillRGB)
	if !enabled {
		trackFill = AlphaCol(s.SecondaryContainer, .45)
		fillCol = AlphaCol(fillRGB, .40)
	}
	const trackH float32 = 4
	trackY := (h - trackH) / 2
	readPressed := func() bool {
		return pressedSig != nil && pressedSig.Get()
	}

	track := ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(trackY), style.Width(w), style.Height(trackH), style.Radius(2), style.Background(trackFill)).IgnoreInput(true)
	if p.HighContrast {
		track.Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
	}
	ui.Box().Style(
		style.Position(style.Absolute),
		style.Left(0),
		style.Top(trackY),
		style.Width(func() float32 {
			return core.ComputeSliderVisualMetrics(w, trackH, fracSig.Get(), readPressed()).FillWidth
		}),
		style.Height(trackH),
		style.Radius(2),
		style.Background(fillCol),
	).IgnoreInput(true)

	knob := ui.Box().Style(
		style.Position(style.Absolute),
		style.Left(func() float32 {
			return core.ComputeSliderVisualMetrics(w, trackH, fracSig.Get(), readPressed()).KnobX
		}),
		style.Top(func() float32 {
			dot := core.ComputeSliderVisualMetrics(w, trackH, fracSig.Get(), readPressed()).DotSize
			return (h - dot) / 2
		}),
		style.Width(func() float32 {
			return core.ComputeSliderVisualMetrics(w, trackH, fracSig.Get(), readPressed()).DotSize
		}),
		style.Height(func() float32 {
			return core.ComputeSliderVisualMetrics(w, trackH, fracSig.Get(), readPressed()).DotSize
		}),
		style.Radius(func() float32 {
			return core.ComputeSliderVisualMetrics(w, trackH, fracSig.Get(), readPressed()).DotSize / 2
		}),
		style.Background(Col(s.OnPrimary)),
		style.BorderWidth(1.5),
		style.BorderColor(Col(fillRGB)),
	).IgnoreInput(true)
	if !p.HighContrast {
		knob.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, .30)}))
	}
}

// Segmented 使用极简液态无彩色分段胶囊；同页多个同选项控件会自动按坐标隔离状态。
func Segmented(p *Palette, x, y, w float32, labels []string, selected int, onPick func(int)) {
	SegmentedKeyed(p, fmt.Sprintf("%.0f-%.0f-%s", x, y, strings.Join(labels, "|")), x, y, w, labels, selected, onPick)
}

// SegmentedKeyed is segmented60 for views that only hold a Palette.
func SegmentedKeyed(p *Palette, id string, x, y, w float32, labels []string, selected int, onPick func(int)) {
	t := theme60(p)
	if id == "" {
		id = strings.Join(labels, "|")
	}
	ui.Box().Key("seg-"+id).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(34)).Children(func() {
		segmented60(&t, labels, 0, 0, w, 34, selected, onPick)
	})
}

func CheckControl(p *Palette, label string, x, y float32, selected bool, onClick func()) {
	s := &p.Scheme
	hit := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(36), style.Height(36), style.Radius(12), style.Cursor(style.CursorPointer)).Label(label)
	if onClick != nil {
		hit.OnClick(wrapClick(onClick))
	}
	hit.Children(func() {
		box := ui.Box().Style(style.Position(style.Absolute), style.Left(10), style.Top(10), style.Width(16), style.Height(16), style.Radius(6))
		surfaceStyle(&box, p, s.Container, 6)
		checkFG := s.OnPrimary
		if selected {
			if p.HighContrast {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				box.Style(style.Background(Col(s.Primary)))
			} else if p.Dark {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				box.Style(style.Background(Col(0xF3F4F6)))
				checkFG = 0x111316
			} else {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				box.Style(style.Background(Col(0x16181D)))
				checkFG = 0xFFFFFF
			}
		} else {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			box.Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
		}
		box.Children(func() {
			if selected {
				// TODO(mygo 1.0): .TextColor(Col(checkFG)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Icon(Symbol("check")).Style(style.FontSize(11), style.TextColor(Col(checkFG)), style.Position(style.Absolute), style.Left(2.5), style.Top(2.5))
			}
		})
	})
}
