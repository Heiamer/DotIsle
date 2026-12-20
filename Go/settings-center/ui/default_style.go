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
	CardRadius    float32 = 20
	FieldRadius   float32 = 12
	ButtonRadius  float32 = 20
	OverlayRadius float32 = 20
)

// surfaceStyle 将常规控件、小卡片与文本框统一为 ColorOS 17 零阴影分层表面。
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
			fill = Col(0x1C1C1E)
		}
		e.Background(fill).Border(1, AlphaCol(0xFFFFFF, 0.13))
	}
}

// overlayStyle 为弹窗、悬浮面板提供高对比极简建筑玻璃表面。
func overlayStyle(e *ui.Element, p *Palette) {
	e.Radius(OverlayRadius).NoShadow()
	elevationStyle(e, p, elevationDialog)
	if p != nil && p.HighContrast {
		e.Background(Col(p.Scheme.Container)).Border(1, Col(p.Scheme.Outline))
		return
	}
	dark := p != nil && p.Dark
	e.Background(opticalOverlayFill(p)).
		Border(1, AlphaCol(0xFFFFFF, 0.85)).
		BorderConicGradient(opticalFresnelConic(dark))
	if dark {
		e.InsetShadow(0, 1, 0, 0, AlphaCol(0xFFFFFF, 0.18))
	} else {
		e.InsetShadow(0, 1, 0, 0, AlphaCol(0xFFFFFF, 0.96))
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
	e.Background(Col(fill))
}

func fieldStyle(e *ui.Element, p *Palette) {
	surfaceStyle(e, p, p.Scheme.Container, FieldRadius)
	e.Font(UIFont).FontSize(14).TextColor(Col(p.Scheme.OnSurface)).
		FocusRingColor(Col(p.Scheme.OnSurface)).FocusRingOffset(2)
}

// sliderVisual 绘制 ColorOS 17 COUISeekBar：18px 粗胶囊轨道 + 品牌色圆润填充轨 + 按压微放大反馈。
func sliderVisual(c *ui.Context, p *Palette, w, h float32, fraction float64, enabled, pressed bool) {
	s := &p.Scheme
	trackFill := Col(s.High)
	fillRGB := s.Primary
	if !p.HighContrast {
		if p.Dark {
			trackFill = Col(0x262629)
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

// SegmentedKeyed 允许显式传入唯一 ID 隔离外轨、滑块和每个选项按钮，彻底避免同页多个相同选项分段控件串位或点击失效。
func SegmentedKeyed(c *ui.Context, p *Palette, id string, x, y, w float32, labels []string, selected int, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	s := &p.Scheme
	segKey := id
	if segKey == "" {
		segKey = strings.Join(labels, "|")
	}
	track := ui.Box(c).Key("seg-" + segKey).Absolute().Left(x).Top(y).Width(w).Height(40).Radius(20)
	var borderCol ui.Color
	if p.HighContrast {
		track.Background(Col(s.SecondaryContainer))
		borderCol = Col(s.Outline)
	} else if p.Dark {
		track.Background(AlphaCol(0xFFFFFF, 0.06)).
			InsetShadow(0, 1, 2, 0, AlphaCol(0x000000, 0.20))
		borderCol = AlphaCol(0xFFFFFF, 0.09)
	} else {
		track.Background(AlphaCol(0x111827, 0.048)).
			InsetShadow(0, 1, 2, 0, AlphaCol(0x111827, 0.04))
		borderCol = AlphaCol(0xFFFFFF, 0.72)
	}
	track.Children(func() {
		ui.Box(c).Absolute().Fill().Radius(20).Border(1, borderCol).IgnoreInput(true)
		tw := (w - 8) / float32(len(labels))
		if selected >= 0 && selected < len(labels) {
			marker := ui.Box(c).Key("seg-marker-" + segKey).Absolute().Left(4).Top(4).Width(tw).Height(32).Radius(16).IgnoreInput(true)
			if p.HighContrast {
				marker.Background(Col(s.Container)).Border(1, Col(s.Outline))
			} else if !p.Dark {
				marker.Background(Col(0xFFFFFF)).Shadow(0, 1, 3, 0, AlphaCol(0x111827, 0.10))
			} else {
				marker.Background(AlphaCol(0xFFFFFF, 0.15)).Shadow(0, 1, 3, 0, AlphaCol(0x000000, 0.24))
			}
			marker.Translate(appSpringValue(c, marker, "segment-x", float32(selected)*tw, motionSettle, p.ReducedMotion), 0)
		}
		for i, rawLabel := range labels {
			label := i18n.Tr(rawLabel)
			bg, fg := ui.Transparent, s.OnSurfaceVariant
			if i == selected {
				fg = s.OnSurface
			}
			tab := ui.ButtonBase(c).Key(fmt.Sprintf("seg-tab-%s-%d", segKey, i)).Absolute().Left(4 + float32(i)*tw).Top(4).Width(tw).Height(32).
				Radius(16).Background(bg).Justify(ui.Center).AlignItems(ui.Center).Label(label).Cursor(ui.CursorPointer)
			hoverLayer(&tab, bg, s.OnSurface, true)
			if tab.Clicked() && onPick != nil {
				onPick(i)
			}
			tab.Children(func() {
				ui.Text(c, label).Font(textFamily(label)).FontSize(14).FontWeight(500).TextColor(Col(fg)).SingleLine()
			})
		}
	})
}
