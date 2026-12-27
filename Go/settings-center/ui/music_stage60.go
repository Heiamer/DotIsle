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
	names := [...]string{"轻移", "星散", "潮墨", "翻页", "启幕", "风弦", "推镜", "流萤"}
	cols, cell := chipGrid60(w, len(names))
	for i, name := range names {
		i := i
		kind := ButtonKindInset
		if i == selected {
			kind = ButtonKindChipOn
		}
		Button60(t, "lyric-mode-"+lineModes60[i], x+float32(i%cols)*(cell+chipGap60), y+float32(i/cols)*chipPitch60, cell, chipH60, name, "", kind, true, func() { choose(i) }).AccessSelected(i == selected)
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
	const sceneH, barH float32 = 190, 34
	const stageH = 12 + sceneH + 12 + barH + 12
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
	}
	if m.plain || t.reducedMotion || ui.Current().Preferences().ReduceMotion {
		mode, word = "", "None"
		layers = lyricLayers60{}
	}
	a.musicScene60(x+12, y+12, w-24, sceneH, phase, effects, mode, word, layers)

	action, icon := "播放示例", "play_arrow"
	if m.playing {
		action, icon = "暂停示例", "pause"
	} else if m.elapsed > 0 {
		action = "继续示例"
	}
	barY := y + 12 + sceneH + 12
	Button60(t, "stage-play", x+12, barY, 104, barH, action, icon, ButtonKindSecondary, true, func() {
		m.playing = !m.playing
		m.start = time.Time{}
		a.requestRebuild()
	})
	ProgressBar60(t, x+132, barY+15, w-132-170-100, 4, float32(phase), t.blue)
	rightLabel60(clock60(phase*stageDuration60.Seconds())+" / "+clock60(stageDuration60.Seconds()), x+w-170-88, barY+9, 74, 12, t.muted, false)
	segmented60(t, []string{"原样", "效果"}, x+w-156, barY, 144, barH, boolInt(!m.plain), func(i int) {
		m.plain = i == 0
		a.requestRebuild()
	})
	return end
}

// stageControls60 is the card of lyric effects under the stage.
func (a *App) stageControls60(t *tokens60, x, y, w float32, effects [3]bool) (mode, word string, layers lyricLayers60, end float32) {
	const labelW float32 = 76
	m := &a.musicStage
	left, inner := x+16+labelW, w-32-labelW
	lineH, wordH := chipGridH60(inner, len(lineModes60)), chipGridH60(inner, len(wordModes60))
	h := 46 + 50 + 14 + lineH + 14 + wordH + 14 + chipH60 + 16
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "music_note", "歌词动效", x, y, w)
	hint := "离线试用，不会改动桌面岛"
	if a.Connected {
		hint = "点击即生效"
	}
	label60(hint, x+110, y+15, 12, t.muted, 400, 200)
	Button60(t, "stage-motion", x+w-138, y+8, 130, 30, "光效与动效设置", "", ButtonKindText, true, func() { a.openUnifiedIslandSetting(131) })

	slot := (w - 32) / float32(len(musicOptions60))
	for i, opt := range musicOptions60 {
		i, opt, on, live := i, opt, effects[i], a.Connected
		sx := x + 16 + float32(i)*slot
		toggle60(t, sx, top+13, on, func() {
			m.plain = false
			if live && a.Connected {
				a.pushNative(opt.key, !on)
			} else if !live && !a.Connected {
				v := !on
				m.demo[i] = &v
			}
			a.requestRebuild()
		}).Key("stage-" + opt.key).Label(opt.name).AccessSelected(on)
		label60(opt.name, sx+46, top+16, 13, t.text, 500, slot-52)
	}
	rule60(t, x+16, top+50, w-32)

	cy := top + 64
	row := func(title string) { label60(title, x+16, cy+7, 13, t.secondary, 400, labelW) }
	row("换行")
	mode = a.linePicker60(t, left, cy, inner)
	cy += lineH + 14
	row("逐字")
	word = a.wordPicker60(t, left, cy, inner)
	cy += wordH + 14
	row("粒子")
	layers = a.lyricLayers60(t, left, cy, inner)
	return mode, word, layers, y + h
}

// musicScene60 shows the capsule on a plain dusk wallpaper. The capsule keeps its
// 296x60 box: stageWord60 places glyphs at 62+i*21 inside it.
func (a *App) musicScene60(x, y, w, h float32, phase float64, fx [3]bool, mode, word string, layers lyricLayers60) {
	accent, near, far := uint32(0x8FC7FF), uint32(0x3563B8), uint32(0x5B4BB5)
	if fx[1] {
		accent, near, far = 0xFFC98A, 0xD9824E, 0x6A4FB0
	}
	breath := 0.5 + 0.5*math.Sin(phase*math.Pi*4)
	const radius = themes.RadiusInset60

	scene := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(radius), s.Overflow(s.Clip)).IgnoreInput(true)
	scene.Draw(func(p *ui.Painter, r ui.Rect) {
		p.Clip(r, radius, func() {
			p.FillGradient(r, ui.LinearGradient{Angle: 180, Stops: []ui.GradientStop{
				{At: 0, Color: Col(0x171A2B)}, {At: 1, Color: Col(0x2A2440)},
			}}, 0)
			glow := func(cx, cy, size float32, rgb uint32, alpha float64) {
				p.FillRadialGradient(ui.Rect{X: r.X + r.W*cx - size/2, Y: r.Y + r.H*cy - size/2, W: size, H: size}, ui.RadialGradient{
					Center: ui.Point{X: .5, Y: .5}, Radius: size / 2,
					Stops: []ui.GradientStop{{At: 0, Color: AlphaCol(rgb, alpha)}, {At: .5, Color: AlphaCol(rgb, alpha*.38)}, {At: 1, Color: AlphaCol(rgb, 0)}},
				}, 0)
			}
			glow(.16, 1.05, r.W*.95, near, .62)
			glow(.86, .95, r.W*.9, far, .60)
			glow(.52, 1.3, r.W*.7, accent, .30)
		})
	})

	scene.Children(func() {
		const width = 296
		cx, cy := (w-width)/2, (h-60)/2
		isle := ui.Box().Style(
			s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(width), s.Height(60), s.Radius(30),
			s.Background(AlphaCol(0x0B0C12, 0.88)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.14)),
			s.Shadow(s.BoxShadow{Y: 12, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.45)}),
		)
		if fx[2] {
			isle.Style(s.Shadow(
				s.BoxShadow{Blur: 26, Spread: 2, Color: AlphaCol(accent, 0.34+0.16*breath)},
				s.BoxShadow{Y: 12, Blur: 28, Spread: -4, Color: AlphaCol(0x000000, 0.45)},
			))
		}
		isle.Children(func() {
			lyricLayerPreview60(layers, phase*stageDuration60.Seconds())

			if bmp := a.coverBitmap(); bmp != nil {
				ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(11), s.Top(9), s.Width(40), s.Height(40), s.Radius(20))
			} else {
				ui.Box().Style(s.Position(s.Absolute), s.Left(11), s.Top(9), s.Width(40), s.Height(40), s.Radius(20),
					ui.GradientFill(ui.LinearGradient{Angle: 135, From: Col(near), To: Col(far)})).Children(func() {
					icon60("music_note", 12, 12, 16, 0xFFFFFF)
				})
			}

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

			for i := 0; i < 5; i++ {
				bar := float32(5 + 15*math.Abs(math.Sin(float64(i)*.7+phase*math.Pi*13)))
				ui.Box().Style(s.Position(s.Absolute), s.Left(246+float32(i)*6), s.Top(29-bar/2), s.Width(3), s.Height(bar), s.Radius(1.5), s.Background(Col(accent)))
			}
		})
	})
}
