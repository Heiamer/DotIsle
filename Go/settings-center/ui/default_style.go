// Geometry and minimalist architectural glass surfaces.
package ui

import (
	"fmt"
	"strings"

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

// surfaceStyle 将常规控件、小卡片与文本框统一为极简无彩色超白/哑光黑玻璃。
func surfaceStyle(e *ui.Element, p *Palette, rgb uint32, radius float32) {
	e.Style(style.Radius(radius), style.Shadow(style.BoxShadow{}))
	level := elevationControl
	if radius >= 20 {
		level = elevationCard
	}
	elevationStyle(e, p, level)
	if p != nil && p.HighContrast {
		e.Style(style.Background(Col(rgb)), style.BorderWidth(1), style.BorderColor(Col(p.Scheme.Outline)))
		return
	}
	fill := AlphaCol(rgb, 0.86)
	if p == nil || !p.Dark {
		if rgb == 0xFFFFFF || rgb == 0xFCFCFD || (p != nil && rgb == p.Scheme.Container) {
			fill = AlphaCol(0xFFFFFF, 0.86)
		}
		e.Style(
			style.Background(fill),
			style.BorderWidth(1),
			style.BorderColor(AlphaCol(0xFFFFFF, 0.85)),
			ui.BorderGradient(opticalFresnelConic(false)),
			style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 0, Spread: 0, Color: AlphaCol(0xFFFFFF, 0.96), Inset: true}),
		)
	} else {
		if p != nil && rgb == p.Scheme.Container {
			fill = AlphaCol(0x17191E, 0.80)
		}
		e.Style(
			style.Background(fill),
			style.BorderWidth(1),
			style.BorderColor(AlphaCol(0xFFFFFF, 0.14)),
			ui.BorderGradient(opticalFresnelConic(true)),
			style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 0, Spread: 0, Color: AlphaCol(0xFFFFFF, 0.14), Inset: true}),
		)
	}
}

// overlayStyle 为弹窗、悬浮面板提供高对比极简建筑玻璃表面。
func overlayStyle(e *ui.Element, p *Palette) {
	e.Style(style.Radius(OverlayRadius), style.Shadow(style.BoxShadow{}))
	elevationStyle(e, p, elevationDialog)
	if p != nil && p.HighContrast {
		e.Style(style.Background(Col(p.Scheme.Container)), style.BorderWidth(1), style.BorderColor(Col(p.Scheme.Outline)))
		return
	}
	dark := p != nil && p.Dark
	e.Style(
		style.Background(opticalOverlayFill(p)),
		style.BorderWidth(1),
		style.BorderColor(AlphaCol(0xFFFFFF, 0.85)),
		ui.BorderGradient(opticalFresnelConic(dark)),
	)
	if dark {
		e.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 0, Spread: 0, Color: AlphaCol(0xFFFFFF, 0.18), Inset: true}))
	} else {
		e.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 0, Spread: 0, Color: AlphaCol(0xFFFFFF, 0.96), Inset: true}))
	}
}

// Setup forms sit over a busy overview. Keep the glass edge and elevation,
// but do not let underlying widgets bleed through required form fields.
func setupDialogStyle(e *ui.Element, p *Palette) {
	overlayStyle(e, p)
	if p.HighContrast {
		return
	}
	fill := uint32(0xF6F7FA)
	if p.Dark {
		fill = 0x15171D
	}
	e.Style(style.Background(Col(fill)))
}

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

// Segmented 使用极简液态无彩色分段胶囊；同页多个同选项控件会自动按坐标隔离状态。
func Segmented(p *Palette, x, y, w float32, labels []string, selected int, onPick func(int)) {
	SegmentedKeyed(p, fmt.Sprintf("%.0f-%.0f-%s", x, y, strings.Join(labels, "|")), x, y, w, labels, selected, onPick)
}

// SegmentedKeyed 允许显式传入唯一 ID 隔离外轨、滑块和每个选项按钮，彻底避免同页多个相同选项分段控件串位或点击失效。
func SegmentedKeyed(p *Palette, id string, x, y, w float32, labels []string, selected int, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	s := &p.Scheme
	segKey := id
	if segKey == "" {
		segKey = strings.Join(labels, "|")
	}
	// 严格对齐 ItosEO/COUI-Kit CouiSegmentedControlDefaults:
	// height=40dp, padding=4dp, containerColor=#0F000000/#1FFFFFFF, indicatorColor=#B2FFFFFF/#33FFFFFF
	track := ui.Box().Key("seg-"+segKey).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(32), style.Radius(FieldRadius))
	if p.HighContrast {
		track.Style(style.Background(Col(s.SecondaryContainer))).Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
	} else if p.Dark {
		track.Style(style.Background(Col(0x1C1C20)), style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, 0.08)))
	} else {
		track.Style(style.Background(Col(0xEAEAEF)), style.BorderWidth(1), style.BorderColor(AlphaCol(0x111114, 0.08)))
	}
	track.Children(func() {
		tw := (w - 4) / float32(len(labels))
		if selected >= 0 && selected < len(labels) {
			marker := ui.Box().Key("seg-marker-"+segKey).Style(style.Position(style.Absolute), style.Left(2), style.Top(2), style.Width(tw), style.Height(28), style.Radius(4)).IgnoreInput(true)
			if p.HighContrast {
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				marker.Style(style.Background(Col(s.Container))).Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
			} else if !p.Dark {
				// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				marker.Style(style.Background(AlphaCol(0xFFFFFF, 0.92))).Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, 0.08)}))
			} else {
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				marker.Style(style.Background(AlphaCol(0xFFFFFF, 0.20)))
			}
			// TODO(mygo 1.0): transforms are attributes in 1.0 (s.X, s.Y, s.Scale, s.Rotate…, or s.Pose(s.Transform{…})), animated with ui.Animate(…); ui.Transforms([]s.Transform{…}) composes them in the order given, as the calls did
			marker.Style(style.X(appSpringValue(marker, "segment-x", float32(selected)*tw, motionSettle, p.ReducedMotion)), style.Y(0))
		}
		for i, label := range labels {
			bg, fg := style.Transparent, s.OnSurfaceVariant
			if i == selected {
				fg = s.OnSurface
			}
			// TODO(mygo 1.0): .Left(4 + float32(i)*tw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			tab := ui.ButtonBase().Key(fmt.Sprintf("seg-tab-%s-%d", segKey, i)).Style(style.Position(style.Absolute), style.Left(4+float32(i)*tw), style.Top(4), style.Width(tw), style.Height(32), style.Radius(16), style.Background(bg), style.Justify(style.Center), style.Align(style.Center), style.Cursor(style.CursorPointer)).Label(label)
			hoverLayer(&tab, bg, s.OnSurface, true)
			if onPick != nil {
				idx := i
				tab.OnClick(wrapClick(func() { onPick(idx) }))
			}
			tab.Children(func() {
				ui.Text(label).Style(style.Font(textFamily(label)), style.FontSize(14), style.FontWeight(500), style.TextColor(Col(fg)), style.SingleLine(true))
			})
		}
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
