package ui

import (
	"dotisle/settings/i18n"
	"math"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

var wordModes60 = [...]struct{ key, title string }{
	{"None", tr(i18n.KeyUiWordMotion60581d8ac8)}, {"Bounce", tr(i18n.KeyUiWordMotion60278dab80)}, {"Wave", tr(i18n.KeyUiPagesIsland6b8475c7)}, {"Pop", tr(i18n.KeyUiWordMotion60D7f48a05)},
	{"Flip", tr(i18n.KeyUiWordMotion606cf112c5)}, {"Swing", tr(i18n.KeyUiWordMotion606b6af142)}, {"Glow", tr(i18n.KeyUiWordMotion6053a7899a)}, {"Stretch", tr(i18n.KeyUiWordMotion608ac75bab)},
	{"Kick", tr(i18n.KeyUiWordMotion6098657485)}, {"Tilt", tr(i18n.KeyUiWordMotion60467f29ac)}, {"Squeeze", tr(i18n.KeyUiWordMotion604b8163f5)}, {"Drop", tr(i18n.KeyUiWordMotion60E8605061)}, {"Shake", tr(i18n.KeyUiWordMotion60A624206d)},
	{"Typewriter", tr(i18n.KeyUiWordMotion60869ac4a9)}, {"JumpIn", tr(i18n.KeyUiWordMotion60Ef94c6e2)}, {"WipeIn", tr(i18n.KeyUiWordMotion60Cbe5d981)}, {"FadeIn", tr(i18n.KeyUiWordMotion602d1be944)},
}

func (a *App) wordPicker60(t *tokens60, x, y, w float32) string {
	m, live := &a.musicStage, a.Connected
	native := a.islandString("LyricWordMotion", "None")
	current := native
	if !live {
		if m.wordPreview != "" {
			current = m.wordPreview
		}
	} else if a.onCommand == nil && m.liveWord != "" {
		now := ui.Current().Now()
		// 仅在真机异步 IPC 乐观窗口且原生快照尚未变化时优先显示刚选中的特效，避免异步延迟错过预演动画
		if native != m.liveWordBase || now.Sub(m.liveWordAt) > 800*time.Millisecond {
			m.liveWord = ""
		} else {
			current = m.liveWord
		}
	}
	selected := 0
	for i, opt := range wordModes60 {
		if opt.key == current {
			selected = i
		}
	}
	cols, cell := chipGrid60(w, len(wordModes60))
	for i, opt := range wordModes60 {
		opt := opt
		kind := ButtonKindInset
		if i == selected {
			kind = ButtonKindChipOn
		}
		Button60(t, "word-mode-"+opt.key, x+float32(i%cols)*(cell+chipGap60), y+float32(i/cols)*chipPitch60, cell, chipH60, opt.title, "", kind, true, func() {
			if live != a.Connected {
				return
			}
			if live {
				m.liveWord = opt.key
				m.liveWordBase = native
				m.liveWordAt = ui.Current().Now()
				a.pushNative("LyricWordMotion", opt.key)
			} else {
				m.wordPreview = opt.key
			}
			if a.Page == PageHome || a.Page == PageIsland60 {
				m.plain, m.userPaused, m.playing = false, false, true
				m.start, m.elapsed = time.Time{}, 220*time.Millisecond
			}
			a.requestRebuild()
		}).AccessSelected(i == selected)
	}
	return wordModes60[selected].key
}

func wordModeTitle60(key string) string {
	for _, opt := range wordModes60 {
		if opt.key == key {
			return opt.title
		}
	}
	return tr(i18n.KeyUiWordMotion60581d8ac8)
}

func stageWord60(ch rune, i int, at float64, mode string, ink, accent uint32, dy, alpha, scale float64) {
	stageWordAt60(ch, i, 62, 0, 21, 60, 18, at, mode, ink, accent, dy, alpha, scale)
}

// stageWordAt60 在指定歌词行坐标槽内渲染单个汉字的 16 种逐字动效，胶囊态与展开卡共用同一套物理动作模型。
func stageWordAt60(ch rune, i int, baseX, baseY, cellW, cellH, fontSize float32, at float64, mode string, ink, accent uint32, dy, alpha, scale float64) {
	x := baseX + float32(i)*cellW
	index, t := math.Modf(at)
	if (mode == "Typewriter" || mode == "JumpIn" || mode == "WipeIn" || mode == "FadeIn") && i > int(index) {
		return
	}
	pulse := math.Sin(math.Pi * t)
	sx, angle := 1., 0.
	if i == int(index) {
		switch mode {
		case "Bounce":
			if t < .72 {
				dy -= 9.5 * math.Sin(t*math.Pi/.72)
			} else {
				dy -= 2.4 * math.Sin((t-.72)*math.Pi/.28)
			}
		case "Wave":
			dy -= 7.5 * pulse
		case "Pop":
			sx, scale = 1+.24*pulse, scale*(1+.34*pulse)
		case "Flip":
			scale *= max(.10, math.Abs(math.Cos(math.Pi*t)))
		case "Swing":
			angle = 18 * pulse * math.Sin(2*math.Pi*t)
		case "Glow":
			for _, d := range []float32{-2.5, -1.2, 1.2, 2.5} {
				centered60(string(ch), x+d*0.6, baseY+float32(dy)+d, cellW, cellH, fontSize, accent, 600).Style(s.Opacity(float32(alpha * .45 * pulse)))
			}
			sx, scale = 1+.08*pulse, scale*(1+.10*pulse)
		case "Stretch":
			sx, scale = 1-.26*pulse, scale*(1+.42*pulse)
		case "Kick":
			dy -= 10.5 * pulse * math.Sin(2*math.Pi*t)
		case "Tilt":
			angle, dy = -22*pulse, dy-4*pulse
			x += float32(5 * pulse)
		case "Squeeze":
			sx, scale = 1+.34*pulse, scale*(1-.36*pulse)
		case "Drop":
			dy -= 15 * pulse * math.Cos(4.25*t)
		case "Shake":
			x += float32(6.5 * pulse * math.Sin(8*math.Pi*t))
		case "JumpIn":
			dy += 11*(1-t)*(1-t) - 5*pulse
			alpha *= min(1, 3*t)
		case "FadeIn":
			alpha *= min(1, 3*t)
		case "WipeIn":
			w := float32(min(1, 1.35*t) * float64(cellW))
			ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(baseY), s.Width(w), s.Height(cellH), s.Overflow(s.Clip)).IgnoreInput(true).Children(func() {
				centered60(string(ch), 0, float32(dy), cellW, cellH, fontSize, ink, 600).Style(s.Opacity(float32(alpha)))
			})
			return
		}
	} else if mode == "Wave" && i == int(index)-1 {
		dy -= 5.2 * pulse * (1 - t)
	} else if mode == "Wave" && i == int(index)+1 {
		dy -= 5.2 * pulse * t
	}
	centered60(string(ch), x, baseY+float32(dy), cellW, cellH, fontSize, ink, 600).Style(
		s.Opacity(float32(alpha)),
		s.ScaleY(float32(scale)),
		s.ScaleX(float32(sx)),
		s.Rotate(float32(angle)),
	)
}
