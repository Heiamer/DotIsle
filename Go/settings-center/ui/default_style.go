// Geometry and minimalist architectural glass surfaces.
package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/i18n"
	"github.com/egoist/mygo/ui"
)

const (
	UIFont                = "Segoe UI Variable, Segoe UI Variable Text, Segoe UI, Noto Sans SC, Microsoft YaHei UI, sans-serif"
	CardRadius    float32 = 24
	FieldRadius   float32 = 12
	ButtonRadius  float32 = 20
	OverlayRadius float32 = 24
)

// surfaceStyle 将常规控件、小卡片与文本框统一为 ColorOS 17 (suqi8/coui) 零阴影分层表面。
func surfaceStyle(e *ui.Element, p *Palette, rgb uint32, radius float32) {
	e.Radius(radius).NoShadow()
	if p != nil && p.HighContrast {
		e.Background(Col(rgb)).Border(1, Col(p.Scheme.Outline))
		return
	}
	if p == nil || !p.Dark {
		fill := Col(rgb)
		if rgb == 0xFFFFFF || rgb == 0xFCFCFD || (p != nil && rgb == p.Scheme.Container) {
			fill = Col(0xFFFFFF)
		}
		e.Background(fill).Border(1, AlphaCol(0x000000, 0.05))
	} else {
		fill := Col(rgb)
		if p != nil && rgb == p.Scheme.Container {
			fill = Col(0x1A1A1A)
		}
		e.Background(fill).Border(1, AlphaCol(0xFFFFFF, 0.13))
	}
}

// overlayStyle 为弹窗、悬浮面板提供 ColorOS 17 (suqi8/coui) 洁净浮层表面（浅 #FFFFFF / 深 #1E1E1E）。
func overlayStyle(e *ui.Element, p *Palette) {
	e.Radius(OverlayRadius).NoShadow()
	elevationStyle(e, p, elevationDialog)
	if p != nil && p.HighContrast {
		e.Background(Col(p.Scheme.Container)).Border(1, Col(p.Scheme.Outline))
		return
	}
	if p != nil && p.Dark {
		e.Background(Col(0x1E1E1E)).Border(1, AlphaCol(0xFFFFFF, 0.14))
	} else {
		e.Background(Col(0xFFFFFF)).Border(1, AlphaCol(0x000000, 0.06))
	}
}

// Setup forms sit over a busy overview. Keep the glass edge and elevation,
// but do not let underlying widgets bleed through required form fields.
func setupDialogStyle(e *ui.Element, p *Palette) {
	overlayStyle(e, p)
	if p.HighContrast {
		return
	}
	fill := uint32(0xFAFAFA)
	if p.Dark {
		fill = 0x1E1E1E
	}
	e.Background(Col(fill))
}

func fieldStyle(e *ui.Element, p *Palette) {
	e.Radius(FieldRadius).NoShadow()
	if p != nil && p.HighContrast {
		e.Background(Col(p.Scheme.Container)).Border(1, Col(p.Scheme.Outline))
	} else if p != nil && p.Dark {
		e.Background(Col(0x242426)).Border(1, AlphaCol(0xFFFFFF, 0.10))
	} else {
		e.Background(Col(0xF0F1F2)).Border(0, ui.Transparent)
	}
	e.Font(UIFont).FontSize(14).TextColor(Col(p.Scheme.OnSurface)).
		FocusRingColor(Col(p.Scheme.Primary)).FocusRingOffset(2)
}

// sliderVisual 绘制 ColorOS 17 COUISeekBar：18px 粗胶囊轨道 + 品牌色圆润填充轨 + 按压微放大反馈。
func sliderVisual(c *ui.Context, p *Palette, w, h float32, fraction float64, enabled, pressed bool) {
	s := &p.Scheme
	trackFill := Col(s.High)
	fillRGB := s.Primary
	if !p.HighContrast {
		if p.Dark {
			trackFill = Col(0x242426)
		} else {
			trackFill = Col(0xE6E8EC)
		}
	}
	fillCol := Col(fillRGB)
	if !enabled {
		trackFill = AlphaCol(s.SecondaryContainer, .45)
		fillCol = AlphaCol(fillRGB, .40)
	}
	frac := float32(clamp01(fraction))
	trackH := min(h, float32(18))
	if pressed {
		trackH = min(h, float32(20))
	}
	trackR := trackH / 2
	trackY := (h - trackH) / 2
	ui.Box(c).Absolute().Left(0).Top(trackY).Width(w).Height(trackH).Radius(trackR).Background(trackFill).IgnoreInput(true)
	if frac > 0.001 {
		fillW := max(trackH, w*frac)
		if fillW > w {
			fillW = w
		}
		ui.Box(c).Absolute().Left(0).Top(trackY).Width(fillW).Height(trackH).Radius(trackR).Background(fillCol).IgnoreInput(true)
		dotSz := max(float32(6), trackH-10)
		dotX := max(float32(4), fillW-dotSz-4)
		ui.Box(c).Absolute().Left(dotX).Top(trackY + (trackH-dotSz)/2).Width(dotSz).Height(dotSz).Radius(dotSz / 2).
			Background(AlphaCol(0xFFFFFF, 0.92)).IgnoreInput(true)
	}
}

// Segmented 使用极简液态无彩色分段胶囊；同页多个同选项控件会自动按坐标隔离状态。
func Segmented(c *ui.Context, p *Palette, x, y, w float32, labels []string, selected int, onPick func(int)) {
	SegmentedKeyed(c, p, fmt.Sprintf("%.0f-%.0f-%s", x, y, strings.Join(labels, "|")), x, y, w, labels, selected, onPick)
}

// SegmentedKeyed 使用 ColorOS 17 零阴影胶囊分段控件；同页多个同选项控件会自动按 ID 隔离状态。
func SegmentedKeyed(c *ui.Context, p *Palette, id string, x, y, w float32, labels []string, selected int, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	s := &p.Scheme
	segKey := id
	if segKey == "" {
		segKey = strings.Join(labels, "|")
	}
	track := ui.Box(c.Key("seg-" + segKey)).Absolute().Left(x).Top(y).Width(w).Height(40).Radius(20).NoShadow()
	if p.HighContrast {
		track.Background(Col(s.SecondaryContainer)).Border(1, Col(s.Outline))
	} else if p.Dark {
		track.Background(Col(0x1A1A1A)).Border(1, AlphaCol(0xFFFFFF, 0.10))
	} else {
		track.Background(Col(0xE5E7EB))
	}
	track.Children(func() {
		tw := (w - 8) / float32(len(labels))
		if selected >= 0 && selected < len(labels) {
			marker := ui.Box(c.Key("seg-marker-" + segKey)).Absolute().Left(4).Top(4).Width(tw).Height(32).Radius(16).NoShadow().IgnoreInput(true)
			if p.HighContrast {
				marker.Background(Col(s.Container)).Border(1, Col(s.Outline))
			} else if !p.Dark {
				marker.Background(Col(0xFFFFFF))
			} else {
				marker.Background(Col(0x2C2C2E))
			}
			marker.Translate(appSpringValue(c, marker, "segment-x", float32(selected)*tw, motionSettle, p.ReducedMotion), 0)
		}
		for i, rawLabel := range labels {
			label := i18n.Tr(rawLabel)
			fg := s.OnSurfaceVariant
			weight := 400
			if i == selected {
				fg = s.OnSurface
				weight = 600
			}
			tab := ui.ButtonBase(c.Key(fmt.Sprintf("seg-tab-%s-%d", segKey, i))).Absolute().Left(4 + float32(i)*tw).Top(4).Width(tw).Height(32).
				Radius(16).Background(ui.Transparent).Justify(ui.Center).AlignItems(ui.Center).Label(label).Cursor(ui.CursorPointer)
			if i != selected && tab.Hovered() {
				if p.Dark {
					tab.Background(AlphaCol(0xFFFFFF, 0.06))
				} else {
					tab.Background(AlphaCol(0x0F172A, 0.05))
				}
			}
			pressMotion(c, p, &tab, true)
			if tab.Clicked() && onPick != nil {
				onPick(i)
			}
			tab.Children(func() {
				ui.Text(c, label).Font(textFamily(label)).FontSize(14).FontWeight(weight).TextColor(Col(fg)).SingleLine()
			})
		}
	})
}
