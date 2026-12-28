// Neo-Swiss 印刷网格 × Kimi 字符抖动矩阵版「关于与更新」页面。
// 严格遵循纯色基座、1px hairline 细边线、零渐变、零神秘小字与 4×4 Bayer 有序抖动规范。
package ui

import (
	"fmt"
	"math"
	"time"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// 4×4 Bayer 有序抖动阈值矩阵（归一化到 [-0.5, 0.5]）。
var aboutBayer4x4 = [4][4]float64{
	{0.0/16.0 - 0.5, 8.0/16.0 - 0.5, 2.0/16.0 - 0.5, 10.0/16.0 - 0.5},
	{12.0/16.0 - 0.5, 4.0/16.0 - 0.5, 14.0/16.0 - 0.5, 6.0/16.0 - 0.5},
	{3.0/16.0 - 0.5, 11.0/16.0 - 0.5, 1.0/16.0 - 0.5, 9.0/16.0 - 0.5},
	{15.0/16.0 - 0.5, 7.0/16.0 - 0.5, 13.0/16.0 - 0.5, 5.0/16.0 - 0.5},
}

// aboutMatrixState 保存关于页 DotIsle 字符矩阵的持续动画状态。
type aboutMatrixState struct {
	startTime   time.Time // 动画基准时间
	hoverActive bool
}

// neoSwissTokens 封装 Smoked Dark / Paper Light 纯色 Token（严禁渐变与紫色）。
type neoSwissTokens struct {
	card           uint32
	heroLeft       uint32
	control        uint32
	controlActive  uint32
	textPrimary    uint32
	textSecondary  style.Color
	textUnit       style.Color
	hairline       style.Color
	hairlineStrong style.Color
	divider        style.Color
	accent         uint32
	onAccent       uint32
	accentSoft     style.Color
	matrixDark     style.Color
	statusSuccess  uint32
	statusDanger   uint32
}

func buildNeoSwissTokens(p *Palette) neoSwissTokens {
	if p.HighContrast {
		bg := p.Scheme.Surface
		ctrl := p.Scheme.Container
		fg := p.Scheme.OnSurface
		border := Col(p.Scheme.Outline)
		return neoSwissTokens{
			card:           bg,
			heroLeft:       bg,
			control:        ctrl,
			controlActive:  bg,
			textPrimary:    fg,
			textSecondary:  Col(fg),
			textUnit:       Col(fg),
			hairline:       border,
			hairlineStrong: border,
			divider:        border,
			accent:         p.Scheme.Primary,
			onAccent:       p.Scheme.OnPrimary,
			accentSoft:     AlphaCol(p.Scheme.Primary, 0.18),
			matrixDark:     AlphaCol(0x0A205C, 0.85),
			statusSuccess:  p.Scheme.Primary,
			statusDanger:   p.Scheme.Error,
		}
	}
	if p.Dark {
		accent := uint32(0x58A6FF)
		return neoSwissTokens{
			card:           0x1B1C20,
			heroLeft:       0x18191D,
			control:        0x25272D,
			controlActive:  0x2E3138,
			textPrimary:    0xF3F4F6,
			textSecondary:  AlphaCol(0xF3F4F6, 0.78),
			textUnit:       AlphaCol(0xF3F4F6, 0.68),
			hairline:       AlphaCol(0xFFFFFF, 0.14),
			hairlineStrong: AlphaCol(0xFFFFFF, 0.40),
			divider:        AlphaCol(0xFFFFFF, 0.10),
			accent:         accent,
			onAccent:       0x0B0E14,
			accentSoft:     AlphaCol(accent, 0.14),
			matrixDark:     AlphaCol(0x0A205C, 0.78),
			statusSuccess:  0x4ADE80,
			statusDanger:   0xF87171,
		}
	}
	accent := uint32(0x0055D4)
	return neoSwissTokens{
		card:           0xFFFFFF,
		heroLeft:       0xFFFFFF,
		control:        0xEEF0F4,
		controlActive:  0xFFFFFF,
		textPrimary:    0x0F172A,
		textSecondary:  AlphaCol(0x0F172A, 0.74),
		textUnit:       AlphaCol(0x0F172A, 0.68),
		hairline:       AlphaCol(0x0F172A, 0.12),
		hairlineStrong: AlphaCol(0x0F172A, 0.48),
		divider:        AlphaCol(0x0F172A, 0.09),
		accent:         accent,
		onAccent:       0xFFFFFF,
		accentSoft:     AlphaCol(accent, 0.12),
		matrixDark:     AlphaCol(0x0A205C, 0.78),
		statusSuccess:  0x116E33,
		statusDanger:   0xC81E1E,
	}
}

// nsLabel 在指定位置绘制单行左对齐文本（支持任意字重与带透明度纯色）。
func nsLabel(text string, x, y, maxw, size float32, weight int, col style.Color) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(maxw)).Children(func() {
		line := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(size), style.FixedLineHeight(scaledLineHeight60(size)), style.TextColor(col), style.SingleLine(true))
		if weight > 0 {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(style.FontWeight(weight))
		}
	})
}

// nsCentered 在矩形内水平垂直居中绘制单行文本。
func nsCentered(text string, x, y, w, h, size float32, weight int, col style.Color) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center)).Children(func() {
		line := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(size), style.FixedLineHeight(scaledLineHeight60(size)), style.TextColor(col), style.SingleLine(true))
		if weight > 0 {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(style.FontWeight(weight))
		}
	})
}

// neoSwissCard 绘制纯色 + 1px 静态 hairline 描边的一级卡片（零阴影堆砌、零渐变）。
func neoSwissCard(tk neoSwissTokens, x, y, w, h float32, bg uint32) ui.Element {
	// TODO(mygo 1.0): .Border(tk.hairline) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	return ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(16), style.Background(Col(bg)), style.BorderWidth(1), style.BorderColor(tk.hairline))
}

// neoSwissButton 绘制纯色高对比利落按钮（圆角 10px，主按钮纯强调色，次按钮纯控底+1px描边）。
func neoSwissButton(tk neoSwissTokens, label string, x, y, w, h float32, text string, primary, enabled bool, onClick func()) {
	bg := Col(tk.control)
	fg := Col(tk.textPrimary)
	if primary {
		bg = Col(tk.accent)
		fg = Col(tk.onAccent)
	}
	if !enabled {
		if primary {
			bg = AlphaCol(tk.accent, 0.36)
			fg = AlphaCol(tk.onAccent, 0.72)
		} else {
			bg = AlphaCol(tk.control, 0.60)
			fg = tk.textUnit
		}
	}
	// TODO(mygo 1.0): .Background(bg) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	btn := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(10), style.Background(bg), style.Cursor(style.CursorPointer)).Label(label).Disabled(!enabled)
	if !primary {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		btn.Style(style.BorderWidth(1), style.BorderColor(tk.hairlineStrong))
	}
	if enabled {
		hoverInk := tk.textPrimary
		if primary {
			hoverInk = tk.onAccent
		}
		hoverLayer(&btn, bg, hoverInk, true)
		if onClick != nil {
			btn.OnClick(wrapClick(onClick))
		}
	}
	btn.Children(func() {
		nsCentered(text, 0, 0, w, h, 12.5, 600, fg)
	})
}

// neoSwissSegmented 绘制 Neo-Swiss 同心圆角（外 10px / 内 7px）纯色弹簧分段选择器。
func neoSwissSegmented(p *Palette, tk neoSwissTokens, keyPrefix string, x, y, w float32,
	labels, accessLabels []string, selected int, locked bool, onPick func(int)) {
	n := len(labels)
	if n == 0 {
		return
	}
	const h = float32(36)
	const pad = float32(3)
	track := ui.Box().Key("ns-seg-"+keyPrefix).Role(ui.RoleTabList).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(10), style.Background(Col(tk.control)), style.BorderWidth(1), style.BorderColor(tk.hairlineStrong))
	track.Children(func() {
		tw := (w - pad*2) / float32(n)
		if selected >= 0 && selected < n {
			marker := ui.Box().Key("ns-seg-mark-"+keyPrefix).Style(style.Position(style.Absolute), style.Left(pad), style.Top(pad), style.Width(tw), style.Height(h-pad*2), style.Radius(7), style.Background(Col(tk.controlActive)), style.BorderWidth(1), style.BorderColor(AlphaCol(tk.accent, 0.55))).IgnoreInput(true)
			slideX := appSpringValue(marker, "ns-seg-x", float32(selected)*tw, motionSettle, p.ReducedMotion)
			marker.Style(style.X(slideX), style.Y(0))
		}
		for i, title := range labels {
			acc := title
			if i < len(accessLabels) && accessLabels[i] != "" {
				acc = accessLabels[i]
			}
			active := i == selected
			fg := tk.textSecondary
			weight := 500
			if active {
				fg = Col(tk.textPrimary)
				weight = 600
			}
			if locked && !active {
				fg = tk.textUnit
			}
			tab := ui.ButtonBase().Key(fmt.Sprintf("ns-seg-tab-%s-%d", keyPrefix, i)).
				Style(style.Position(style.Absolute), style.Left(pad+float32(i)*tw), style.Top(pad), style.Width(tw), style.Height(h-pad*2), style.Radius(7), style.Background(style.Transparent), style.Cursor(style.CursorPointer)).Label(acc).Role(ui.RoleTab).AccessSelected(active).Disabled(locked)
			if !locked && !active {
				hoverLayer(&tab, style.Transparent, tk.textPrimary, true)
			}
			if !locked && onPick != nil {
				idx := i
				tab.OnClick(wrapClick(func() { onPick(idx) }))
			}
			tab.Children(func() {
				nsCentered(title, 0, 0, tw, h-pad*2, 12.5, weight, fg)
			})
		}
	})
}

// dotIsleLogoBitmap 定义清晰的大号 "DotIsle" 像素字标点阵（宽 41 列 × 高 7 行），用于在强调色矩阵中循环展示。
var dotIsleLogoBitmap = [7]string{
	"11100000000000100000111000000010000000000",
	"10010000000000100000010000000010000000000",
	"10001001110011111000010001110010001110000",
	"10001010001000100000010010000010010001000",
	"10001010001000100000010001110010011111000",
	"10010010001000101000010000001010010000000",
	"11100001110000110000111011110010001111000",
}

// drawDotIsleCharGlyph 用锐利矢量微几何绘制 "DotIsle" 中的 7 个字符（0=D, 1=o, 2=t, 3=I, 4=s, 5=l, 6=e）。
func drawDotIsleCharGlyph(pc *ui.Painter, chIdx int, cx, cy, cell float32, col style.Color) {
	th := max(float32(1.2), cell*0.18)
	s := cell * 0.68
	x0, y0 := cx-s*0.5, cy-s*0.5
	switch ((chIdx % 7) + 7) % 7 {
	case 0: // 'D'
		pc.Fill(ui.Rect{X: x0, Y: y0, W: th, H: s}, col, 0)
		pc.Fill(ui.Rect{X: x0, Y: y0, W: s * 0.78, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0, Y: y0 + s - th, W: s * 0.78, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s - th, Y: y0 + th, W: th, H: s - th*2}, col, 0)
	case 1: // 'o'
		r := s * 0.44
		ox0, oy0 := cx-r, cy-r+s*0.06
		os := r * 2
		pc.Fill(ui.Rect{X: ox0, Y: oy0, W: os, H: th}, col, 0)
		pc.Fill(ui.Rect{X: ox0, Y: oy0 + os - th, W: os, H: th}, col, 0)
		pc.Fill(ui.Rect{X: ox0, Y: oy0, W: th, H: os}, col, 0)
		pc.Fill(ui.Rect{X: ox0 + os - th, Y: oy0, W: th, H: os}, col, 0)
	case 2: // 't'
		pc.Fill(ui.Rect{X: cx - th*0.5, Y: y0, W: th, H: s}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.12, Y: y0 + s*0.26, W: s * 0.76, H: th}, col, 0)
		pc.Fill(ui.Rect{X: cx - th*0.5, Y: y0 + s - th, W: s * 0.44, H: th}, col, 0)
	case 3: // 'I'
		pc.Fill(ui.Rect{X: x0 + s*0.15, Y: y0, W: s * 0.70, H: th}, col, 0)
		pc.Fill(ui.Rect{X: cx - th*0.5, Y: y0, W: th, H: s}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.15, Y: y0 + s - th, W: s * 0.70, H: th}, col, 0)
	case 4: // 's'
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: y0 + s*0.10, W: s * 0.80, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: y0 + s*0.10, W: th, H: s * 0.42}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: cy - th*0.4, W: s * 0.80, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.90 - th, Y: cy - th*0.4, W: th, H: s * 0.46}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: y0 + s - th, W: s * 0.80, H: th}, col, 0)
	case 5: // 'l'
		pc.Fill(ui.Rect{X: cx - th*0.5, Y: y0, W: th, H: s}, col, 0)
		pc.Fill(ui.Rect{X: cx - th*0.5, Y: y0 + s - th, W: s * 0.40, H: th}, col, 0)
	default: // 'e'
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: y0 + s*0.12, W: s * 0.80, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: y0 + s*0.12, W: th, H: s * 0.88}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: cy - th*0.3, W: s * 0.80, H: th}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.90 - th, Y: y0 + s*0.12, W: th, H: s * 0.42}, col, 0)
		pc.Fill(ui.Rect{X: x0 + s*0.10, Y: y0 + s - th, W: s * 0.80, H: th}, col, 0)
	}
}

var (
	aboutMatrixSt      = &aboutMatrixState{}
	aboutProgressStart time.Time
)

// dotMatrix5x7Glyphs 定义标准 5×7 圆形 LED 点阵字模，精准拼出 "DOTISLE"（彻底替代杂乱 ASCII 字符）。
var dotMatrix5x7Glyphs = map[rune][7]string{
	'D': {"11110", "10001", "10001", "10001", "10001", "10001", "11110"},
	'O': {"01110", "10001", "10001", "10001", "10001", "10001", "01110"},
	'T': {"11111", "00100", "00100", "00100", "00100", "00100", "00100"},
	'I': {"01110", "00100", "00100", "00100", "00100", "00100", "01110"},
	'S': {"01111", "10000", "10000", "01110", "00001", "00001", "11110"},
	'L': {"10000", "10000", "10000", "10000", "10000", "10000", "11111"},
	'E': {"11111", "10000", "10000", "11110", "10000", "10000", "11111"},
}

// paintAboutGlyphMatrix 使用精密圆形 LED 点阵美学（Dot Matrix）绘制 "DOTISLE" 呼吸光阵。
func paintAboutGlyphMatrix(p *Palette, tk neoSwissTokens,
	x, y, w, h float32, phase string, progress float64) {
	c := ui.Current()
	panelBg := uint32(0x111318)
	if !p.Dark {
		panelBg = 0x13161E
	}
	box := ui.Box().Key("about-glyph-matrix").Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h),
		style.Radius(14), style.Background(Col(panelBg)),
		style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, 0.10)),
		style.Overflow(style.Clip),
	).Label("DotIsle 点阵标识")
	st := aboutMatrixSt
	if st.startTime.IsZero() {
		st.startTime = c.Now()
	}
	box.OnHover(func(in bool) {
		st.hoverActive = in
	})

	activeWork := updateChannelLocked(phase)
	elapsed := c.Now().Sub(st.startTime).Seconds()
	if p.ReducedMotion || c.Preferences().ReduceMotion {
		elapsed = 1.2
	} else {
		requestAnimFrame(nil)
	}

	box.Draw(func(pc *ui.Painter, rect ui.Rect) {
		const word = "DOTISLE"
		const glyphW, glyphH, gapCols = 5, 7, 1
		logoCols := len(word)*glyphW + (len(word)-1)*gapCols // 41 列
		const padCols, padRows = 4, 2
		cols := logoCols + padCols*2 // 49 列
		rows := glyphH + padRows*2   // 11 行
		pitch := min((rect.W-20)/float32(cols), (rect.H-16)/float32(rows))
		if pitch < 3.5 {
			pitch = 3.5
		}
		gridW := float32(cols) * pitch
		gridH := float32(rows) * pitch
		ox := rect.X + (rect.W-gridW)*0.5
		oy := rect.Y + (rect.H-gridH)*0.5
		dotR := pitch * 0.34

		speed := 0.55
		if activeWork {
			speed = 1.35
		}
		scan := math.Mod(elapsed*speed, 1.45) - 0.22

		for r := 0; r < rows; r++ {
			cy := oy + (float32(r)+0.5)*pitch
			lr := r - padRows
			for col := 0; col < cols; col++ {
				cx := ox + (float32(col)+0.5)*pitch
				lc := col - padCols
				lit := false
				if lr >= 0 && lr < glyphH && lc >= 0 && lc < logoCols {
					charIdx := lc / (glyphW + gapCols)
					inCharCol := lc % (glyphW + gapCols)
					if charIdx >= 0 && charIdx < len(word) && inCharCol < glyphW {
						if bm, ok := dotMatrix5x7Glyphs[rune(word[charIdx])]; ok {
							lit = bm[lr][inCharCol] == '1'
						}
					}
				}
				nx := float64(col) / float64(cols)
				wave := math.Exp(-math.Pow(nx-scan, 2) * 32.0)
				if lit {
					colInk := AlphaCol(0xF8FAFC, 0.86+0.14*wave)
					if wave > 0.45 || st.hoverActive {
						colInk = Col(0xFFFFFF)
					}
					if activeWork && progress > 0 && nx <= progress {
						colInk = Col(0x38BDF8)
					}
					d := dotR * 2.15
					pc.Fill(ui.Rect{X: cx - d*0.5, Y: cy - d*0.5, W: d, H: d}, colInk, d*0.5)
				} else {
					bgAlpha := 0.08 + 0.09*wave
					d := dotR * 1.35
					pc.Fill(ui.Rect{X: cx - d*0.5, Y: cy - d*0.5, W: d, H: d}, AlphaCol(0x94A3B8, bgAlpha), d*0.5)
				}
			}
		}
	})
}

// paintNeoSwissProgress 绘制纯色进度轨（下载中弹簧平滑填充；检测/校验中往复几何扫描动画）。
func paintNeoSwissProgress(p *Palette, tk neoSwissTokens, x, y, w float32, phase string, progress float64) {
	c := ui.Current()
	const h = float32(6)
	bar := ui.Box().Key("about-update-progress").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(3), style.Background(Col(tk.control)), style.Overflow(style.Clip))

	reduced := p.ReducedMotion || c.Preferences().ReduceMotion
	indeterminate := phase == "checking" || phase == "switching" || phase == "verifying" || phase == "applying" || phase == "restarting"
	if indeterminate && !reduced {
		requestAnimFrame(nil)
	}
	smoothFrac := appSpringValue(bar, "about-prog-val", float32(clampF64(progress, 0, 1)), motionSettle, reduced)
	if aboutProgressStart.IsZero() {
		aboutProgressStart = c.Now()
	}
	elapsed := c.Now().Sub(aboutProgressStart).Seconds()
	if reduced {
		elapsed = 0.45
	}

	bar.Draw(func(pc *ui.Painter, rect ui.Rect) {
		switch {
		case indeterminate:
			segW := rect.W * 0.30
			pos := 0.5 - 0.5*math.Cos(elapsed*3.2)
			sx := rect.X + float32(pos)*(rect.W-segW)
			pc.Fill(ui.Rect{X: sx, Y: rect.Y, W: segW, H: rect.H}, Col(tk.accent), rect.H*0.5)
		case phase == "downloading" || phase == "ready" || phase == "completed":
			fillW := rect.W * clampF32(smoothFrac, 0, 1)
			if fillW > 0.5 {
				fillCol := Col(tk.accent)
				if phase == "ready" || phase == "completed" {
					fillCol = Col(tk.statusSuccess)
				}
				pc.Fill(ui.Rect{X: rect.X, Y: rect.Y, W: fillW, H: rect.H}, fillCol, rect.H*0.5)
			}
		case phase == "failed":
			pc.Fill(ui.Rect{X: rect.X, Y: rect.Y, W: rect.W * 0.24, H: rect.H}, Col(tk.statusDanger), rect.H*0.5)
		default:
			pc.Fill(ui.Rect{X: rect.X, Y: rect.Y, W: min(float32(28), rect.W*0.12), H: rect.H}, AlphaCol(tk.accent, 0.45), rect.H*0.5)
		}
	})
}

func aboutPhaseBadge(phase string) string {
	switch phase {
	case "checking":
		return "检测中"
	case "available":
		return "有更新"
	case "downloading":
		return "下载中"
	case "switching":
		return "切源中"
	case "verifying":
		return "校验中"
	case "ready":
		return "已就绪"
	case "applying", "restarting":
		return "安装中"
	case "completed":
		return "已完成"
	case "failed":
		return "异常"
	case "cancelled":
		return "已取消"
	case "skipped":
		return "已跳过"
	}
	return "就绪"
}

// aboutNeoSwissBody 渲染融合 Neo-Swiss 印刷网格与 Kimi 字符矩阵动画的「关于与更新」页面。
func (a *App) aboutNeoSwissBody(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	tk := buildNeoSwissTokens(p)
	tk.accent = 0x20222C
	version := normalVersion(stateString(a.State, stateString(a.State, "1.0.0", "version"), "bundleVersion"))
	u, _ := a.State["softwareUpdate"].(map[string]any)
	phase := leafStr(u["phase"], "idle")
	channel := stateString(a.State, "stable", "updateChannel")
	source := stateString(a.State, "gitcode", "updateSource")
	locked := updateChannelLocked(phase)

	// 计算实时下载进度
	progress := 0.0
	received, _ := stateFloat(u, "receivedBytes")
	total, _ := stateFloat(u, "totalBytes")
	if phase == "downloading" && total > 0 {
		progress = clampF64(received/total, 0, 1)
	} else if phase == "ready" || phase == "completed" {
		progress = 1.0
	}

	// 精密点阵风格品牌主卡：左上角 3×3 点阵状态灯 + 清晰版本与通道徽标 + 右侧 49×11 圆形 LED DOTISLE 点阵屏
	card60(&t, x, y, w, 134, 0)
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(134)).Label("关于点屿品牌卡片").IgnoreInput(true).
		Draw(func(pc *ui.Painter, r ui.Rect) {
			// 左半卡极克制点阵纹理装饰（4 行细微圆点）
			dotCol := AlphaCol(t.text, 0.06)
			for dy := float32(16); dy < r.H-12; dy += 12 {
				for dx := float32(14); dx < r.W*0.46; dx += 12 {
					pc.Fill(ui.Rect{X: r.X + dx, Y: r.Y + dy, W: 1.6, H: 1.6}, dotCol, 0.8)
				}
			}
		})
	// 3 点装饰指示标
	for i := 0; i < 3; i++ {
		dotC := AlphaCol(t.blue, 0.35+0.32*float64(i))
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+22+float32(i)*8), style.Top(y+18), style.Width(5), style.Height(5), style.Radius(2.5), style.Background(dotC)).IgnoreInput(true)
	}
	heading60("点屿  DotIsle", x+22, y+30, 23, t.text, 210)
	channelLabel := "正式版"
	if channel == "beta" {
		channelLabel = "测试版"
	}
	label60("v"+version+"  ·  "+channelLabel+"  ·  Skia + Yoga 原生内核", x+22, y+64, 12.5, t.secondary, 400, w*0.48)
	Button60(&t, "about-notes", x+22, y+90, 108, 30, "本次更新", "arrow_forward", ButtonKindInset, a.releaseVersion() != "", a.openInstalledNotes).Label("查看本版更新内容")
	mw := min(float32(400), w*.48)
	paintAboutGlyphMatrix(p, tk, x+w-mw-14, y+14, mw, 106, phase, progress)
	y += 150
	// 点阵风软件更新状态卡（带 24 点阵进度指示条）
	card60(&t, x, y, w, 130, 0)
	heading60("软件更新", x+20, y+16, 17, t.text, 92)
	tone := themes.ToneNeutral
	switch phase {
	case "failed":
		tone = themes.ToneCritical
	case "ready", "completed":
		tone = themes.ToneSuccess
	}
	Badge60(&t, tone, aboutPhaseBadge(phase), x+108, y+17)
	status := leafUpdateStatus(phase)
	if phase == "idle" {
		status = channelLabel + "渠道 · 当前已是最新版本 v" + version
	}
	if v := leafStr(u["version"], ""); v != "" && phase != "idle" {
		status += "  ·  v" + normalVersion(v)
	}
	message := leafStr(u["message"], "")
	if message == "" {
		message = "检查当前渠道是否有新版本"
	}
	if !a.Connected && phase == "idle" {
		message = "连接点屿主程序后即可检查更新"
	}
	if phase == "downloading" {
		message = fmt.Sprintf("已下载 %.1f MB", received/1048576)
		if total > 0 {
			message += fmt.Sprintf(" / %.1f MB（%.0f%%）", total/1048576, progress*100)
		} else {
			message += " · 总大小未知"
		}
	}
	label60(status, x+20, y+50, 14, t.text, 500, w-208).Style(style.Overflow(style.Clip))
	label60(message, x+20, y+76, 12.5, t.secondary, 400, w-208).Style(style.Overflow(style.Clip))
	// 精密点阵进度指示轨（始终优雅展示，更新时逐点亮起）
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+106), style.Width(w-40), style.Height(10)).IgnoreInput(true).
		Draw(func(pc *ui.Painter, r ui.Rect) {
			dots := max(16, int(r.W/12))
			step := r.W / float32(dots)
			litCount := int(math.Round(progress * float64(dots)))
			if phase == "idle" {
				litCount = 3
			}
			for i := 0; i < dots; i++ {
				col := AlphaCol(t.text, 0.12)
				if i < litCount {
					col = Col(t.blue)
					if phase == "ready" || phase == "completed" {
						col = Col(t.green)
					} else if phase == "failed" {
						col = Col(t.red)
					}
				}
				pc.Fill(ui.Rect{X: r.X + float32(i)*step, Y: r.Y + 2, W: 5, H: 5}, col, 2.5)
			}
		})
	if label, cmd := leafUpdateAction(phase); cmd != "" {
		if cmd == "updateReview" && a.updateReviewLoading {
			label = "正在读取…"
		}
		by := y + 40
		if phase == "ready" {
			by = y + 18
		}
		Button60(&t, "about-"+cmd, x+w-166, by, 146, 36, label, "", ButtonKindPrimary, a.Connected && !a.updateReviewLoading, func() {
			if cmd == "updateReview" {
				a.openUpdateReview()
			} else {
				a.command(cmd, nil)
			}
		}).Label("更新" + cmd)
	}
	if phase == "ready" {
		Button60(&t, "about-cancel", x+w-166, y+64, 146, 30, "取消更新", "", ButtonKindSecondary, a.Connected, func() { a.command("updateCancel", nil) }).Label("取消就绪的更新")
	}
	y += 142
	heading60("更新偏好", x, y, 16, t.text, w)
	y += 32
	card60(&t, x, y, w, 198, 0)
	on := a.leafBool("AutoCheckUpdatesEnabled", true)
	label60("自动检查更新", x+20, y+11, 14, t.text, 500, w-104)
	label60("后台检查，下载和安装前由你确认", x+20, y+35, 12, t.secondary, 400, w-104)
	toggle60(&t, x+w-60, y+21, on, func() { a.pushNative("AutoCheckUpdatesEnabled", !on) }).Label("自动检查更新").AccessSelected(on)
	choice := func(top float32, title, detail, cmd, active string, options [2][2]string) {
		rule60(&t, x+20, top, w-40)
		if locked {
			detail = "更新结束或取消后可切换"
		}
		label60(title, x+20, top+11, 14, t.text, 500, w-232)
		label60(detail, x+20, top+35, 12, t.secondary, 400, w-232).Style(style.Overflow(style.Clip))
		for i, option := range options {
			option := option
			name := option[0]
			if cmd == "updateChannel" {
				name = title + name
			}
			selected := active == option[1]
			kind := ButtonKindInset
			if selected {
				kind = ButtonKindChipOn
			}
			Button60(&t, cmd+option[1], x+w-208+float32(i)*98, top+16, 90, 34, option[0], "", kind, !locked && a.Connected, func() {
				if !selected && !locked && a.Connected {
					a.command(cmd, option[1])
				}
			}).Label(name).AccessSelected(selected)
		}
	}
	choice(y+66, "更新渠道", "测试版可提前体验新功能", "updateChannel", channel, [2][2]string{{"正式版", "stable"}, {"测试版", "beta"}})
	choice(y+132, "更新源", "优先使用所选源，失败时自动切换", "updateSource", source, [2][2]string{{"GITCODE", "gitcode"}, {"GITHUB", "github"}})
	y += 214
	card60(&t, x, y, w, 62, 0)
	label60("点屿开屏动画", x+20, y+20, 14, t.text, 500, w-188)
	Button60(&t, "about-replay", x+w-158, y+14, 138, 34, "重播开屏动画", "play", ButtonKindSecondary, true, func() {
		a.signaturePending = true
		a.signatureStart = time.Time{}
		a.Refresh()
	})
	return y + 78
}
