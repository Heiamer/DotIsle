package ui

import (
	"image"
	"image/color"
	"image/png"
	"math"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// All animation is opt-in and bounded. Offline audition values never enter the
// real settings, even when a connection arrives halfway through the preview.
type musicStage60 struct {
	start           time.Time
	playing         bool
	userPaused      bool
	elapsed         time.Duration
	plain           bool
	expandedDemo    bool
	useExample      bool
	native          motionFrames60
	demo            [3]*bool
	preview         string
	materialPreview string
	layers          lyricLayers60
	wordPreview     string

	// 在线点击特效芯片时的短乐观显示状态，避免异步 IPC 往返延迟导致预演画面滞后或错过转场窗口
	liveLine       string
	liveLineBase   string
	liveLineAt     time.Time
	liveWord       string
	liveWordBase   string
	liveWordAt     time.Time
	liveMat        string
	liveMatBase    string
	liveMatAt      time.Time
	liveLayers     lyricLayers60
	liveLayersBase lyricLayers60
	liveLayersAt   [4]time.Time
}

var lineModes60 = [...]string{"Slide", "Scatter", "Ink", "Flip", "Curtain", "Wave", "Zoom", "Comet"}
var lineModeNames60 = [...]string{"轻移", "星散", "潮墨", "翻页", "启幕", "风弦", "推镜", "流萤"}

func lineModeTitle60(key string) string {
	for i, name := range lineModes60 {
		if name == key {
			return lineModeNames60[i]
		}
	}
	return "轻移"
}

func materialTitle60(key string) string {
	for _, opt := range materialOptions {
		if opt[1] == key {
			return opt[0]
		}
	}
	return "曜黑哑光"
}

// trayPill60 在统一内嵌凹槽中渲染无边框静音选项，仅选中项亮起悬浮胶囊，消除满屏方框按钮堆砌。
func trayPill60(t *tokens60, key, label, text string, x, y, w, h float32, selected, enabled bool, accent uint32, dot bool, onClick func()) *ui.Element {
	if accent == 0 {
		accent = t.blue
	}
	btn := ui.ButtonBase().Key("btn60-"+key).Label(label).AccessSelected(selected).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(themes.RadiusControl60), s.Justify(s.Center), s.Align(s.Center),
		s.Background(s.Transparent),
	)
	if selected {
		bg := Col(t.controlSelected)
		if t.dark {
			bg = activeFill60(t)
		}
		btn.Style(s.Background(bg))
		if t.highContrast {
			btn.Style(s.BorderWidth(1), s.BorderColor(Col(accent)))
		} else {
			btn.Style(
				s.BorderWidth(1), s.BorderColor(AlphaCol(accent, 0.28)),
				s.Shadow(s.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha)}),
			)
		}
	}
	if enabled {
		btn.Style(s.Cursor(s.CursorPointer), s.Pressed(s.Scale(0.97)), poseOnlySnappy)
		if !selected {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		if onClick != nil {
			btn.OnClick(wrapClick(onClick))
		}
	} else {
		btn.Disabled(true).DimDisabled(false).Style(s.Cursor(s.CursorDefault))
	}
	ink, weight := t.secondary, 400
	if !enabled {
		ink = t.muted
	} else if selected {
		ink, weight = accent, 600
	}
	btn.Children(func() {
		if dot {
			dotCol := accent
			if !selected && !enabled {
				dotCol = t.muted
			}
			tw := textWidth60(text, 12.5)
			startX := max(float32(6), (w-(tw+14))/2)
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(startX), s.Top((h-6)/2), s.Width(6), s.Height(6), s.Radius(3),
				s.Background(Col(dotCol)),
			).IgnoreInput(true)
			label60(text, startX+11, (h-16)/2, 12.5, ink, weight, w-startX-14).IgnoreInput(true)
			return
		}
		centered60(text, 0, 0, w, h, 12.5, ink, weight).IgnoreInput(true)
	})
	return &btn
}

// drawMiniBarGlyph60 在进度条样式小卡片内绘制各样式的真实微型图形预览。
func drawMiniBarGlyph60(p *ui.Painter, r ui.Rect, styleKey string, fg, track s.Color) {
	cy := r.Y + r.H/2
	x0, x1 := r.X+4, r.X+r.W-4
	span := max(float32(12), x1-x0)
	split := x0 + span*0.58
	switch styleKey {
	case "Wavy":
		var bgPath, fgPath ui.Path
		const steps = 16
		for i := 0; i <= steps; i++ {
			u := float32(i) / steps
			px := x0 + span*u
			py := cy + float32(math.Sin(float64(u)*math.Pi*4))*2.4
			if i == 0 {
				bgPath.MoveTo(px, py)
				fgPath.MoveTo(px, py)
			} else {
				bgPath.LineTo(px, py)
				if px <= split {
					fgPath.LineTo(px, py)
				}
			}
		}
		p.StrokePath(&bgPath, 1.8, track)
		p.StrokePath(&fgPath, 2.0, fg)
	case "Thin":
		p.Fill(ui.Rect{X: x0, Y: cy - 1, W: span, H: 2}, track, 1)
		p.Fill(ui.Rect{X: x0, Y: cy - 1, W: split - x0, H: 2}, fg, 1)
	case "Thick":
		p.Fill(ui.Rect{X: x0, Y: cy - 3.5, W: span, H: 7}, track, 3.5)
		p.Fill(ui.Rect{X: x0, Y: cy - 3.5, W: split - x0, H: 7}, fg, 3.5)
	case "Rounded":
		p.Fill(ui.Rect{X: x0, Y: cy - 2.5, W: span, H: 5}, track, 2.5)
		p.Fill(ui.Rect{X: x0, Y: cy - 2.5, W: split - x0, H: 5}, fg, 2.5)
	case "Gradient":
		p.Fill(ui.Rect{X: x0, Y: cy - 2, W: span, H: 4}, track, 2)
		p.Fill(ui.Rect{X: x0, Y: cy - 2, W: (split - x0) * 0.55, H: 4}, fg.Alpha(0.55), 2)
		p.Fill(ui.Rect{X: x0 + (split-x0)*0.35, Y: cy - 2, W: (split - x0) * 0.65, H: 4}, fg, 2)
	case "Segmented":
		const segs = 5
		const gap float32 = 2.5
		sw := (span - gap*float32(segs-1)) / segs
		for i := 0; i < segs; i++ {
			col := track
			if i < 3 {
				col = fg
			}
			p.Fill(ui.Rect{X: x0 + float32(i)*(sw+gap), Y: cy - 2, W: sw, H: 4}, col, 1.5)
		}
	case "Dots":
		const dots = 6
		step := span / float32(dots-1)
		for i := 0; i < dots; i++ {
			col := track
			if i < 4 {
				col = fg
			}
			p.Fill(ui.Rect{X: x0 + float32(i)*step - 2, Y: cy - 2, W: 4, H: 4}, col, 2)
		}
	default:
		p.Fill(ui.Rect{X: x0, Y: cy - 1.75, W: span, H: 3.5}, track, 1.75)
		p.Fill(ui.Rect{X: x0, Y: cy - 1.75, W: split - x0, H: 3.5}, fg, 1.75)
	}
}

// drawMiniThumbGlyph60 在滑块样式芯片左侧绘制对应的微型形状符号，一眼可辨。
func drawMiniThumbGlyph60(p *ui.Painter, r ui.Rect, thumbKey string, fg s.Color) {
	cx, cy := r.X+r.W/2, r.Y+r.H/2
	switch thumbKey {
	case "None":
		var line ui.Path
		line.MoveTo(cx-4, cy+4).LineTo(cx+4, cy-4)
		p.StrokePath(&line, 1.5, fg.Alpha(0.6))
	case "Pill":
		p.Fill(ui.Rect{X: cx - 5, Y: cy - 2.6, W: 10, H: 5.2}, fg, 2.6)
	case "Circle", "Default":
		rad := float32(3.8)
		if thumbKey == "Default" {
			rad = 2.6
		}
		p.Fill(ui.Rect{X: cx - rad, Y: cy - rad, W: rad * 2, H: rad * 2}, fg, rad)
	case "Square":
		p.Fill(ui.Rect{X: cx - 3.6, Y: cy - 3.6, W: 7.2, H: 7.2}, fg, 1.5)
	case "Diamond", "Gem":
		var path ui.Path
		rx, ry := float32(4.2), float32(4.2)
		if thumbKey == "Gem" {
			rx, ry = 3.6, 4.8
		}
		path.MoveTo(cx, cy-ry).LineTo(cx+rx, cy).LineTo(cx, cy+ry).LineTo(cx-rx, cy).Close()
		p.FillPath(&path, fg)
	case "Triangle":
		var path ui.Path
		path.MoveTo(cx, cy-4.2).LineTo(cx+4.2, cy+3.6).LineTo(cx-4.2, cy+3.6).Close()
		p.FillPath(&path, fg)
	case "Pentagon":
		var path ui.Path
		for i := 0; i < 5; i++ {
			ang := -math.Pi/2 + float64(i)*2*math.Pi/5
			px, py := cx+float32(math.Cos(ang))*4.3, cy+float32(math.Sin(ang))*4.3
			if i == 0 {
				path.MoveTo(px, py)
			} else {
				path.LineTo(px, py)
			}
		}
		path.Close()
		p.FillPath(&path, fg)
	case "Heart":
		p.Fill(ui.Rect{X: cx - 4.2, Y: cy - 3.4, W: 4.5, H: 4.5}, fg, 2.25)
		p.Fill(ui.Rect{X: cx - 0.3, Y: cy - 3.4, W: 4.5, H: 4.5}, fg, 2.25)
		var tri ui.Path
		tri.MoveTo(cx-4.0, cy-0.5).LineTo(cx+4.0, cy-0.5).LineTo(cx, cy+4.2).Close()
		p.FillPath(&tri, fg)
	case "Clover", "Flower", "Clover8", "Cookie", "Cookie12":
		petals := 4
		if thumbKey == "Flower" {
			petals = 5
		} else if thumbKey == "Cookie" || thumbKey == "Clover8" || thumbKey == "Cookie12" {
			petals = 6
		}
		for i := 0; i < petals; i++ {
			ang := float64(i) * 2 * math.Pi / float64(petals)
			px := cx + float32(math.Cos(ang))*2.3
			py := cy + float32(math.Sin(ang))*2.3
			p.Fill(ui.Rect{X: px - 2.0, Y: py - 2.0, W: 4.0, H: 4.0}, fg, 2.0)
		}
		p.Fill(ui.Rect{X: cx - 1.8, Y: cy - 1.8, W: 3.6, H: 3.6}, fg, 1.8)
	case "Puffy":
		p.Fill(ui.Rect{X: cx - 4.6, Y: cy - 1.2, W: 9.2, H: 4.6}, fg, 2.3)
		p.Fill(ui.Rect{X: cx - 3.0, Y: cy - 3.8, W: 5.2, H: 5.2}, fg, 2.6)
		p.Fill(ui.Rect{X: cx + 0.2, Y: cy - 2.6, W: 3.8, H: 3.8}, fg, 1.9)
	default: // Clam 等
		p.Fill(ui.Rect{X: cx - 4.4, Y: cy - 3.2, W: 8.8, H: 6.4}, fg, 3.2)
	}
}

func (a *App) linePicker60(t *tokens60, x, y, w float32) string {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricTransition", "Slide")
	mode := native
	if !live {
		if m.preview != "" {
			mode = m.preview
		}
	} else if a.onCommand == nil && m.liveLine != "" {
		if native != m.liveLineBase || ui.Current().Now().Sub(m.liveLineAt) > 800*time.Millisecond {
			m.liveLine = ""
		} else {
			mode = m.liveLine
		}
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
		if live {
			m.liveLine = lineModes60[i]
			m.liveLineBase = native
			m.liveLineAt = ui.Current().Now()
			a.pushNative("LyricTransition", lineModes60[i])
		} else {
			m.preview = lineModes60[i]
		}
		if a.Page == PageHome || a.Page == PageIsland60 {
			m.plain, m.userPaused, m.playing = false, false, true
			m.start, m.elapsed = time.Time{}, stageDuration60/2-180*time.Millisecond
		}
		a.requestRebuild()
	}
	const pad float32 = 3
	innerW := w - pad*2
	cols, cell := chipGrid60(innerW, len(lineModeNames60))
	trayH := chipGridH60(innerW, len(lineModeNames60)) + pad*2
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(trayH),
		s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)),
	).IgnoreInput(true)
	for i, name := range lineModeNames60 {
		i := i
		trayPill60(t, "lyric-mode-"+lineModes60[i], name, name,
			x+pad+float32(i%cols)*(cell+chipGap60), y+pad+float32(i/cols)*chipPitch60, cell, chipH60,
			i == selected, true, t.blue, false, func() { choose(i) })
	}
	return lineModes60[selected]
}

var musicOptions60 = [...]struct {
	key, name, detail string
	initial           bool
}{
	{"WordHighlight", "逐字高亮", "跟随歌词时间轴逐字点亮", true},
	{"LyricColorFromCover", "封面取色", "用封面色点亮已唱部分（默认纯白）", false},
	{"MusicGlowEnabled", "音乐光晕", "在经典岛外沿铺一层柔光", false},
}

const stageDuration60 = 8 * time.Second

const chipGap60, chipH60, chipPitch60 float32 = 6, 30, 36

// chipGrid60 fits equal chips into w: eight a row, or four when that is tight.
func chipGrid60(w float32, count int) (cols int, cell float32) {
	cols = 8
	if w < 520 {
		cols = 4
	}
	cols = max(1, min(cols, count, int((w+chipGap60)/(54+chipGap60))))
	return cols, (w - float32(cols-1)*chipGap60) / float32(cols)
}

func chipGridH60(w float32, count int) float32 {
	cols, _ := chipGrid60(w, count)
	return float32((count+cols-1)/cols)*chipPitch60 - chipGap60
}

func (a *App) musicStageView60(t *tokens60, x, y, w float32) float32 {
	m := &a.musicStage
	now := ui.Current().Now()
	sceneH := min(float32(320), max(float32(244), ui.Current().Size().Get().Height-516))
	visible := a.Win == nil || (a.centerVisible && !a.Win.IsMinimized())
	media, _ := a.State["media"].(map[string]any)
	canFollow := a.Connected && a.Win != nil && stateString(media, "", "title") != ""
	follow := canFollow && !m.useExample
	if follow {
		m.playing = false
		m.start = time.Time{}
	}
	// 进入动效预演页默认自动循环演示（除非用户手动点击暂停或开启系统减少动效）
	if visible && !follow && !m.userPaused && !m.playing && !t.reducedMotion && !ui.Current().Preferences().ReduceMotion {
		m.playing = true
		m.start = now.Add(-m.elapsed)
	}
	if m.playing {
		if !visible {
			m.playing = false
			m.start = time.Time{}
		} else {
			if m.start.IsZero() {
				m.start = now.Add(-m.elapsed)
			}
			m.elapsed = max(time.Duration(0), now.Sub(m.start))
			// 满 8 秒自动无缝循环播放
			if m.elapsed >= stageDuration60 {
				m.elapsed = m.elapsed % stageDuration60
				m.start = now.Add(-m.elapsed)
			}
			if !a.Connected || a.Win == nil {
				m.native.schedule(a, now.Add(time.Second/15))
			}
		}
	}
	phase := float64(m.elapsed) / float64(stageDuration60)
	if !m.playing && m.elapsed == 0 {
		phase = .28
	}
	const barH float32 = 34
	stageH := 12 + sceneH + 12 + barH + 12
	card60(t, x, y, w, stageH, 0)

	// The controls below own the values; draw them first, then the scene.
	var effects [3]bool
	for i, opt := range musicOptions60 {
		effects[i] = a.leafBool(opt.key, opt.initial)
		if !a.Connected && m.demo[i] != nil {
			effects[i] = *m.demo[i]
		}
	}
	mode, word, layers, end := a.stageControls60(t, x, y+stageH+themes.CardGap60, w, effects)
	if m.plain {
		effects = [3]bool{}
		mode, word = "", "None"
		layers = lyricLayers60{}
	}
	if visible {
		a.musicScene60(t, x+12, y+12, w-24, sceneH, phase, effects, mode, word, layers, follow)
	} else if m.native.active || m.native.cancel != nil {
		m.native.reset()
	}

	action, icon := "播放示例", "play_arrow"
	if m.playing {
		action, icon = "暂停示例", "pause"
	} else if m.elapsed > 0 {
		action = "继续示例"
	}
	barY := y + 12 + sceneH + 12
	if follow {
		action, icon = "切换示例", ""
	}
	Button60(t, "stage-play", x+12, barY, 104, barH, action, icon, ButtonKindSecondary, true, func() {
		if follow {
			m.useExample = true
		}
		m.playing = !m.playing
		m.userPaused = !m.playing
		m.start = time.Time{}
		a.requestRebuild()
	})
	segmented60(t, []string{"胶囊态", "展开卡"}, x+124, barY, 132, barH, boolInt(m.expandedDemo), func(i int) {
		m.expandedDemo = i == 1
		a.requestRebuild()
	})
	space := w - 432
	if canFollow && !follow && space >= 68 {
		Button60(t, "stage-follow", x+264, barY, min(space, 96), barH, "跟随播放", "", ButtonKindText, true, func() {
			m.useExample = false
			a.requestRebuild()
		})
	} else if space >= 80 {
		elapsed, duration := phase*stageDuration60.Seconds(), stageDuration60.Seconds()
		if follow {
			elapsed, _ = media["position"].(float64)
			duration, _ = media["duration"].(float64)
		}
		if duration > 0 {
			times := clock60(elapsed) + " / " + clock60(duration)
			width := textWidth60(times, 12) + 8
			if space > width+32 {
				ProgressBar60(t, x+268, barY+15, space-width-12, 4, float32(min(1, elapsed/duration)), t.blue)
			}
			if space >= width {
				rightLabel60(times, x+w-168-width, barY+9, width, 12, t.muted, false)
			}
		}
	}
	segmented60(t, []string{"原样", "效果"}, x+w-156, barY, 144, barH, boolInt(!m.plain), func(i int) {
		m.plain = i == 0
		a.requestRebuild()
	})
	return end
}

var stageProgressThumbs = append(append([][2]string{{"无滑块", "None"}}, leafProgressThumbs...),
	[2]string{"圆点", "Default"}, [2]string{"饼干", "Cookie"}, [2]string{"四叶", "Clover"}, [2]string{"八叶", "Clover8"},
	[2]string{"宝石", "Gem"}, [2]string{"三角", "Triangle"}, [2]string{"五角", "Pentagon"}, [2]string{"十二叶", "Cookie12"})

// stageProgressStyles60 保留给独立设置面板调用，使用极简下拉选择器替代按钮墙。
func (a *App) stageProgressStyles60(t *tokens60, x, y, w float32) float32 {
	const pad float32 = themes.CardPad60
	inner := w - 2*pad
	const height float32 = 46 + themes.RowHeight56 + 8
	card60(t, x, y, w, height, themes.RadiusCard60)
	top := cardHead60(t, "music_note", "播放进度样式", x, y, w)
	canEdit := a.Connected || a.onCommand != nil
	curBar := a.islandString("ProgressBarStyle", "Normal")
	curThumb := "None"
	if a.islandBool("ProgressBarThumbEnabled", false) {
		curThumb = a.islandString("ProgressBarThumb", "Pill")
	}
	barName, thumbName := "标准", "无滑块"
	for _, opt := range musicBarStyles {
		if opt[1] == curBar {
			barName = opt[0]
		}
	}
	for _, opt := range stageProgressThumbs {
		if opt[1] == curThumb {
			thumbName = opt[0]
		}
	}
	const singleW float32 = 110
	const dualW float32 = singleW*2 + 8
	label60("进度条与滑块", x+pad, top+10, 14, t.text, 500, inner-dualW-16)
	label60("条形 "+barName+" · 滑块 "+thumbName, x+pad, top+31, 12, t.secondary, 400, inner-dualW-16)
	barBtn := ui.PopoverMenuButton("条: "+barName, func(menu *ui.Menu) {
		for _, opt := range musicBarStyles {
			value, name := opt[1], opt[0]
			menu.Item(name).Checked(value == curBar).OnClick(func() { a.pushNative("ProgressBarStyle", value) })
		}
	}).Key("stage-bar-picker").Label("进度条样式").Style(
		s.Position(s.Absolute), s.Left(x+w-pad-dualW), s.Top(top+14), s.Width(singleW), s.Height(30),
	)
	thumbBtn := ui.PopoverMenuButton("点: "+thumbName, func(menu *ui.Menu) {
		for _, opt := range stageProgressThumbs {
			value, name := opt[1], opt[0]
			menu.Item(name).Checked(value == curThumb).OnClick(func() { a.pushNative("ProgressBarThumbSelection", value) })
		}
	}).Key("stage-thumb-picker").Label("滑块样式").Style(
		s.Position(s.Absolute), s.Left(x+w-pad-singleW), s.Top(top+14), s.Width(singleW), s.Height(30),
	)
	if !canEdit {
		barBtn.Disabled(true)
		thumbBtn.Disabled(true)
	}
	return y + height
}

// motionPreset60 定义 4 套精选动效一键风格，让绝大多数用户一次点击即可完成搭配。
type motionPreset60 struct {
	key, title, desc string
	line, word       string
	bar, thumb       string
	layers           lyricLayers60
	accent           uint32
}

var motionPresets60 = [...]motionPreset60{
	{"classic", "纯净经典", "轻移 · 静止 · 标准", "Slide", "None", "Normal", "None", lyricLayers60{}, 0x3B82F6},
	{"bouncy", "灵动弹跳", "星散 · 弹跳 · 圆角", "Scatter", "Bounce", "Rounded", "Pill", lyricLayers60{}, 0x8B5CF6},
	{"poetic", "诗意流光", "潮墨 · 浮光 · 落樱", "Ink", "Glow", "Gradient", "Heart", lyricLayers60{false, false, true, false}, 0xEC4899},
	{"rhythm", "律动波浪", "风弦 · 波浪 · 星芒", "Wave", "Wave", "Wavy", "Circle", lyricLayers60{false, false, false, true}, 0x0EA5E9},
}

func (a *App) currentLineMode60() string {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricTransition", "Slide")
	mode := native
	if !live {
		if m.preview != "" {
			mode = m.preview
		}
	} else if a.onCommand == nil && m.liveLine != "" {
		if native != m.liveLineBase || ui.Current().Now().Sub(m.liveLineAt) > 800*time.Millisecond {
			m.liveLine = ""
		} else {
			mode = m.liveLine
		}
	}
	for _, name := range lineModes60 {
		if name == mode {
			return name
		}
	}
	return "Slide"
}

func (a *App) selectLineMode60(key string) {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricTransition", "Slide")
	if live {
		m.liveLine = key
		m.liveLineBase = native
		m.liveLineAt = ui.Current().Now()
		a.pushNative("LyricTransition", key)
	} else {
		m.preview = key
	}
	if a.Page == PageHome || a.Page == PageIsland60 {
		m.plain, m.userPaused, m.playing = false, false, true
		m.start, m.elapsed = time.Time{}, stageDuration60/2-180*time.Millisecond
	}
	a.requestRebuild()
}

func (a *App) currentWordMode60() string {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricWordMotion", "None")
	current := native
	if !live {
		if m.wordPreview != "" {
			current = m.wordPreview
		}
	} else if a.onCommand == nil && m.liveWord != "" {
		now := ui.Current().Now()
		if native != m.liveWordBase || now.Sub(m.liveWordAt) > 800*time.Millisecond {
			m.liveWord = ""
		} else {
			current = m.liveWord
		}
	}
	for _, opt := range wordModes60 {
		if opt.key == current {
			return opt.key
		}
	}
	return "None"
}

func (a *App) selectWordMode60(key string) {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricWordMotion", "None")
	if live {
		m.liveWord = key
		m.liveWordBase = native
		m.liveWordAt = ui.Current().Now()
		a.pushNative("LyricWordMotion", key)
	} else {
		m.wordPreview = key
	}
	if a.Page == PageHome || a.Page == PageIsland60 {
		m.plain, m.userPaused, m.playing = false, false, true
		m.start, m.elapsed = time.Time{}, 220*time.Millisecond
	}
	a.requestRebuild()
}

func (a *App) currentLyricLayers60() lyricLayers60 {
	var layers lyricLayers60
	m, live := &a.musicStage, a.Connected
	for i, opt := range lyricLayerOptions60 {
		nativeOn := a.leafBool(opt.key, false)
		on := nativeOn
		if !live {
			on = m.layers[i]
		} else if a.onCommand == nil && !m.liveLayersAt[i].IsZero() {
			if nativeOn != m.liveLayersBase[i] || ui.Current().Now().Sub(m.liveLayersAt[i]) > 800*time.Millisecond {
				m.liveLayersAt[i] = time.Time{}
			} else {
				on = m.liveLayers[i]
			}
		}
		layers[i] = on
	}
	return layers
}

func (a *App) toggleLyricLayer60(idx int) {
	if idx < 0 || idx >= len(lyricLayerOptions60) {
		return
	}
	m, live := &a.musicStage, a.Connected
	opt := lyricLayerOptions60[idx]
	cur := a.currentLyricLayers60()[idx]
	next := !cur
	if live {
		m.liveLayers[idx] = next
		m.liveLayersBase[idx] = cur
		m.liveLayersAt[idx] = ui.Current().Now()
		a.pushNative(opt.key, next)
	} else {
		m.layers[idx] = next
	}
	if (a.Page == PageHome || a.Page == PageIsland60) && next {
		m.plain, m.userPaused, m.playing = false, false, true
		m.start, m.elapsed = time.Time{}, stageDuration60/2-220*time.Millisecond
	}
	a.requestRebuild()
}

func (a *App) applyMotionPreset60(p motionPreset60) {
	a.selectLineMode60(p.line)
	a.selectWordMode60(p.word)
	curLayers := a.currentLyricLayers60()
	for i, want := range p.layers {
		if curLayers[i] != want {
			a.toggleLyricLayer60(i)
		}
	}
	if a.Connected || a.onCommand != nil {
		a.pushNative("ProgressBarStyle", p.bar)
		a.pushNative("ProgressBarThumbSelection", p.thumb)
	}
	a.pushToast("已应用「" + p.title + "」动效风格")
}

// stageStepBtn60 绘制原生下拉框两侧的紧凑 < / > 快捷切换按钮，方便边看舞台边逐个试看。
func stageStepBtn60(t *tokens60, key, label string, prev bool, x, y float32, enabled bool, onClick func()) {
	const sz float32 = 30
	btn := ui.ButtonBase().Key("btn60-"+key).Label(label).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(sz), s.Height(sz),
		s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)),
	)
	if enabled {
		btn.Style(s.Cursor(s.CursorPointer), s.Hover(s.Background(hoverFill60(t))), s.Pressed(s.Scale(0.94)), poseOnlySnappy)
		if onClick != nil {
			btn.OnClick(wrapClick(onClick))
		}
	} else {
		btn.Disabled(true).DimDisabled(false).Style(s.Cursor(s.CursorDefault))
	}
	ink := Col(t.secondary)
	if !enabled {
		ink = AlphaCol(t.muted, 0.35)
	}
	btn.Draw(func(p *ui.Painter, r ui.Rect) {
		cx, cy := r.X+r.W/2, r.Y+r.H/2
		var path ui.Path
		if prev {
			path.MoveTo(cx+2.2, cy-4.2).LineTo(cx-2.4, cy).LineTo(cx+2.2, cy+4.2)
		} else {
			path.MoveTo(cx-2.2, cy-4.2).LineTo(cx+2.4, cy).LineTo(cx-2.2, cy+4.2)
		}
		p.StrokePath(&path, 1.65, ink)
	})
}

// stageControls60 以「4 套一键风格 + 4 行极简原生下拉选择器」彻底替代 54 个平铺按钮。
func (a *App) stageControls60(t *tokens60, x, y, w float32, effects [3]bool) (mode, word string, layers lyricLayers60, end float32) {
	m := &a.musicStage
	mode = a.currentLineMode60()
	word = a.currentWordMode60()
	layers = a.currentLyricLayers60()
	canEdit := a.Connected || a.onCommand != nil
	curBar := a.islandString("ProgressBarStyle", "Normal")
	curThumb := "None"
	if a.islandBool("ProgressBarThumbEnabled", false) {
		curThumb = a.islandString("ProgressBarThumb", "Pill")
	}

	const pad float32 = themes.CardPad60
	inner := w - 2*pad

	// 卡片 1：精选风格预设（4 张轻卡片，点一下直接配齐动效组合）
	const presetCardH float32 = 42 + 64 + 14
	card60(t, x, y, w, presetCardH, themes.RadiusCard60)
	label60("一键风格", x+pad, y+13, 14, t.text, 600, 120)
	hint := "离线试用，不会改动桌面岛"
	if a.Connected {
		hint = "点击即生效 · 实时在上方舞台预演"
	}
	rightLabel60(hint, x+w-pad-230, y+14, 230, 12, t.muted, false)
	const presetGap float32 = 8
	presetW := (inner - presetGap*3) / 4
	for i, preset := range motionPresets60 {
		preset := preset
		active := mode == preset.line && word == preset.word && layers == preset.layers
		px := x + pad + float32(i)*(presetW+presetGap)
		py := y + 42
		btn := ui.ButtonBase().Key("btn60-motion-preset-"+preset.key).Label("动效风格 "+preset.title).AccessSelected(active).Style(
			s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(presetW), s.Height(64),
			s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)), s.Cursor(s.CursorPointer),
			s.Pressed(s.Scale(0.97)), poseOnlySnappy,
		)
		if active {
			bg := Col(t.controlSelected)
			if t.dark {
				bg = activeFill60(t)
			}
			btn.Style(s.Background(bg), s.BorderWidth(1.5), s.BorderColor(Col(t.blue)))
			if !t.highContrast {
				btn.Style(s.Shadow(s.BoxShadow{Y: 1, Blur: 4, Color: AlphaCol(t.blue, 0.20)}))
			}
		} else {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		btn.OnClick(wrapClick(func() { a.applyMotionPreset60(preset) }))
		btn.Children(func() {
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(12), s.Top(16), s.Width(8), s.Height(8), s.Radius(4),
				s.Background(Col(preset.accent)),
			).IgnoreInput(true)
			titleInk := t.text
			if active {
				titleInk = t.blue
			}
			label60(preset.title, 26, 11, 13.5, titleInk, 600, presetW-36).IgnoreInput(true)
			label60(preset.desc, 12, 36, 11.5, t.secondary, 400, presetW-24).IgnoreInput(true)
		})
	}
	y += presetCardH + themes.CardGap60

	// 卡片 2：歌词与进度自定义（仅 1 条三开关 + 4 行原生弹出下拉选择器）
	const rowH float32 = themes.RowHeight56
	const customCardH float32 = 46 + 10 + 40 + 10 + 4*rowH + 6
	card60(t, x, y, w, customCardH, themes.RadiusCard60)
	top := cardHead60(t, "music_note", "自定义动效与进度样式", x, y, w)
	if a.Connected && a.Win != nil && !a.Win.IsMinimized() {
		previewW := min(inner-200, float32(240))
		if previewW >= 80 {
			a.drawProgressPreview(&a.Palette, x+w-pad-previewW, y+9, previewW, a.islandBool("ProgressBarThumbEnabled", false))
		}
	} else {
		previewW := min(inner-200, float32(180))
		if previewW >= 80 {
			px := x + w - pad - previewW
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(px), s.Top(y+10), s.Width(previewW), s.Height(26),
				s.Radius(13), s.Background(Col(t.inset)),
			).IgnoreInput(true).Draw(func(p *ui.Painter, r ui.Rect) {
				drawMiniBarGlyph60(p, ui.Rect{X: r.X + 8, Y: r.Y + 4, W: r.W - 16, H: r.H - 8}, curBar, Col(t.blue), AlphaCol(t.secondary, 0.28))
				if curThumb != "None" {
					tx := r.X + 12 + (r.W-24)*0.58
					drawMiniThumbGlyph60(p, ui.Rect{X: tx - 6, Y: r.Y + r.H/2 - 6, W: 12, H: 12}, curThumb, Col(t.blue))
				}
			})
		}
	}

	// 顶部 3 枚基础开关收敛进统一内嵌条
	barY := top + 10
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(x+pad), s.Top(barY), s.Width(inner), s.Height(40),
		s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)),
	).IgnoreInput(true)
	slot := inner / float32(len(musicOptions60))
	for i, opt := range musicOptions60 {
		i, opt, on, live := i, opt, effects[i], a.Connected
		sx := x + pad + float32(i)*slot
		if i > 0 {
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(sx), s.Top(barY+9), s.Width(1), s.Height(22),
				s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)),
			).IgnoreInput(true)
		}
		label60(opt.name, sx+14, barY+11, 13, t.text, 500, slot-68)
		toggle60(t, sx+slot-48, barY+8, on, func() {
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

	curY := barY + 40 + 10
	const pickerW float32 = 156
	const stepGroupW float32 = 30 + 6 + pickerW + 6 + 30
	gx := x + w - pad - stepGroupW

	// 行 1：换行动效（< 原生下拉选择 8 项 >）
	lineIdx := 0
	for i, k := range lineModes60 {
		if k == mode {
			lineIdx = i
		}
	}
	label60("换行动效", x+pad, curY+9, 14, t.text, 500, inner-stepGroupW-16)
	label60("歌词切行时的转场方式（共 8 种）", x+pad, curY+30, 12, t.secondary, 400, inner-stepGroupW-16)
	stageStepBtn60(t, "line-prev", "上一个换行动效", true, gx, curY+13, true, func() {
		a.selectLineMode60(lineModes60[(lineIdx+len(lineModes60)-1)%len(lineModes60)])
	})
	a.popoverMenu60("stage-line-picker", lineModeTitle60(mode), "选择换行动效", func(menu *ui.Menu) {
		for i, key := range lineModes60 {
			key, title := key, lineModeNames60[i]
			menu.Item(title).Checked(key == mode).OnClick(func() { a.selectLineMode60(key) })
		}
	}).Style(
		s.Position(s.Absolute), s.Left(gx+36), s.Top(curY+13), s.Width(pickerW), s.Height(30),
	)
	stageStepBtn60(t, "line-next", "下一个换行动效", false, gx+36+pickerW+6, curY+13, true, func() {
		a.selectLineMode60(lineModes60[(lineIdx+1)%len(lineModes60)])
	})
	curY += rowH
	rule60(t, x+pad, curY, inner)

	// 行 2：逐字动效（< 原生下拉选择 17 项 >）
	wordIdx := 0
	for i, opt := range wordModes60 {
		if opt.key == word {
			wordIdx = i
		}
	}
	label60("逐字动效", x+pad, curY+9, 14, t.text, 500, inner-stepGroupW-16)
	label60("演唱到当前字时的律动特效（共 17 种）", x+pad, curY+30, 12, t.secondary, 400, inner-stepGroupW-16)
	stageStepBtn60(t, "word-prev", "上一个逐字动效", true, gx, curY+13, true, func() {
		a.selectWordMode60(wordModes60[(wordIdx+len(wordModes60)-1)%len(wordModes60)].key)
	})
	a.popoverMenu60("stage-word-picker", wordModeTitle60(word), "选择逐字动效", func(menu *ui.Menu) {
		for _, opt := range wordModes60 {
			opt := opt
			menu.Item(opt.title).Checked(opt.key == word).OnClick(func() { a.selectWordMode60(opt.key) })
		}
	}).Style(
		s.Position(s.Absolute), s.Left(gx+36), s.Top(curY+13), s.Width(pickerW), s.Height(30),
	)
	stageStepBtn60(t, "word-next", "下一个逐字动效", false, gx+36+pickerW+6, curY+13, true, func() {
		a.selectWordMode60(wordModes60[(wordIdx+1)%len(wordModes60)].key)
	})
	curY += rowH
	rule60(t, x+pad, curY, inner)

	// 行 3：氛围粒子（下拉多选）
	var activeParticles []string
	for i, opt := range lyricLayerOptions60 {
		if layers[i] {
			activeParticles = append(activeParticles, opt.title)
		}
	}
	particleSummary := "无粒子"
	if len(activeParticles) > 0 {
		particleSummary = strings.Join(activeParticles, " · ")
	}
	label60("氛围粒子", x+pad, curY+9, 14, t.text, 500, inner-stepGroupW-16)
	label60("随歌词飘落的微粒子点缀，支持多选叠加", x+pad, curY+30, 12, t.secondary, 400, inner-stepGroupW-16)
	a.popoverMenu60("stage-particle-picker", particleSummary, "选择氛围粒子", func(menu *ui.Menu) {
		for i, opt := range lyricLayerOptions60 {
			i, opt := i, opt
			menu.Item(opt.title).Checked(layers[i]).OnClick(func() { a.toggleLyricLayer60(i) })
		}
		if len(activeParticles) > 0 {
			menu.Separator()
			menu.Item("清空全部粒子").OnClick(func() {
				for i := range lyricLayerOptions60 {
					if a.currentLyricLayers60()[i] {
						a.toggleLyricLayer60(i)
					}
				}
			})
		}
	}).Style(
		s.Position(s.Absolute), s.Left(gx), s.Top(curY+13), s.Width(stepGroupW), s.Height(30),
	)
	curY += rowH
	rule60(t, x+pad, curY, inner)

	// 行 4：播放进度条与滑块（2 个原生下拉框替代 25 个按钮）
	barName := "标准"
	for _, opt := range musicBarStyles {
		if opt[1] == curBar {
			barName = opt[0]
		}
	}
	thumbName := "无滑块"
	for _, opt := range stageProgressThumbs {
		if opt[1] == curThumb {
			thumbName = opt[0]
		}
	}
	const dualGap float32 = 8
	const singleW float32 = (stepGroupW - dualGap) / 2
	label60("播放进度样式", x+pad, curY+9, 14, t.text, 500, inner-stepGroupW-16)
	progressHint := "条形 " + barName + " · 滑块 " + thumbName
	if !canEdit {
		progressHint = "连接灵动岛后可自定义进度条与滑块"
	}
	label60(progressHint, x+pad, curY+30, 12, t.secondary, 400, inner-stepGroupW-16)
	barBtn := a.popoverMenu60("stage-bar-picker", "条: "+barName, "进度条样式", func(menu *ui.Menu) {
		for _, opt := range musicBarStyles {
			value, name := opt[1], opt[0]
			menu.Item(name).Checked(value == curBar).OnClick(func() { a.pushNative("ProgressBarStyle", value) })
		}
	}).Style(
		s.Position(s.Absolute), s.Left(gx), s.Top(curY+13), s.Width(singleW), s.Height(30),
	)
	thumbBtn := a.popoverMenu60("stage-thumb-picker", "点: "+thumbName, "滑块样式", func(menu *ui.Menu) {
		for _, opt := range stageProgressThumbs {
			value, name := opt[1], opt[0]
			menu.Item(name).Checked(value == curThumb).OnClick(func() { a.pushNative("ProgressBarThumbSelection", value) })
		}
	}).Style(
		s.Position(s.Absolute), s.Left(x+w-pad-singleW), s.Top(curY+13), s.Width(singleW), s.Height(30),
	)
	if !canEdit {
		barBtn.Disabled(true).Tooltip("连接灵动岛后可切换进度条样式")
		thumbBtn.Disabled(true).Tooltip("连接灵动岛后可切换滑块样式")
	}

	return mode, word, layers, y + customCardH
}

// stageBackdropPair60 缓存预演画布的「清晰桌面壁纸」与同尺寸「真·高斯模糊穿透背板」，
// 用于在毛玻璃/曜光流体材质下做像素级坐标对齐的 Backdrop Blur 真实光学演示。
type stageBackdropPair60 struct {
	sharp *ui.Bitmap
	blur  *ui.Bitmap
	smoke *ui.Bitmap
}

var (
	stageBackdropMu    sync.Mutex
	stageBackdropCache [2]*stageBackdropPair60 // 0=冷调桌面壁纸, 1=暖调桌面壁纸
)

func clearStageBackdropCache60() {
	stageBackdropMu.Lock()
	stageBackdropCache = [2]*stageBackdropPair60{}
	stageBackdropMu.Unlock()
}

func loadDemoWallpaper60(bw, bh int) *image.NRGBA {
	root := assetsRoot()
	if root == "" {
		return nil
	}
	f, err := os.Open(filepath.Join(root, "DemoCover.png"))
	if err != nil {
		return nil
	}
	defer f.Close()
	decoded, err := png.Decode(f)
	if err != nil {
		return nil
	}
	b := decoded.Bounds()
	sw, sh := b.Dx(), b.Dy()
	if sw < 32 || sh < 32 {
		return nil
	}
	// 等比居中裁剪出宽屏风景视窗，保留天空晚霞、山崖纹理与海面明暗对比，最适合直观展现毛玻璃穿透虚化
	targetRatio := float64(bw) / float64(bh)
	cropW, cropH := sw, int(math.Round(float64(sw)/targetRatio))
	if cropH > sh {
		cropH = sh
		cropW = int(math.Round(float64(sh) * targetRatio))
	}
	ox := b.Min.X + (sw-cropW)/2
	// 稍微偏上取景，把夕阳晚霞、悬崖轮廓与海面反光都纳入灵动岛后方视野
	oy := b.Min.Y + int(float64(sh-cropH)*0.10)
	dst := image.NewNRGBA(image.Rect(0, 0, bw, bh))
	for py := 0; py < bh; py++ {
		sy := oy + int(float64(py)*float64(cropH)/float64(bh))
		if sy >= b.Max.Y {
			sy = b.Max.Y - 1
		}
		for px := 0; px < bw; px++ {
			sx := ox + int(float64(px)*float64(cropW)/float64(bw))
			if sx >= b.Max.X {
				sx = b.Max.X - 1
			}
			r16, g16, b16, _ := decoded.At(sx, sy).RGBA()
			dst.SetNRGBA(px, py, color.NRGBA{
				R: uint8(r16 >> 8),
				G: uint8(g16 >> 8),
				B: uint8(b16 >> 8),
				A: 255,
			})
		}
	}
	return dst
}

func getStageBackdrop60(warm bool) *stageBackdropPair60 {
	idx := 0
	if warm {
		idx = 1
	}
	stageBackdropMu.Lock()
	defer stageBackdropMu.Unlock()
	if pair := stageBackdropCache[idx]; pair != nil {
		return pair
	}
	const bw, bh = 960, 392
	var src *image.NRGBA
	if warm {
		src = loadDemoWallpaper60(bw, bh)
	}
	if src == nil {
		src = image.NewNRGBA(image.Rect(0, 0, bw, bh))
		lerpC := func(a, b [3]float64, t float64) [3]float64 {
			t = max(0, min(1, t))
			return [3]float64{a[0] + (b[0]-a[0])*t, a[1] + (b[1]-a[1])*t, a[2] + (b[2]-a[2])*t}
		}
		// 丝滑苹果风极光流体 + 柔和散景光斑（无任何生硬几何方块），兼具高级感与清晰光影穿透对比
		topL, topR, botL, botR := [3]float64{22, 34, 72}, [3]float64{62, 42, 118}, [3]float64{28, 76, 132}, [3]float64{106, 56, 128}
		ribbonA, ribbonB, glowC := [3]float64{110, 212, 255}, [3]float64{248, 152, 218}, [3]float64{186, 234, 255}
		if warm {
			topL, topR, botL, botR = [3]float64{52, 34, 68}, [3]float64{46, 38, 98}, [3]float64{186, 102, 72}, [3]float64{86, 52, 128}
			ribbonA, ribbonB, glowC = [3]float64{255, 194, 122}, [3]float64{192, 146, 255}, [3]float64{255, 226, 184}
		}
		bokehs := [5]struct {
			cx, cy, rx, ry, power float64
			col                   [3]float64
		}{
			{0.28, 0.44, 0.14, 0.28, 0.48, glowC},
			{0.52, 0.52, 0.16, 0.34, 0.42, ribbonA},
			{0.72, 0.46, 0.15, 0.30, 0.44, ribbonB},
			{0.40, 0.72, 0.12, 0.24, 0.36, ribbonB},
			{0.64, 0.26, 0.11, 0.22, 0.34, glowC},
		}
		for py := 0; py < bh; py++ {
			v := float64(py) / float64(bh-1)
			for px := 0; px < bw; px++ {
				u := float64(px) / float64(bw-1)
				c := lerpC(lerpC(topL, topR, u), lerpC(botL, botR, u), v)
				// 三道丝绸极光曲线交织横穿画布中央
				band1 := math.Exp(-math.Pow((v-(0.58-0.28*math.Sin(u*math.Pi*1.15)))/0.11, 2))
				band2 := math.Exp(-math.Pow((v-(0.42+0.25*math.Cos(u*math.Pi*1.30)))/0.095, 2))
				band3 := math.Exp(-math.Pow((v-(0.50+0.14*math.Sin(u*math.Pi*2.1+0.6)))/0.055, 2))
				c = lerpC(c, ribbonA, band1*0.64)
				c = lerpC(c, ribbonB, band2*0.54)
				c = lerpC(c, glowC, band3*0.36)
				// 叠加自然散景光晕
				for _, bk := range bokehs {
					dx := (u - bk.cx) / bk.rx
					dy := (v - bk.cy) / bk.ry
					d2 := dx*dx + dy*dy
					if d2 < 2.2 {
						c = lerpC(c, bk.col, math.Exp(-d2*1.4)*bk.power)
					}
				}
				src.SetNRGBA(px, py, color.NRGBA{
					R: uint8(max(0, min(255, c[0]))),
					G: uint8(max(0, min(255, c[1]))),
					B: uint8(max(0, min(255, c[2]))),
					A: 255,
				})
			}
		}
	}
	pair := &stageBackdropPair60{sharp: ui.NewBitmap(src)}
	if warm {
		pair.blur = ui.NewBitmap(frosted(src, 24, 1))
		pair.smoke = ui.NewBitmap(frosted(src, 14, 1))
	}
	stageBackdropCache[idx] = pair
	return pair
}

// stageActiveMaterial60 解析动效预演当前生效的灵动岛四档原生材质。
// 胶囊态优先读取 ClassicCapsuleMaterial，展开卡读取 IslandMaterial；离线预览允许独立试看材质而不改动本地设置。
func (a *App) stageActiveMaterial60() string {
	m := &a.musicStage
	if !a.Connected {
		if m.materialPreview != "" {
			return normalizeIslandMaterialValue60(m.materialPreview)
		}
	}
	settings := a.settings()
	native := materialSelectedValue60(settings, "IslandMaterial", "LiquidGlass")
	if !m.expandedDemo {
		if v, ok := settings["ClassicCapsuleMaterial"].(string); ok && v != "" {
			native = normalizeIslandMaterialValue60(v)
		}
	}
	if a.Connected && a.onCommand == nil && m.liveMat != "" {
		if native != m.liveMatBase || ui.Current().Now().Sub(m.liveMatAt) > 800*time.Millisecond {
			m.liveMat = ""
		} else {
			return m.liveMat
		}
	}
	return native
}

// drawStageMaterialShell60 在动效预演画布中 1:1 还原四档原生材质的光学层次：
// 1. 凝光视效（LiquidGlass）：同坐标大半径高斯模糊壁纸穿透 + 深色凝光双层混色 + 柔雾内辉光 + 上沿主弧/下沿副弧非对称双弧光边
// 2. 云母材质（MonetFrost）：超大半径柔化壁纸色彩云团 + 深邃温润 Dark Mica Luminosity/Tint 基底 + 克制顶部微光细边
// 3. 流彩渐变（ColorCard）：高饱和三段封面/莫奈渐变卡 + 顶部玻璃反光
// 4. 曜黑哑光（SolidDark）：完全不透背景的纯粹极深黑哑光基底
func drawStageMaterialShell60(p *ui.Painter, r ui.Rect, radius float32, mat string, sceneOffset ui.Point, sceneSize ui.Point, backdrop *stageBackdropPair60, accent, near, far uint32) {
	p.Clip(r, radius, func() {
		drawBackdropBlur := func() {
			if backdrop != nil && backdrop.blur != nil {
				// 精确按画布原坐标对齐绘制模糊壁纸，使胶囊正后方的光带与桌面色块真实柔化穿透进来
				fullScene := ui.Rect{X: r.X - sceneOffset.X, Y: r.Y - sceneOffset.Y, W: sceneSize.X, H: sceneSize.Y}
				p.Image(backdrop.blur, fullScene, ui.Cover)
			}
		}
		switch mat {
		case "LiquidGlass": // 凝光视效：高斯模糊背板 + 深色凝光双层混色膜 + 柔雾内辉光 + 上下非对称凝光微光
			drawBackdropBlur()
			// 等效 Luminosity(0xA4515151) + Overlay(0xB30F0F0F) 的深邃通透凝光叠层
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0x0D1016, 0.64)},
				{At: 0.50, Color: AlphaCol(0x141822, 0.52)},
				{At: 1.00, Color: AlphaCol(0x090B10, 0.66)},
			}}, 0)
			// 凝光柔雾内辉光（贴近上下沿向中心四次方收束）
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xFFFFFF, 0.16)},
				{At: 0.14, Color: AlphaCol(0xF0F6FF, 0.05)},
				{At: 0.50, Color: AlphaCol(0xFFFFFF, 0.00)},
				{At: 0.86, Color: AlphaCol(0xE8F1FF, 0.04)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0.11)},
			}}, 0)
			// 极克制主题色相漫射点缀
			p.FillRadialGradient(ui.Rect{X: r.X - r.W*0.04, Y: r.Y - r.H*0.16, W: r.W * 0.68, H: r.H * 1.32}, ui.RadialGradient{
				Center: ui.Point{X: 0.30, Y: 0.42}, Radius: r.W * 0.44,
				Stops: []ui.GradientStop{
					{At: 0.00, Color: AlphaCol(accent, 0.14)},
					{At: 0.55, Color: AlphaCol(accent, 0.04)},
					{At: 1.00, Color: AlphaCol(accent, 0)},
				},
			}, 0)
		case "MonetFrost": // 云母材质：超大半径柔化桌面壁纸云团 + 深色云母温润炭灰基底 + 顶部轻柔天光漫射
			drawBackdropBlur()
			// 标准 Dark Mica 温润炭灰 Luminosity + Tint 叠层（沉静哑光、透出柔和壁纸色温）
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0x1E2026, 0.80)},
				{At: 0.52, Color: AlphaCol(0x1B1D23, 0.76)},
				{At: 1.00, Color: AlphaCol(0x181A20, 0.83)},
			}}, 0)
			// 云母顶部极轻天光漫射（无刺眼反光，还原温润石材微光）
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xF4F7FF, 0.06)},
				{At: 0.28, Color: AlphaCol(0xF4F7FF, 0.015)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0)},
			}}, 0)
		case "MonetGlass": // 莫奈毛玻璃：大半径磨砂 + 小组件同源莫奈深面纱 + 柔和顶光
			drawBackdropBlur()
			monetBase := mix(accent, 0x1E222E, 0.68)
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(monetBase, 0.72)},
				{At: 0.55, Color: AlphaCol(monetBase, 0.68)},
				{At: 1.00, Color: AlphaCol(mix(monetBase, accent, 0.16), 0.72)},
			}}, 0)
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xF6F8FF, 0.07)},
				{At: 0.30, Color: AlphaCol(0xF6F8FF, 0.015)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0)},
			}}, 0)
		case "ColorCard": // 流彩渐变：三段饱满封面/莫奈氛围渐变卡（不透背景）
			midCol := mix(near, far, 0.48)
			p.FillGradient(r, ui.LinearGradient{Angle: 135, Stops: []ui.GradientStop{
				{At: 0.00, Color: Col(mix(near, 0x0B0E18, 0.14))},
				{At: 0.52, Color: Col(mix(midCol, 0x0B0E18, 0.24))},
				{At: 1.00, Color: Col(mix(far, 0x080A12, 0.34))},
			}}, 0)
			p.FillRadialGradient(ui.Rect{X: r.X - r.W*0.1, Y: r.Y - r.H*0.2, W: r.W * 0.8, H: r.H * 1.2}, ui.RadialGradient{
				Center: ui.Point{X: 0.35, Y: 0.35}, Radius: r.W * 0.45,
				Stops: []ui.GradientStop{
					{At: 0.00, Color: AlphaCol(accent, 0.34)},
					{At: 1.00, Color: AlphaCol(accent, 0)},
				},
			}, 0)
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0.00, Color: AlphaCol(0xFFFFFF, 0.22)},
				{At: 0.34, Color: AlphaCol(0xFFFFFF, 0.04)},
				{At: 1.00, Color: AlphaCol(0xFFFFFF, 0)},
			}}, 0)
		default: // SolidDark 曜黑哑光：完全遮挡背景的纯粹高对比深黑基底
			p.Fill(r, Col(0x090A0E), 0)
		}
	})
}

func stageMaterialBorder60(mat string) s.Color {
	switch mat {
	case "LiquidGlass":
		return AlphaCol(0xEEF4FF, 0.42)
	case "MonetFrost":
		return AlphaCol(0xE8EEFA, 0.14)
	case "MonetGlass":
		return AlphaCol(0xEEF3FF, 0.22)
	case "ColorCard":
		return AlphaCol(0xFFFFFF, 0.32)
	default:
		return AlphaCol(0xFFFFFF, 0.11)
	}
}

// renderStageLyricLine60 统一渲染胶囊态与展开卡的 8 种换行转场 + 16 种逐字特效，
// 8 秒周期内包含 4.0s（句1→句2）与 7.22s→8.0s（句2→句1）两次丝滑闭环转场，确保任何特效一眼可见。
func renderStageLyricLine60(baseX, baseY, cellW, cellH, fontSize float32, phase float64, wordHighlight bool, mode, word string, primaryInk, accent uint32) {
	first, next := []rune("晚风穿过霓虹夜色"), []rune("星光落在琉璃海面")
	seconds := phase * stageDuration60.Seconds()
	duration := .78
	if mode == "Slide" {
		duration = .62
	}
	fromLine, toLine := first, next
	inTransition := false
	u := 0.0
	if seconds >= 4.0 && seconds < 4.0+duration {
		inTransition = true
		u = (seconds - 4.0) / duration
	} else if seconds >= 4.0+duration && seconds < stageDuration60.Seconds()-duration {
		fromLine = next
	} else if seconds >= stageDuration60.Seconds()-duration {
		fromLine, toLine = next, first
		inTransition = true
		u = (seconds - (stageDuration60.Seconds() - duration)) / duration
	}
	u = min(1., max(0., u))
	mixU := u * u * (3 - 2*u)
	wordProgress := math.Mod(phase*2, 1) * float64(len(first))
	centerX := baseX + float32(len(first)-1)*cellW*0.5

	for i := range fromLine {
		ch := fromLine[i]
		nch := toLine[i]
		ink := primaryInk
		if wordHighlight && float64(i) < wordProgress {
			ink = accent
		}
		glyph := func(r rune, dy, opacity, scale float64) {
			stageWordAt60(r, i, baseX, baseY, cellW, cellH, fontSize, wordProgress, word, ink, accent, dy, opacity, scale)
		}
		switch {
		case !inTransition || mode == "":
			if inTransition {
				glyph(nch, 0, 1, 1)
			} else {
				glyph(ch, 0, 1, 1)
			}
		case mode == "Flip":
			if u >= .5 {
				ch = nch
			}
			glyph(ch, 0, 1, max(.055, math.Abs(math.Cos(math.Pi*u))))
		case mode == "Ink":
			wave := min(1., max(0., mixU*5-math.Abs(float64(i)-3.5)))
			glyph(ch, 0, 1-wave, 1)
			glyph(nch, 0, wave, 1)
		case mode == "Curtain":
			if u < .5 {
				glyph(ch, 0, 1-2*u, 1)
			} else {
				glyph(nch, 0, 2*u-1, .65+.35*(2*u-1))
			}
		case mode == "Wave":
			v := min(1., max(0., u*1.72-float64(i)*.72/7))
			lift := math.Sin(math.Pi * v)
			if v < .5 {
				glyph(ch, -9*lift, 1-.7*lift, 1)
			} else {
				glyph(nch, 9*lift, 1-.7*lift, 1)
			}
		case mode == "Zoom":
			f, scale := 1-u/.36, 1+.18*u/.36
			if u >= .36 {
				ch = nch
				f = (u - .36) / .64
				scale = 1 - .22*(1-f)*(1-f)
			}
			gx := centerX + float32((float64(i)-3.5)*float64(cellW)*scale)
			centered60(string(ch), gx, baseY, cellW, cellH, fontSize, ink, 600).Style(
				s.Opacity(float32(math.Sqrt(max(0, f)))),
				s.ScaleX(float32(scale)),
				s.ScaleY(float32(scale)),
			)
		case mode == "Comet":
			if float64(i)+.5 <= 8*mixU {
				glyph(nch, 0, 1, 1)
			} else {
				glyph(ch, 0, 1-mixU, 1)
			}
			if i < 5 {
				power := 1 - .18*float64(i)
				d := float32(3.6 * power)
				ui.Box().Style(s.Position(s.Absolute), s.Left(baseX+float32(float64(len(first))*float64(cellW)*mixU)-float32(3*i)), s.Top(baseY+cellH*0.68), s.Width(d), s.Height(d), s.Radius(d/2), s.Background(AlphaCol(accent, power*3.4*mixU*(1-mixU)))).IgnoreInput(true)
			}
		case mode == "Scatter":
			if u < .38 {
				glyph(ch, -10*u/.38, 1-u/.38, 1)
			} else {
				glyph(nch, 9*(1-u)/.62, (u-.38)/.62, 1)
			}
			for j := 0; j < 4; j++ {
				xx := baseX + float32(i)*cellW + float32(j*5) + 2
				yy := baseY + cellH*0.48 + float32(2*(j%2)-1)*float32(3+mixU*float64(10+(i*7+j)%14))
				ui.Box().Style(s.Position(s.Absolute), s.Left(xx), s.Top(yy), s.Width(2.2), s.Height(2.2), s.Radius(1.1), s.Background(AlphaCol(accent, 3.4*mixU*(1-mixU)))).IgnoreInput(true)
			}
		default:
			fade := (1 - u) * (1 - u) * (1 - u)
			glyph(ch, -16*(1-fade), fade*fade, 1)
			glyph(nch, 16*fade, 1-fade, 1)
		}
	}
}

// The capsule keeps its 296x60 box: stageWord60 places glyphs at 62+i*21 inside it.
func (a *App) musicScene60(t *tokens60, x, y, w, h float32, phase float64, fx [3]bool, mode, word string, layers lyricLayers60, follow bool) {
	accent, near, far := uint32(0x8FC7FF), uint32(0x3563B8), uint32(0x5B4BB5)
	if fx[1] {
		accent, near, far = 0xFFC98A, 0xD9824E, 0x6A4FB0
	}
	breath := 0.5 + 0.5*math.Sin(phase*math.Pi*4)
	const radius = themes.RadiusInset60
	curMat := a.stageActiveMaterial60()
	backdrop := getStageBackdrop60(true)
	native := a.Connected && a.Win != nil
	if native {
		a.requestMotionFrame60(phase, fx, mode, word, layers, curMat, follow)
	}

	scene := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(radius), s.Overflow(s.Clip))
	scene.Draw(func(p *ui.Painter, r ui.Rect) {
		p.Clip(r, radius, func() {
			if backdrop != nil && backdrop.sharp != nil {
				p.Image(backdrop.sharp, r, ui.Cover)
			} else {
				p.FillGradient(r, ui.LinearGradient{Angle: 155, Stops: []ui.GradientStop{
					{At: 0, Color: Col(0x1E2744)}, {At: 1, Color: Col(0x4A3368)},
				}}, 0)
			}
		})
	})

	scene.Children(func() {
		// 画布顶部材质快速切换条：直观标注当前材质，并可原地切换四档材质实时对比真实光学差异
		matBarW := min(float32(316), w-24)
		if matBarW >= 220 {
			barX := w - matBarW - 10
			const barY, pillH float32 = 10, 24
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(barX), s.Top(barY), s.Width(matBarW), s.Height(pillH),
				s.Radius(12), s.Background(AlphaCol(0x0B0E17, 0.58)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.18)),
			).IgnoreInput(true)
			slotW := (matBarW - 6) / float32(len(materialOptions))
			for i, opt := range materialOptions {
				i, opt := i, opt
				active := opt[1] == curMat
				btn := ui.ButtonBase().Key("stage-mat-"+opt[1]).Style(
					s.Position(s.Absolute), s.Left(barX+3+float32(i)*slotW), s.Top(barY+2), s.Width(slotW), s.Height(pillH-4),
					s.Radius(10), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
				).Label("预演材质 " + opt[0]).AccessSelected(active)
				if active {
					btn.Style(s.Background(AlphaCol(0xFFFFFF, 0.24)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.34)))
				} else {
					btn.Style(s.Background(s.Transparent), s.Hover(s.Background(AlphaCol(0xFFFFFF, 0.12))))
				}
				btn.OnClick(func() {
					if a.Connected {
						a.musicStage.liveMat = opt[1]
						a.musicStage.liveMatBase = curMat
						a.musicStage.liveMatAt = ui.Current().Now()
						for _, key := range islandMaterialKeys60 {
							a.pushNative(key, opt[1])
						}
					} else {
						a.musicStage.materialPreview = opt[1]
					}
					a.requestRebuild()
				})
				ink := uint32(0xD8E1EE)
				wt := 400
				if active {
					ink = 0xFFFFFF
					wt = 600
				}
				btn.Children(func() {
					centered60(opt[0], 0, 0, slotW, pillH-4, 11, ink, wt).IgnoreInput(true)
				})
			}
		}

		// 画布左上角实时动效组合徽章
		statusPill := materialTitle60(curMat) + " · " + lineModeTitle60(mode) + " · " + wordModeTitle60(word)
		if a.musicStage.plain {
			statusPill = materialTitle60(curMat) + " · 原样对照"
		}
		if native {
			if follow {
				statusPill = "跟随播放"
			} else {
				statusPill = "原生示例"
			}
		} else {
			statusPill = "离线示意 · " + statusPill
		}
		pillW := min(min(float32(236), max(float32(120), w-348)), max(float32(108), textWidth60(statusPill, 11)+24))
		if pillW >= 120 {
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(10), s.Top(10), s.Width(pillW), s.Height(24),
				s.Radius(12), s.Background(AlphaCol(0x0B0E17, 0.56)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.16)),
			).IgnoreInput(true).Children(func() {
				label60(statusPill, 10, 4, 11, 0xE2E8F0, 500, pillW-18).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			})
		}

		if native {
			a.drawMotionFrame60(w, h, backdrop)
			return
		}
		shellBorder := stageMaterialBorder60(curMat)
		primaryInk := uint32(0xFFFFFF)
		secondaryInk := uint32(0xCBD4E1)
		mutedInk := uint32(0xA0ACBE)

		trackTitle := strings.TrimSpace(stateString(a.State, "", "title"))
		trackArtist := strings.TrimSpace(stateString(a.State, "", "artist"))
		if trackTitle == "" {
			trackTitle = "山海之间有一座岛"
			trackArtist = "点屿原声 · 无损音质"
		} else if trackArtist == "" {
			trackArtist = "正在播放 · 动效预演"
		}

		// 展开双栏音乐卡片 1:1 真实形态演示（同步展示四档材质真实穿透效果 + 8 种换行 + 16 种逐字 + 4 种粒子）
		if a.musicStage.expandedDemo {
			cardW := min(float32(520), w-24)
			const cardH float32 = 178
			cx, cy := (w-cardW)/2, (h-cardH)/2+12
			card := ui.Box().Style(
				s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(cardW), s.Height(cardH), s.Radius(28),
				s.Background(s.Transparent), s.BorderWidth(1), s.BorderColor(shellBorder),
				s.Shadow(s.BoxShadow{Y: 14, Blur: 32, Spread: -4, Color: AlphaCol(0x000000, 0.48)}),
			)
			if fx[2] {
				card.Style(s.Shadow(
					s.BoxShadow{X: -2, Y: -1, Blur: 10, Spread: 0, Color: AlphaCol(0x5CA8FF, 0.24+0.10*breath)},
					s.BoxShadow{X: 2, Y: 1, Blur: 10, Spread: 0, Color: AlphaCol(0xB47CFF, 0.22+0.10*breath)},
					s.BoxShadow{Y: 14, Blur: 32, Spread: -4, Color: AlphaCol(0x000000, 0.48)},
				))
			}
			card.Draw(func(p *ui.Painter, r ui.Rect) {
				drawStageMaterialShell60(p, r, 28, curMat, ui.Point{X: cx, Y: cy}, ui.Point{X: w, Y: h}, backdrop, accent, near, far)
			})
			card.Children(func() {
				lyricLayerAmbientPreview60(layers, cardW, cardH, phase*stageDuration60.Seconds())
				splitX := cardW * 0.49
				// 左侧封面 + 歌名 + 进度条 + 播控
				if bmp := a.coverBitmap(); bmp != nil {
					ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(18), s.Top(18), s.Width(54), s.Height(54), s.Radius(14),
						s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.24)))
				} else {
					ui.Box().Style(s.Position(s.Absolute), s.Left(18), s.Top(18), s.Width(54), s.Height(54), s.Radius(14),
						ui.GradientFill(ui.LinearGradient{Angle: 135, From: Col(near), To: Col(far)})).Children(func() {
						icon60("music_note", 15, 15, 24, 0xFFFFFF)
					})
				}
				label60(trackTitle, 84, 24, 15, primaryInk, 600, splitX-94).Style(s.Overflow(s.Clip))
				label60(trackArtist, 84, 48, 12, secondaryInk, 400, splitX-94).Style(s.Overflow(s.Clip))
				// 进度条
				label60(clock60(phase*215), 18, 92, 11, mutedInk, 500, 38)
				trackCol := AlphaCol(0xFFFFFF, 0.24)
				ui.Box().Style(s.Position(s.Absolute), s.Left(54), s.Top(97), s.Width(splitX-104), s.Height(5), s.Radius(2.5), s.Background(trackCol))
				ui.Box().Style(s.Position(s.Absolute), s.Left(54), s.Top(97), s.Width((splitX-104)*float32(phase)), s.Height(5), s.Radius(2.5), s.Background(Col(accent)))
				rightLabel60("-"+clock60((1-phase)*215), splitX-46, 92, 34, 11, mutedInk, false)
				// 播控图标行
				ctrlIcons := [5]string{"favorite", "skip_previous", "pause", "skip_next", "volume_up"}
				step := (splitX - 36) / 5
				for i, ic := range ctrlIcons {
					sz := float32(18)
					if i == 2 {
						sz = 26
					}
					icon60(ic, 18+float32(i)*step+(step-sz)/2, 126+(28-sz)/2, sz, primaryInk)
				}
				// 中央 1px 一体化分隔发丝线
				divCol := AlphaCol(0xFFFFFF, 0.16)
				ui.Box().Style(s.Position(s.Absolute), s.Left(splitX), s.Top(22), s.Width(1), s.Height(cardH-44), s.Background(divCol))
				// 右侧歌词栏：音律柱 + 上一句 + 真实动效当前句（换行+逐字+粒子）+ 下一句
				rx := splitX + 18
				rw := cardW - splitX - 34
				for i := 0; i < 5; i++ {
					bar := float32(4 + 12*math.Abs(math.Sin(float64(i)*.8+phase*math.Pi*12)))
					ui.Box().Style(s.Position(s.Absolute), s.Left(rx+float32(i)*5), s.Top(28-bar/2), s.Width(2.6), s.Height(bar), s.Radius(1.3), s.Background(Col(accent)))
				}
				icon60("sliders", cardW-36, 20, 16, mutedInk)
				lines := [4]string{"远方灯火微亮在海岸线", "晚风穿过霓虹夜色", "星光落在琉璃海面", "把未完的故事轻轻写下"}
				activeIdx := 1
				if phase >= 0.5 {
					activeIdx = 2
				}
				label60(lines[activeIdx-1], rx, 52, 12.5, mutedInk, 400, rw)
				cellW := min(float32(21), max(float32(16), (rw-4)/8))
				renderStageLyricLine60(rx, 68, cellW, 56, 18, phase, fx[0], mode, word, primaryInk, accent)
				label60(lines[activeIdx+1], rx, 130, 12.5, mutedInk, 400, rw)
			})
			return
		}

		const width = 296
		cx, cy := (w-width)/2, (h-60)/2+10
		isle := ui.Box().Style(
			s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(width), s.Height(60), s.Radius(30),
			s.Background(s.Transparent), s.BorderWidth(1), s.BorderColor(shellBorder),
			s.Shadow(s.BoxShadow{Y: 12, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.42)}),
		)
		if fx[2] {
			isle.Style(s.Shadow(
				s.BoxShadow{X: -2, Y: -1, Blur: 9, Spread: 0, Color: AlphaCol(0x5CA8FF, 0.26+0.10*breath)},
				s.BoxShadow{X: 2, Y: 1, Blur: 9, Spread: 0, Color: AlphaCol(0xB47CFF, 0.24+0.10*breath)},
				s.BoxShadow{Y: 12, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.42)},
			))
		}
		isle.Draw(func(p *ui.Painter, r ui.Rect) {
			drawStageMaterialShell60(p, r, 30, curMat, ui.Point{X: cx, Y: cy}, ui.Point{X: w, Y: h}, backdrop, accent, near, far)
		})
		isle.Children(func() {
			lyricLayerAmbientPreview60(layers, width, 60, phase*stageDuration60.Seconds())
			lyricLayerPreview60(layers, phase*stageDuration60.Seconds())

			if bmp := a.coverBitmap(); bmp != nil {
				ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(11), s.Top(9), s.Width(40), s.Height(40), s.Radius(20),
					s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.24)))
			} else {
				ui.Box().Style(s.Position(s.Absolute), s.Left(11), s.Top(9), s.Width(40), s.Height(40), s.Radius(20),
					ui.GradientFill(ui.LinearGradient{Angle: 135, From: Col(near), To: Col(far)})).Children(func() {
					icon60("music_note", 12, 12, 16, 0xFFFFFF)
				})
			}

			renderStageLyricLine60(62, 0, 21, 60, 18, phase, fx[0], mode, word, primaryInk, accent)

			for i := 0; i < 5; i++ {
				bar := float32(5 + 15*math.Abs(math.Sin(float64(i)*.7+phase*math.Pi*13)))
				ui.Box().Style(s.Position(s.Absolute), s.Left(246+float32(i)*6), s.Top(29-bar/2), s.Width(3), s.Height(bar), s.Radius(1.5), s.Background(Col(accent)))
			}
		})
	})
}
