// Neo-Swiss 印刷网格 × Kimi 字符抖动矩阵版「关于与更新」页面。
// 严格遵循纯色基座、1px hairline 细边线、零渐变、零神秘小字与 4×4 Bayer 有序抖动规范。
package ui

import (
	"fmt"
	"math"
	"time"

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
	textSecondary  ui.Color
	textUnit       ui.Color
	hairline       ui.Color
	hairlineStrong ui.Color
	divider        ui.Color
	accent         uint32
	onAccent       uint32
	accentSoft     ui.Color
	matrixDark     ui.Color
	statusSuccess  uint32
	statusDanger   uint32
	highContrast   bool
}

func buildNeoSwissTokens(p *Palette) neoSwissTokens {
	t := theme60(p)
	accent, onAccent := t.blue, t.onBlue
	if p.HighContrast {
		return neoSwissTokens{
			card:           t.surface,
			heroLeft:       t.surface,
			control:        t.control,
			controlActive:  t.controlSelected,
			textPrimary:    t.text,
			textSecondary:  Col(t.secondary),
			textUnit:       Col(t.muted),
			hairline:       Col(t.border),
			hairlineStrong: Col(t.border),
			divider:        Col(t.border),
			accent:         accent,
			onAccent:       onAccent,
			accentSoft:     Col(t.rowActive),
			matrixDark:     Col(t.blue),
			statusSuccess:  t.green,
			statusDanger:   t.red,
			highContrast:   true,
		}
	}
	if p.Dark {
		return neoSwissTokens{
			card:           0x1B1C20,
			heroLeft:       0x18191D,
			control:        0x25272D,
			controlActive:  0x2E3138,
			textPrimary:    0xF3F4F6,
			textSecondary:  AlphaCol(0xF3F4F6, 0.62),
			textUnit:       AlphaCol(0xF3F4F6, 0.44),
			hairline:       AlphaCol(0xFFFFFF, 0.09),
			hairlineStrong: AlphaCol(0xFFFFFF, 0.16),
			divider:        AlphaCol(0xFFFFFF, 0.07),
			accent:         accent,
			onAccent:       onAccent,
			accentSoft:     AlphaCol(accent, 0.14),
			matrixDark:     AlphaCol(0x0A205C, 0.78),
			statusSuccess:  0x16A34A,
			statusDanger:   0xDC2626,
		}
	}
	return neoSwissTokens{
		card:           0xFFFFFF,
		heroLeft:       0xFFFFFF,
		control:        0xEEF0F4,
		controlActive:  0xFFFFFF,
		textPrimary:    0x0F172A,
		textSecondary:  AlphaCol(0x0F172A, 0.62),
		textUnit:       AlphaCol(0x0F172A, 0.44),
		hairline:       AlphaCol(0x0F172A, 0.09),
		hairlineStrong: AlphaCol(0x0F172A, 0.16),
		divider:        AlphaCol(0x0F172A, 0.07),
		accent:         accent,
		onAccent:       onAccent,
		accentSoft:     AlphaCol(accent, 0.14),
		matrixDark:     AlphaCol(0x0A205C, 0.78),
		statusSuccess:  0x15803D,
		statusDanger:   0xDC2626,
	}
}

// nsLabel 在指定位置绘制单行左对齐文本（支持任意字重与带透明度纯色）。
func nsLabel(c *ui.Context, text string, x, y, maxw, size float32, weight int, col ui.Color) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(maxw).Children(func() {
		line := ui.Text(c, text).Font(textFamily(text)).FontSize(size).
			FixedLineHeight(LineHeight(size)).TextColor(col).SingleLine()
		if weight > 0 {
			line.FontWeight(weight)
		}
	})
}

// nsCentered 在矩形内水平垂直居中绘制单行文本。
func nsCentered(c *ui.Context, text string, x, y, w, h, size float32, weight int, col ui.Color) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center).Children(func() {
		line := ui.Text(c, text).Font(textFamily(text)).FontSize(size).
			FixedLineHeight(size * 1.18).TextColor(col).SingleLine()
		if weight > 0 {
			line.FontWeight(weight)
		}
	})
}

// neoSwissCard 绘制纯色 + 1px 静态 hairline 描边的一级卡片（零阴影堆砌、零渐变）。
func neoSwissCard(c *ui.Context, tk neoSwissTokens, x, y, w, h float32, bg uint32) ui.Element {
	return ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(16).Background(Col(bg)).Border(1, tk.hairline)
}

// neoSwissButton 绘制纯色高对比利落按钮（圆角 10px，主按钮纯强调色，次按钮纯控底+1px描边）。
func neoSwissButton(c *ui.Context, tk neoSwissTokens, label string, x, y, w, h float32, text string, primary, enabled bool, onClick func()) {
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
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(10).Background(bg).Label(label).Disabled(!enabled).Cursor(ui.CursorPointer)
	if !primary || tk.highContrast {
		btn.Border(1, tk.hairlineStrong)
	}
	if enabled {
		hoverInk := tk.textPrimary
		if primary {
			hoverInk = tk.onAccent
		}
		hoverLayer(&btn, bg, hoverInk, true)
		if btn.Clicked() && onClick != nil {
			onClick()
		}
	}
	btn.Children(func() {
		nsCentered(c, text, 0, 0, w, h, 12.5, 600, fg)
	})
}

// neoSwissSegmented 绘制 Neo-Swiss 同心圆角（外 10px / 内 7px）纯色弹簧分段选择器。
func neoSwissSegmented(c *ui.Context, p *Palette, tk neoSwissTokens, keyPrefix string, x, y, w float32,
	labels, accessLabels []string, selected int, locked bool, onPick func(int)) {
	n := len(labels)
	if n == 0 {
		return
	}
	const h = float32(36)
	const pad = float32(3)
	track := ui.Box(c).Key("ns-seg-"+keyPrefix).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(10).Background(Col(tk.control)).Border(1, tk.hairline)
	track.Children(func() {
		tw := (w - pad*2) / float32(n)
		if selected >= 0 && selected < n {
			marker := ui.Box(c).Key("ns-seg-mark-"+keyPrefix).Absolute().
				Left(pad).Top(pad).Width(tw).Height(h-pad*2).
				Radius(7).Background(Col(tk.controlActive)).Border(1, AlphaCol(tk.accent, 0.55)).IgnoreInput(true)
			slideX := appSpringValue(c, marker, "ns-seg-x", float32(selected)*tw, motionSettle, p.ReducedMotion)
			marker.Translate(slideX, 0)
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
			tab := ui.ButtonBase(c).Key(fmt.Sprintf("ns-seg-tab-%s-%d", keyPrefix, i)).
				Absolute().Left(pad + float32(i)*tw).Top(pad).Width(tw).Height(h - pad*2).
				Radius(7).Background(ui.Transparent).Label(acc).Disabled(locked).Cursor(ui.CursorPointer)
			if !locked && !active {
				hoverLayer(&tab, ui.Transparent, tk.textPrimary, true)
			}
			if !locked && tab.Clicked() && onPick != nil {
				onPick(i)
			}
			tab.Children(func() {
				nsCentered(c, title, 0, 0, tw, h-pad*2, 12.5, weight, fg)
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
func drawDotIsleCharGlyph(pc *ui.Painter, chIdx int, cx, cy, cell float32, col ui.Color) {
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

// paintAboutGlyphMatrix 绘制品牌 Hero 右侧纯强调色圆角方框内的 DotIsle Logo 字符随机循环矩阵动画。
func paintAboutGlyphMatrix(c *ui.Context, p *Palette, tk neoSwissTokens,
	x, y, w, h float32, phase string, progress float64) {
	box := ui.Box(c).Key("about-glyph-matrix").Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(14).Background(Col(tk.accent)).Clip().Label("DotIsle 字符矩阵动画")
	st := ui.Local(box, "matrix-state", func() aboutMatrixState {
		return aboutMatrixState{startTime: c.Now()}
	})
	if st.startTime.IsZero() {
		st.startTime = c.Now()
	}
	st.hoverActive = box.Hovered()

	activeWork := updateChannelLocked(phase)
	now := c.Now()
	elapsed := now.Sub(st.startTime).Seconds()
	if p.ReducedMotion {
		elapsed = 1.6
	} else {
		// 持续 60fps 循环播放 DotIsle Logo 字符随机变换动画
		c.AnimationFrame()
	}

	box.Draw(func(pc *ui.Painter, rect ui.Rect) {
		const cell = float32(9.0)
		cols := int(rect.W / cell)
		rows := int(rect.H / cell)
		if cols < 8 || rows < 5 {
			return
		}
		ox := rect.X + (rect.W-float32(cols)*cell)*0.5
		oy := rect.Y + (rect.H-float32(rows)*cell)*0.5

		speed := 1.0
		if activeWork {
			speed = 1.85
		}
		t := elapsed * speed
		// 每 ~0.22s 切换一拍字符随机种子，让 Logo 上的 DotIsle 字符自由随机变换
		tick := int(math.Floor(t * 4.5))
		// 循环横向流光扫描波
		scanX := math.Mod(t*0.42, 1.5) - 0.25

		const logoW = 41
		const logoH = 7
		scaleX := float64(logoW) / math.Max(1.0, float64(cols)*0.86)
		scaleY := float64(logoH) / math.Max(1.0, float64(rows)*0.56)
		scale := math.Max(scaleX, scaleY)
		drawW := float64(logoW) / scale
		drawH := float64(logoH) / scale
		startCol := (float64(cols) - drawW) * 0.5
		startRow := (float64(rows) - drawH) * 0.5

		white := Col(0xFFFFFF)
		softWhite := AlphaCol(0xFFFFFF, 0.80)
		dimWhite := AlphaCol(0xFFFFFF, 0.22)
		darkCol := tk.matrixDark

		for r := 0; r < rows; r++ {
			cy := oy + (float32(r)+0.5)*cell
			ly := int(math.Floor((float64(r) + 0.5 - startRow) * scale))
			for col := 0; col < cols; col++ {
				cx := ox + (float32(col)+0.5)*cell
				nx := (float64(col) + 0.5) / float64(cols)
				lx := int(math.Floor((float64(col) + 0.5 - startCol) * scale))

				inLogo := false
				if ly >= 0 && ly < logoH && lx >= 0 && lx < logoW {
					inLogo = dotIsleLogoBitmap[ly][lx] == '1'
				}

				hVal := (col*73856093 ^ r*19349663 ^ (tick+(col+r)%3)*83492791)
				if hVal < 0 {
					hVal = -hVal
				}
				chIdx := hVal % 7

				scanDist := math.Abs(nx - scanX)
				scanBoost := math.Exp(-scanDist * scanDist * 34.0)
				_ = aboutBayer4x4[r&3][col&3]

				if inLogo {
					colInk := softWhite
					if scanBoost > 0.35 || (hVal%11) < 5 || st.hoverActive {
						colInk = white
					}
					drawDotIsleCharGlyph(pc, chIdx, cx, cy, cell, colInk)
				} else {
					bgWave := 0.5 + 0.5*math.Sin(nx*7.0+float64(r)*0.45-t*1.6)
					if scanBoost > 0.55 && (hVal%3) == 0 {
						drawDotIsleCharGlyph(pc, chIdx, cx, cy, cell*0.82, dimWhite)
					} else if bgWave > 0.78 && (hVal%5) == 0 {
						s := max(float32(1.4), cell*0.18)
						pc.Fill(ui.Rect{X: cx - s*0.5, Y: cy - s*0.5, W: s, H: s}, darkCol, s*0.5)
					}
				}
			}
		}
	})
}

// paintNeoSwissProgress 绘制纯色进度轨（下载中弹簧平滑填充；检测/校验中往复几何扫描动画）。
func paintNeoSwissProgress(c *ui.Context, p *Palette, tk neoSwissTokens, x, y, w float32, phase string, progress float64) {
	const h = float32(6)
	bar := ui.Box(c).Key("about-update-progress").Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(3).Background(Col(tk.control)).Clip()

	indeterminate := phase == "checking" || phase == "switching" || phase == "verifying" || phase == "applying" || phase == "restarting"
	if indeterminate && !p.ReducedMotion {
		c.AnimationFrame()
	}
	smoothFrac := appSpringValue(c, bar, "about-prog-val", float32(clampF64(progress, 0, 1)), motionSettle, p.ReducedMotion)
	start := ui.Local(bar, "about-prog-t0", func() time.Time { return c.Now() })
	elapsed := c.Now().Sub(*start).Seconds()
	if p.ReducedMotion {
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
func (a *App) aboutNeoSwissBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	tk := buildNeoSwissTokens(p)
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

	// 页面级微距入场动效（3 层错峰上浮，ReducedMotion 自动跳过）
	rootAnchor := ui.Box(c).Key("about-neoswiss-anchor").Absolute().Left(x).Top(y).Width(1).Height(1).IgnoreInput(true)
	heroShift := appTweenValue(c, rootAnchor, "hero-y", 10, 0, 260*time.Millisecond, p.ReducedMotion)
	gridShift := appTweenValue(c, rootAnchor, "grid-y", 16, 0, 340*time.Millisecond, p.ReducedMotion)
	footShift := appTweenValue(c, rootAnchor, "foot-y", 20, 0, 400*time.Millisecond, p.ReducedMotion)

	// -------------------------------------------------------------------------
	// 1. 顶部 Kimi 风格品牌 Hero 卡（左纯色排印面 + 右纯强调色实时 Bayer 字符矩阵）
	// -------------------------------------------------------------------------
	wideHero := w >= 540
	heroH := float32(248)
	if !wideHero {
		heroH = 384
	}
	heroY := y + heroShift
	heroCard := neoSwissCard(c, tk, x, heroY, w, heroH, tk.heroLeft).Label("关于点屿品牌卡片")

	leftW := w
	if wideHero {
		leftW = w * 0.55
	}

	// 状态呼吸灯脉冲值
	pulseAlpha := 1.0
	if !p.ReducedMotion {
		pulseAlpha = 0.52 + 0.48*math.Sin(float64(c.Now().UnixNano())/1e9*3.0)
	}
	dotColor := tk.statusSuccess
	if locked {
		dotColor = tk.accent
	} else if phase == "failed" {
		dotColor = tk.statusDanger
	}

	channelLabel := "正式版"
	if channel == "beta" {
		channelLabel = "测试版"
	}
	sourceLabel := "GITCODE"
	if source == "github" {
		sourceLabel = "GITHUB"
	}

	heroStatus := fmt.Sprintf("%s渠道 · %s", channelLabel, leafUpdateStatus(phase))
	if v := leafStr(u["version"], ""); v != "" && phase != "idle" {
		heroStatus = fmt.Sprintf("%s · 目标版本 %s", leafUpdateStatus(phase), normalVersion(v))
	}

	heroCard.Children(func() {
		// 左侧矢量手写字标 + 等宽版本胶囊
		drawWordmark(c, 26, 22, 134, 62, tk.textPrimary)
		verText := "v" + version
		verW := max(float32(58), float32(len(verText))*8.5+18)
		ui.Box(c).Absolute().Left(168).Top(40).Width(verW).Height(26).
			Radius(8).Background(Col(tk.control)).Border(1, tk.hairline).Children(func() {
			nsCentered(c, verText, 0, 0, verW, 26, 12, 700, Col(tk.textPrimary))
		})

		// 品牌标语（规范 type.hero_slogan = 22 DIP SemiBold）
		nsLabel(c, "桌面之上的灵动秩序", 28, 98, leftW-44, 22, 600, Col(tk.textPrimary))

		// 实时呼吸状态行
		ui.Box(c).Absolute().Left(28).Top(140).Width(8).Height(8).Radius(4).
			Background(AlphaCol(dotColor, pulseAlpha)).IgnoreInput(true)
		nsLabel(c, heroStatus, 44, 135, leftW-60, 12.5, 500, tk.textSecondary)

		// 底部操作按钮组（主更新操作 + 本次更新 + ready 态取消）
		btnY := float32(182)
		btnX := float32(28)
		if actLabel, command := leafUpdateAction(phase); command != "" {
			if command == "updateReview" && a.updateReviewLoading {
				actLabel = "正在读取…"
			}
			primaryW := float32(126)
			if len([]rune(actLabel)) >= 5 {
				primaryW = 142
			}
			neoSwissButton(c, tk, "更新"+command, btnX, btnY, primaryW, 38, actLabel,
				true, a.Connected && !a.updateReviewLoading, func() {
					if command == "updateReview" {
						a.openUpdateReview()
					} else {
						a.command(command, nil)
					}
				})
			btnX += primaryW + 10
		} else {
			nsLabel(c, "正在处理，请稍候…", btnX, btnY+10, 136, 12.5, 500, tk.textSecondary)
			btnX += 142
		}

		neoSwissButton(c, tk, "查看本版更新内容", btnX, btnY, 96, 38, "本次更新",
			false, a.releaseVersion() != "", a.openInstalledNotes)
		btnX += 106

		if phase == "ready" && btnX+74 <= leftW-12 {
			neoSwissButton(c, tk, "取消就绪的更新", btnX, btnY, 74, 38, "取消",
				false, true, func() { a.command("updateCancel", nil) })
		}

		// 右侧（或窄屏下方）纯强调色 Kimi 4×4 Bayer 动态字符矩阵
		if wideHero {
			mx := leftW + 4
			mw := w - mx - 12
			paintAboutGlyphMatrix(c, p, tk, mx, 12, mw, heroH-24, phase, progress)
		} else {
			paintAboutGlyphMatrix(c, p, tk, 12, 236, w-24, 136, phase, progress)
		}
	})

	y += heroH + 12

	// -------------------------------------------------------------------------
	// 2. 中段 Neo-Swiss 双列建筑网格：左「渠道与镜像源」 / 右「更新状态与自动检查」
	// -------------------------------------------------------------------------
	twoCol := w >= 580
	colGap := float32(12)
	cardH := float32(218)
	colW := w
	if twoCol {
		colW = (w - colGap) / 2
	}

	gridY := y + gridShift
	// 左卡：更新渠道 + 更新源（扁平 1px divider 分隔，绝不卡片套卡片）
	neoSwissCard(c, tk, x, gridY, colW, cardH, tk.card).Children(func() {
		// 区块 1：更新渠道
		nsLabel(c, "更新渠道", 20, 16, colW-40, 13, 600, Col(tk.textPrimary))

		chSelected := 0
		if channel == "beta" {
			chSelected = 1
		}
		neoSwissSegmented(c, p, tk, "about-channel", 20, 42, colW-40,
			[]string{"正式版", "测试版"}, []string{"更新渠道正式版", "更新渠道测试版"},
			chSelected, locked, func(i int) {
				target := "stable"
				if i == 1 {
					target = "beta"
				}
				if !locked && channel != target {
					a.command("updateChannel", target)
				}
			})

		chDetail := "默认渠道 · 获取稳定的正式版本"
		if channel == "beta" {
			chDetail = "提前体验测试版本，同时接收正式版"
		}
		if locked {
			chDetail = "当前更新任务完成或取消后可切换渠道"
		}
		nsLabel(c, chDetail, 20, 85, colW-40, 11.5, 400, tk.textSecondary)

		// 1px 静态分割线
		ui.Box(c).Absolute().Left(20).Top(110).Width(colW - 40).Height(1).Background(tk.divider).IgnoreInput(true)

		// 区块 2：更新源（仅展示 GITCODE / GITHUB，Gitee 保留为后端内置源）
		nsLabel(c, "更新源", 20, 122, colW-40, 13, 600, Col(tk.textPrimary))

		sourceIDs := []string{"gitcode", "github"}
		srcSelected := 0
		for i, id := range sourceIDs {
			if source == id {
				srcSelected = i
			}
		}
		neoSwissSegmented(c, p, tk, "software-update-source", 20, 148, colW-40,
			[]string{"GITCODE", "GITHUB"}, []string{"GITCODE", "GITHUB"},
			srcSelected, locked, func(i int) {
				if !locked && a.Connected && sourceIDs[i] != source {
					a.command("updateSource", sourceIDs[i])
				}
			})

		srcDetail := "优先使用所选源，异常时自动切换 · 默认 GITCODE"
		if locked {
			srcDetail = "当前更新任务完成或取消后可切换更新源"
		}
		nsLabel(c, srcDetail, 20, 191, colW-40, 11.5, 400, tk.textSecondary)
	})

	// 右卡：更新状态、实时进度轨 + 自动检查更新
	rightX := x
	rightY := gridY + cardH + colGap
	if twoCol {
		rightX = x + colW + colGap
		rightY = gridY
	}

	statusTitle := leafUpdateStatus(phase)
	if v := leafStr(u["version"], ""); v != "" && phase != "idle" {
		statusTitle += "  " + v
	}
	statusInk := Col(tk.textPrimary)
	if phase == "failed" {
		statusInk = Col(tk.statusDanger)
	}

	message := leafStr(u["message"], "检查此渠道可用的新版本")
	if message == "" {
		message = "检查此渠道可用的新版本"
	}
	if phase == "downloading" {
		message = fmt.Sprintf("已下载 %.1f MB", received/1048576)
		if total > 0 {
			message += fmt.Sprintf(" / %.1f MB（%.0f%%）", total/1048576, progress*100)
		} else {
			message += " · 总大小未知"
		}
	}

	badgeLabel := aboutPhaseBadge(phase)
	badgeBg := tk.accentSoft
	badgeFg := Col(tk.accent)
	if phase == "ready" || phase == "completed" {
		badgeBg = AlphaCol(tk.statusSuccess, 0.14)
		badgeFg = Col(tk.statusSuccess)
	} else if phase == "failed" {
		badgeBg = AlphaCol(tk.statusDanger, 0.14)
		badgeFg = Col(tk.statusDanger)
	} else if phase == "idle" {
		badgeBg = Col(tk.control)
		badgeFg = tk.textSecondary
	}

	neoSwissCard(c, tk, rightX, rightY, colW, cardH, tk.card).Children(func() {
		// 状态标题与右侧紧凑纯色胶囊
		nsLabel(c, statusTitle, 20, 18, colW-100, 15, 700, statusInk)

		ui.Box(c).Absolute().Left(colW - 76).Top(17).Width(56).Height(22).
			Radius(6).Background(badgeBg).IgnoreInput(true).Children(func() {
			nsCentered(c, badgeLabel, 0, 0, 56, 22, 11.5, 600, badgeFg)
		})

		// 详情消息
		nsLabel(c, message, 20, 50, colW-40, 12, 400, tk.textSecondary)

		// 实时进度轨 / 扫描动画轨
		paintNeoSwissProgress(c, p, tk, 20, 84, colW-40, phase, progress)

		// 进度条下方简洁单行说明（保持左右双卡视觉密度均衡）
		subHint := "多源自动容灾 · 安装包完整性自动校验"
		if phase == "downloading" && total > 0 {
			subHint = fmt.Sprintf("当前进度 %.0f%% · 校验通过后可一键重启安装", progress*100)
		} else if phase == "ready" {
			subHint = "更新包已校验完成，点击重启并安装生效"
		} else if locked {
			subHint = "更新流程进行中，请勿关闭电源"
		}
		if phase == "ready" && !wideHero {
			neoSwissButton(c, tk, "取消就绪的更新", 20, 96, 84, 28, "取消更新",
				false, true, func() { a.command("updateCancel", nil) })
		} else {
			nsLabel(c, subHint, 20, 100, colW-40, 11.5, 400, tk.textUnit)
		}

		// 1px 分割线 + 自动检查更新行
		ui.Box(c).Absolute().Left(20).Top(132).Width(colW - 40).Height(1).Background(tk.divider).IgnoreInput(true)

		on := a.leafBool("AutoCheckUpdatesEnabled", true)
		nsLabel(c, "自动检查更新", 20, 150, colW-104, 13.5, 600, Col(tk.textPrimary))
		nsLabel(c, "后台静默检查，下载和安装由你确认", 20, 174, colW-104, 11.5, 400, tk.textSecondary)
		Switch(c, p, "自动检查更新", colW-64, 161, on, func() {
			a.pushNative("AutoCheckUpdatesEnabled", !on)
		})
	})

	if twoCol {
		y += cardH + 12
	} else {
		y += cardH*2 + colGap + 12
	}

	// -------------------------------------------------------------------------
	// 3. 底部瑞士规格信息与动效快捷条（单行 64px，等宽数字对齐，无神秘小字）
	// -------------------------------------------------------------------------
	footH := float32(64)
	footY := y + footShift
	neoSwissCard(c, tk, x, footY, w, footH, tk.card).Children(func() {
		items := [3][2]string{
			{"当前版本", version},
			{"更新渠道", channelLabel},
			{"优先镜像", sourceLabel},
		}
		replayW := float32(118)
		infoAreaW := w - replayW - 36
		cellW := infoAreaW / 3
		for i, item := range items {
			ix := 20 + float32(i)*cellW
			if i > 0 {
				ui.Box(c).Absolute().Left(ix - 10).Top(16).Width(1).Height(32).Background(tk.divider).IgnoreInput(true)
			}
			nsLabel(c, item[0], ix, 13, cellW-14, 11.5, 400, tk.textSecondary)
			nsLabel(c, item[1], ix, 32, cellW-14, 13, 600, Col(tk.textPrimary))
		}

		// 右侧一键重播全屏字符矩阵拼字开屏动画
		neoSwissButton(c, tk, "重播开屏动画", w-replayW-16, 14, replayW, 36, "重播开屏动画",
			false, true, func() {
				a.signaturePending = true
				a.signatureStart = time.Time{}
				a.Refresh()
			})
	})

	return y + footH + 16
}
