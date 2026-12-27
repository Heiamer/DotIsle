package ui

import (
	"math"
	"time"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// All animation is opt-in and bounded. Offline audition values never enter the
// real settings, even when a connection arrives halfway through the preview.
type musicStage60 struct {
	start       time.Time
	playing     bool
	elapsed     time.Duration
	plain       bool
	demo        [3]*bool
	preview     string
	layers      lyricLayers60
	wordPreview string
}

var lineModes60 = [...]string{"Slide", "Scatter", "Ink", "Flip", "Curtain", "Wave", "Zoom", "Comet"}

func (a *App) linePicker60(t *tokens60, x, y, w float32) string {
	live := a.Connected
	mode := a.islandString("LyricTransition", "Slide")
	if !live && a.musicStage.preview != "" {
		mode = a.musicStage.preview
	}
	selected := 0
	for i, name := range lineModes60 {
		if name == mode {
			selected = i
		}
	}
	choose := func(i int) {
		if live != a.Connected {
			return
		}
		m := &a.musicStage
		if live {
			a.pushNative("LyricTransition", lineModes60[i])
		} else {
			m.preview = lineModes60[i]
		}
		if a.Page == PageHome && !t.reducedMotion {
			m.plain, m.playing = false, true
			m.start, m.elapsed = time.Time{}, stageDuration60/2-250*time.Millisecond
		}
		a.requestRebuild()
	}
	const gap = 6
	cell := (w - 3*gap) / 4
	for i, name := range []string{"轻移", "星散", "潮墨", "翻页", "启幕", "风弦", "推镜", "流萤"} {
		i := i
		kind := ButtonKindInset
		if i == selected {
			kind = ButtonKindPrimary
		}
		Button60(t, "lyric-mode-"+lineModes60[i], x+float32(i%4)*(cell+gap), y+float32(i/4)*36, cell, 30, name, "", kind, true, func() { choose(i) }).AccessSelected(i == selected)
	}
	return lineModes60[selected]
}

var musicOptions60 = [...]struct {
	key, name, detail string
	initial           bool
}{
	{"WordHighlight", "逐字高亮", "跟随歌词时间轴逐字点亮", true},
	{"LyricColorFromCover", "封面取色", "用封面色点亮已唱部分", true},
	{"MusicGlowEnabled", "音乐光晕", "在经典岛外沿铺一层柔光", false},
}

const stageDuration60 = 8 * time.Second

func (a *App) musicStageView60(t *tokens60, x, y, w float32) float32 {
	m := &a.musicStage
	now := ui.Current().Now()
	if m.playing {
		if m.start.IsZero() {
			m.start = now.Add(-m.elapsed)
		}
		m.elapsed = max(time.Duration(0), now.Sub(m.start))
		if m.elapsed >= stageDuration60 || (a.Win != nil && a.ShowCenter != nil && !a.centerVisible) {
			m.start = time.Time{}
			m.playing = false
			m.elapsed = 0
		} else {
			a.requestAnimFrame()
		}
	}
	phase := float64(m.elapsed) / float64(stageDuration60)
	if !m.playing && m.elapsed == 0 {
		phase = .28
	}
	const gap, height = 16, 374
	panelW := min(float32(340), max(float32(292), w*.35))
	stageW := w - panelW - gap
	px, py := x+stageW+gap, y
	if stageW < 374 {
		stageW, panelW, px, py = w, w, x, y+height+gap
	}
	_, _, wordH := wordPickerSize60(panelW - 40)
	panelH := max(float32(height), 160+wordH+40)
	card60(t, px, py, panelW, panelH, themes.RadiusCard60)
	heading60("音乐动效", px+20, py+16, 17, t.text, panelW-128)
	hint := "离线试用"
	if a.Connected {
		hint = "实时设置"
	}
	rightLabel60(hint, px+panelW-104, py+20, 84, 12, t.secondary, false)
	var effects [3]bool
	for i, opt := range musicOptions60 {
		i, opt := i, opt
		on := a.leafBool(opt.key, opt.initial)
		if !a.Connected && m.demo[i] != nil {
			on = *m.demo[i]
		}
		effects[i] = on
		yy := py + 39 + float32(i)*30
		if i > 0 {
			rule60(t, px+20, yy, panelW-40)
		}
		label60(opt.name, px+20, yy+7, 14, t.text, 500, panelW-96)
		live := a.Connected
		toggle60(t, px+panelW-60, yy+3, on, func() {
			m.plain = false
			if live && a.Connected {
				a.pushNative(opt.key, !on)
			} else if !live && !a.Connected {
				v := !on
				m.demo[i] = &v
			}
			a.requestRebuild()
		}).Key("stage-" + opt.key).Label(opt.name).AccessSelected(on)
	}
	rule60(t, px+20, py+130, panelW-40)
	label60("逐字动效", px+20, py+137, 14, t.text, 500, 80)
	rightLabel60("需逐字时间轴", px+panelW-152, py+139, 132, 11, t.secondary, false)
	word := a.wordPicker60(t, px+20, py+160, panelW-40)
	Button60(t, "stage-motion", px+20, py+160+wordH+6, panelW-40, 28, "光效与动效设置", "arrow_forward", ButtonKindSecondary, true, func() { a.openUnifiedIslandSetting(131) })

	card60(t, x, y, stageW, height, themes.RadiusCard60)
	if m.plain {
		effects = [3]bool{}
	}
	label60("歌词切换", x+16, y+221, 13, t.text, 500, 64)
	mode := a.linePicker60(t, x+86, y+198, stageW-102)
	label60("叠加特效", x+16, y+283, 13, t.text, 500, 64)
	layers := a.lyricLayers60(t, x+86, y+276, stageW-102)
	if m.plain || t.reducedMotion || ui.Current().Preferences().ReduceMotion {
		mode, word = "", "None"
		layers = lyricLayers60{}
	}
	a.musicScene60(x+12, y+12, stageW-24, 174, phase, effects, mode, word, layers)
	action := "播放示例"
	if m.playing {
		action = "暂停示例"
	} else if m.elapsed > 0 {
		action = "继续示例"
	}
	Button60(t, "stage-play", x+14, y+320, 94, 36, action, "", ButtonKindPrimary, true, func() {
		m.playing = !m.playing
		m.start = time.Time{}
		a.requestRebuild()
	})
	ProgressBar60(t, x+124, y+336, stageW-310, 4, float32(phase), t.blue)
	segmented60(t, []string{"原样", "效果"}, x+stageW-170, y+320, 156, 36, boolInt(!m.plain), func(i int) {
		m.plain = i == 0
		a.requestRebuild()
	})
	return py + panelH
}

// musicScene60 渲染深空摄影级桌面实景与物理液态玻璃灵动岛动态监视器。
// 彻底取代早期矢量简笔画风景：呈现深空流体极光壁纸、微缩桌面顶栏、拟真双对角菲涅尔玻璃胶囊、
// 黑胶/实时专辑封面、精准逐字动效锚点与底部光学参数标尺。
func (a *App) musicScene60(x, y, w, h float32, phase float64, fx [3]bool, mode, word string, layers lyricLayers60) {
	accent := uint32(0x7CC7FF)
	ambientA := uint32(0x285496)
	ambientB := uint32(0x3B2D6E)
	if fx[1] {
		accent = 0xE5B869
		ambientA = 0x8F5E24
		ambientB = 0x3A2E5E
	}
	breath := 0.5 + 0.5*math.Sin(phase*math.Pi*4)

	scene := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(8), s.Overflow(s.Clip), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.10))).IgnoreInput(true)
	scene.Draw(func(p *ui.Painter, r ui.Rect) {
		// 1) 深空工作室级摄影暗色基底渐变
		p.FillGradient(r, ui.LinearGradient{Angle: 145, Stops: []ui.GradientStop{
			{At: 0, Color: Col(0x0B0D13)},
			{At: 0.48, Color: Col(0x111520)},
			{At: 1, Color: Col(0x0A0B0F)},
		}}, 8)

		// 2) 柔和深空流体极光光斑（多层大半径低透明柔焦叠加，无廉价硬边圆）
		glowBoost := 1.0
		if fx[2] {
			glowBoost = 1.45 + 0.25*breath
		}
		orbs := []struct {
			cx, cy, rad float32
			col         uint32
			alpha       float64
		}{
			{r.X + r.W*0.24, r.Y + r.H*0.28, r.W * 0.44, ambientA, 0.16 * glowBoost},
			{r.X + r.W*0.78, r.Y + r.H*0.74, r.W * 0.46, ambientB, 0.18 * glowBoost},
			{r.X + r.W*0.52, r.Y + r.H*0.48, r.W * 0.34, accent, 0.08 * glowBoost},
		}
		for _, o := range orbs {
			for k := 0; k < 4; k++ {
				frac := float32(1.0 - float64(k)*0.22)
				rad := o.rad * frac
				p.Fill(ui.Rect{X: o.cx - rad/2, Y: o.cy - rad/2, W: rad, H: rad}, AlphaCol(o.col, o.alpha*0.36), rad/2)
			}
		}

		// 3) 精密光学暗网格参考底纹（32px 步进，极低透明增强工业精密感）
		for gx := r.X + 32; gx < r.X+r.W; gx += 32 {
			p.Fill(ui.Rect{X: gx, Y: r.Y, W: 1, H: r.H}, AlphaCol(0xFFFFFF, 0.022), 0)
		}
		for gy := r.Y + 26; gy < r.Y+r.H; gy += 28 {
			p.Fill(ui.Rect{X: r.X, Y: gy, W: r.W, H: 1}, AlphaCol(0xFFFFFF, 0.022), 0)
		}

		// 4) 顶部微缩桌面环境状态栏（24px 半透压条，营造真实屏幕顶部悬浮既视感）
		p.Fill(ui.Rect{X: r.X, Y: r.Y, W: r.W, H: 24}, AlphaCol(0x000000, 0.34), 0)
		p.Fill(ui.Rect{X: r.X, Y: r.Y + 24, W: r.W, H: 1}, AlphaCol(0xFFFFFF, 0.06), 0)

		// 右上角微缩系统托盘图标（信号条 + 电池轮廓）
		tx := r.X + r.W - 56
		for bi := 0; bi < 3; bi++ {
			bh := 4 + float32(bi)*2.5
			p.Fill(ui.Rect{X: tx + float32(bi)*4.5, Y: r.Y + 16 - bh, W: 2.5, H: bh}, AlphaCol(0xEDEDF0, 0.58), 1)
		}
		bx := r.X + r.W - 34
		p.Border(ui.Rect{X: bx, Y: r.Y + 8, W: 16, H: 9}, AlphaCol(0xEDEDF0, 0.58), 1, 2)
		p.Fill(ui.Rect{X: bx + 2, Y: r.Y + 10, W: 10, H: 5}, AlphaCol(0xEDEDF0, 0.65), 1)
		p.Fill(ui.Rect{X: bx + 17, Y: r.Y + 10.5, W: 1.5, H: 4}, AlphaCol(0xEDEDF0, 0.50), 0.75)

		// 5) 底部摄影级反光台面高光线（托起悬浮胶囊空间感）
		p.FillGradient(ui.Rect{X: r.X + r.W*0.16, Y: r.Y + r.H - 38, W: r.W * 0.68, H: 1}, ui.LinearGradient{
			Angle: 90,
			Stops: []ui.GradientStop{
				{At: 0, Color: AlphaCol(accent, 0)},
				{At: 0.5, Color: AlphaCol(accent, 0.24)},
				{At: 1, Color: AlphaCol(accent, 0)},
			},
		}, 0)
	})

	scene.Children(func() {
		// 顶栏左侧：实时状态绿点 + 简洁专业监视器标题
		ui.Box().Style(s.Position(s.Absolute), s.Left(12), s.Top(9), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(0x30D158))).IgnoreInput(true)
		label60("音乐岛  /  实时物理玻璃监视器", 24, 5, 11.5, 0xD4D4DC, 500, w-120)

		// 中央悬浮灵动岛胶囊（精准 296×60，内部坐标系严格对齐 stageWord60 x=62+i*21 锚点）
		const width = 296
		cx, cy := (w-width)/2, (h-60)/2-2

		// 外部呼吸光晕层（开启音乐光晕时呈现细腻多层光学扩散）
		if fx[2] {
			glowPad := float32(7 + 2.5*breath)
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(cx-glowPad), s.Top(cy-glowPad),
				s.Width(width+glowPad*2), s.Height(60+glowPad*2), s.Radius(30+glowPad),
				s.Background(AlphaCol(accent, 0.14+0.05*breath)),
			).IgnoreInput(true)
		}

		// 物理液态玻璃胶囊主体（底部真实投影 + 半透折射底 + 双对角菲涅尔边光 + 顶沿镜面光泽）
		isle := ui.Box().Style(
			s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(width), s.Height(60), s.Radius(30),
			s.Shadow(s.BoxShadow{X: 0, Y: 10, Blur: 24, Spread: 0, Color: AlphaCol(0x000000, 0.58)}),
		)
		isle.Draw(func(p *ui.Painter, r ui.Rect) {
			// 拟真液态玻璃折射底：暗曜石半透纵深渐变（折射透出底层极光）
			p.FillGradient(r, ui.LinearGradient{Angle: 155, Stops: []ui.GradientStop{
				{At: 0, Color: AlphaCol(0x202432, 0.84)},
				{At: 0.45, Color: AlphaCol(0x11131B, 0.90)},
				{At: 1, Color: AlphaCol(0x181B26, 0.86)},
			}}, 30)
			// 顶部内沿 1px 玻璃镜面折射亮带
			p.FillGradient(ui.Rect{X: r.X + 26, Y: r.Y + 1, W: r.W - 52, H: 1.5}, ui.LinearGradient{
				Angle: 90,
				Stops: []ui.GradientStop{
					{At: 0, Color: AlphaCol(0xFFFFFF, 0.04)},
					{At: 0.32, Color: AlphaCol(0xFFFFFF, 0.34)},
					{At: 0.68, Color: AlphaCol(accent, 0.24)},
					{At: 1, Color: AlphaCol(0xFFFFFF, 0.04)},
				},
			}, 1)
			// 底部反光微边缘（模拟双对角菲涅尔锐利边光）
			p.FillGradient(ui.Rect{X: r.X + 36, Y: r.Y + r.H - 2, W: r.W - 72, H: 1.2}, ui.LinearGradient{
				Angle: 90,
				Stops: []ui.GradientStop{
					{At: 0, Color: AlphaCol(0xFFFFFF, 0)},
					{At: 0.72, Color: AlphaCol(0xFFFFFF, 0.22)},
					{At: 1, Color: AlphaCol(0xFFFFFF, 0)},
				},
			}, 1)
			// 外圈 1px 精密玻璃发丝轮廓
			p.Border(r, AlphaCol(0xFFFFFF, 0.18), 1, 30)
			if fx[2] {
				p.Border(ui.Rect{X: r.X - 1, Y: r.Y - 1, W: r.W + 2, H: r.H + 2}, AlphaCol(accent, 0.32+0.12*breath), 1.2, 31)
			}
		})

		isle.Children(func() {
			lyricLayerPreview60(layers, phase*stageDuration60.Seconds())

			// 左侧 40×40 专辑封面：连接真实播放器时直接渲染真封面，离线时呈现精致深空黑胶质感封面
			if bmp := a.coverBitmap(); bmp != nil {
				ui.Image(bmp).Fit(ui.Cover).Style(
					s.Position(s.Absolute), s.Left(12), s.Top(10), s.Width(40), s.Height(40), s.Radius(11),
					s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.22)),
				)
			} else {
				art := ui.Box().Style(s.Position(s.Absolute), s.Left(12), s.Top(10), s.Width(40), s.Height(40), s.Radius(11))
				art.Draw(func(p *ui.Painter, r ui.Rect) {
					// 精密黑胶唱片封套底色（随封面取色自动呼应）
					p.FillGradient(r, ui.LinearGradient{Angle: 135, Stops: []ui.GradientStop{
						{At: 0, Color: Col(ambientA)},
						{At: 0.55, Color: Col(0x161822)},
						{At: 1, Color: Col(ambientB)},
					}}, 11)
					// 中心黑胶唱片与同心精密纹理环
					p.Fill(ui.Rect{X: r.X + 6, Y: r.Y + 6, W: 28, H: 28}, Col(0x0E1016), 14)
					p.Border(ui.Rect{X: r.X + 8.5, Y: r.Y + 8.5, W: 23, H: 23}, AlphaCol(0xFFFFFF, 0.14), 1, 11.5)
					p.Border(ui.Rect{X: r.X + 12, Y: r.Y + 12, W: 16, H: 16}, AlphaCol(0xFFFFFF, 0.09), 1, 8)
					// 唱芯金属暖色标牌
					p.Fill(ui.Rect{X: r.X + 15.5, Y: r.Y + 15.5, W: 9, H: 9}, Col(accent), 4.5)
					p.Fill(ui.Rect{X: r.X + 18.5, Y: r.Y + 18.5, W: 3, H: 3}, Col(0x0E1016), 1.5)
					// 玻璃高光外缘
					p.Border(r, AlphaCol(0xFFFFFF, 0.22), 1, 11)
				})
			}

			// 中部逐字与行切换歌词演示（精准保留 8 字锚点坐标系，全部 8 种行特效 + 15 种逐字动效完整实时运转）
			first, next := []rune("晚风穿过霓虹夜色"), []rune("星光落在琉璃海面")
			duration := .42
			if mode == "Slide" {
				duration = .28
			}
			u := min(1., max(0., (phase-.5)*stageDuration60.Seconds()/duration))
			mix := u * u * (3 - 2*u)
			for i, ch := range first {
				ink := uint32(0xF4F4F6)
				if fx[0] && float64(i) < math.Mod(phase*2, 1)*float64(len(first)) {
					ink = accent
				}
				glyph := func(r rune, dy, opacity, scale float64) {
					stageWord60(r, i, math.Mod(phase*2, 1)*float64(len(first)), word, ink, accent, dy, opacity, scale)
				}
				switch {
				case phase < .5:
					glyph(ch, 0, 1, 1)
				case u == 1 || mode == "":
					glyph(next[i], 0, 1, 1)
				case mode == "Flip":
					if u >= .5 {
						ch = next[i]
					}
					glyph(ch, 0, 1, max(.055, math.Abs(math.Cos(math.Pi*u))))
				case mode == "Ink":
					wave := min(1., max(0., mix*5-math.Abs(float64(i)-3.5)))
					glyph(ch, 0, 1-wave, 1)
					glyph(next[i], 0, wave, 1)
				case mode == "Curtain":
					if u < .5 {
						glyph(ch, 0, 1-2*u, 1)
					} else {
						glyph(next[i], 0, 2*u-1, .65+.35*(2*u-1))
					}
				case mode == "Wave":
					v := min(1., max(0., u*1.72-float64(i)*.72/7))
					lift := math.Sin(math.Pi * v)
					if v < .5 {
						glyph(ch, -6*lift, 1-.7*lift, 1)
					} else {
						glyph(next[i], 6*lift, 1-.7*lift, 1)
					}
				case mode == "Zoom":
					f, scale := 1-u/.36, 1+.13*u/.36
					if u >= .36 {
						ch = next[i]
						f = (u - .36) / .64
						scale = 1 - .18*(1-f)*(1-f)
					}
					gx := 135 + float32((float64(i)-3.5)*21*scale)
					centered60(string(ch), gx, 0, 21, 60, 18, ink, 600).Style(s.Opacity(float32(math.Sqrt(f))), s.ScaleX(float32(scale)), s.ScaleY(float32(scale)))
				case mode == "Comet":
					if float64(i)+.5 <= 8*mix {
						glyph(next[i], 0, 1, 1)
					} else {
						glyph(ch, 0, 1-mix, 1)
					}
					if i < 5 {
						power := 1 - .18*float64(i)
						d := float32(3.3 * power)
						ui.Box().Style(s.Position(s.Absolute), s.Left(62+float32(168*mix)-float32(3*i)), s.Top(41), s.Width(d), s.Height(d), s.Radius(d/2), s.Background(AlphaCol(accent, power*3.2*mix*(1-mix))))
					}
				case mode == "Scatter":
					if u < .38 {
						glyph(ch, -7*u/.38, 1-u/.38, 1)
					} else {
						glyph(next[i], 6*(1-u)/.62, (u-.38)/.62, 1)
					}
					for j := 0; j < 4; j++ {
						xx := 64 + i*21 + j*5
						yy := 29 + float32(2*(j%2)-1)*float32(3+mix*float64(8+(i*7+j)%12))
						ui.Box().Style(s.Position(s.Absolute), s.Left(float32(xx)), s.Top(yy), s.Width(2), s.Height(2), s.Radius(1), s.Background(AlphaCol(accent, 3.2*mix*(1-mix))))
					}
				default:
					fade := (1 - u) * (1 - u) * (1 - u)
					glyph(ch, -14*(1-fade), fade*fade, 1)
					glyph(next[i], 14*fade, 1-fade, 1)
				}
			}

			// 右侧 6 柱精密音频频谱
			for i := 0; i < 6; i++ {
				bar := float32(6 + 17*math.Abs(math.Sin(float64(i)*.7+phase*math.Pi*13)))
				ui.Box().Style(s.Position(s.Absolute), s.Left(244+float32(i)*6), s.Top(30-bar/2), s.Width(3), s.Height(bar), s.Radius(1.5), s.Background(Col(accent)))
			}
		})

		// 舞台底部精密光学参数与实时进度条（中文参数名，简洁专业）
		modeTag := "原样无特效"
		if mode != "" {
			modeCN := map[string]string{
				"Slide": "轻移", "Scatter": "星散", "Ink": "潮墨", "Flip": "翻页",
				"Curtain": "启幕", "Wave": "风弦", "Zoom": "推镜", "Comet": "流萤",
			}[mode]
			if modeCN == "" {
				modeCN = mode
			}
			modeTag = "切换 " + modeCN
		}
		wordTag := "逐字 静止"
		if word != "" && word != "None" {
			wordCN := word
			for _, wm := range wordModes60 {
				if wm.key == word {
					wordCN = wm.title
					break
				}
			}
			wordTag = "逐字 " + wordCN
		}
		meta := modeTag + "  ·  " + wordTag + "  ·  深空磨砂凝光玻璃"
		label60(meta, 14, h-24, 11, 0x9A9AA8, 400, w-120)
		// 底部右侧实时时间轴进度数字
		sec := phase * stageDuration60.Seconds()
		rightLabel60(clock60(sec)+" / "+clock60(stageDuration60.Seconds()), w-102, h-24, 88, 11, 0x9A9AA8, false)
	})
}
