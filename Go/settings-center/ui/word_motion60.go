package ui

import (
	"math"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

var wordModes60 = [...]struct{ key, title string }{
	{"None", "静止"}, {"Bounce", "弹跳"}, {"Wave", "波浪"}, {"Pop", "放大"},
	{"Flip", "翻转"}, {"Swing", "摇摆"}, {"Glow", "浮光"}, {"Stretch", "拉伸"},
	{"Kick", "踢踏"}, {"Tilt", "斜掠"}, {"Squeeze", "压缩"}, {"Drop", "落字"}, {"Shake", "震颤"},
	{"Typewriter", "打字"}, {"JumpIn", "蹦字"}, {"WipeIn", "擦显"}, {"FadeIn", "淡入"},
}

const wordPickerGap60, wordPickerButtonH60 = 6, 30

func wordPickerSize60(w float32) (cols int, cell, height float32) {
	const minCell = 54
	cols = max(1, min(4, int((w+wordPickerGap60)/(minCell+wordPickerGap60))))
	cell = (w - float32(cols-1)*wordPickerGap60) / float32(cols)
	rows := (len(wordModes60) + cols - 1) / cols
	height = float32(rows*(wordPickerButtonH60+wordPickerGap60) - wordPickerGap60)
	return
}

func (a *App) wordPicker60(t *tokens60, x, y, w float32) string {
	m, live := &a.musicStage, a.Connected
	current := a.islandString("LyricWordMotion", "None")
	if !live && m.wordPreview != "" {
		current = m.wordPreview
	}
	selected := 0
	for i, opt := range wordModes60 {
		if opt.key == current {
			selected = i
		}
	}
	cols, cell, _ := wordPickerSize60(w)
	for i, opt := range wordModes60 {
		opt := opt
		kind := ButtonKindInset
		if i == selected {
			kind = ButtonKindPrimary
		}
		Button60(t, "word-mode-"+opt.key, x+float32(i%cols)*(cell+6), y+float32(i/cols)*36, cell, 30, opt.title, "", kind, true, func() {
			if live != a.Connected {
				return
			}
			if live {
				a.pushNative("LyricWordMotion", opt.key)
			} else {
				m.wordPreview = opt.key
			}
			if a.Page == PageHome && !t.reducedMotion && !ui.Current().Preferences().ReduceMotion {
				m.plain, m.playing = false, true
				m.start, m.elapsed = time.Time{}, 500*time.Millisecond
			}
			a.requestRebuild()
		}).AccessSelected(i == selected)
	}
	return wordModes60[selected].key
}

func stageWord60(ch rune, i int, at float64, mode string, ink, accent uint32, dy, alpha, scale float64) {
	x := 62 + float32(i)*21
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
				dy -= 6 * math.Sin(t*math.Pi/.72)
			} else {
				dy -= 1.5 * math.Sin((t-.72)*math.Pi/.28)
			}
		case "Wave":
			dy -= 5 * pulse
		case "Pop":
			sx, scale = 1+.17*pulse, scale*(1+.25*pulse)
		case "Flip":
			scale *= max(.12, math.Abs(math.Cos(math.Pi*t)))
		case "Swing":
			angle = 14 * pulse * math.Sin(2*math.Pi*t)
		case "Glow":
			for _, d := range []float32{-2, -1, 1, 2} {
				centered60(string(ch), x, float32(dy)+d, 21, 60, 18, accent, 600).Style(s.Opacity(float32(alpha * .34 * pulse)))
			}
		case "Stretch":
			sx, scale = 1-.22*pulse, scale*(1+.34*pulse)
		case "Kick":
			dy -= 8 * pulse * math.Sin(2*math.Pi*t)
		case "Tilt":
			angle, dy = -18*pulse, dy-3*pulse
			x += float32(4 * pulse)
		case "Squeeze":
			sx, scale = 1+.28*pulse, scale*(1-.32*pulse)
		case "Drop":
			dy -= 12 * pulse * math.Cos(4.25*t)
		case "Shake":
			x += float32(5 * pulse * math.Sin(8*math.Pi*t))
		case "JumpIn":
			dy += 9*(1-t)*(1-t) - 4*pulse
			alpha *= min(1, 3*t)
		case "FadeIn":
			alpha *= min(1, 3*t)
		case "WipeIn":
			w := float32(min(1, 1.35*t) * 21)
			ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(0), s.Width(w), s.Height(60), s.Overflow(s.Clip)).IgnoreInput(true).Children(func() {
				centered60(string(ch), 0, float32(dy), 21, 60, 18, ink, 600).Style(s.Opacity(float32(alpha)))
			})
			return
		}
	} else if mode == "Wave" && i == int(index)-1 {
		dy -= 3.9 * pulse * (1 - t)
	} else if mode == "Wave" && i == int(index)+1 {
		dy -= 3.9 * pulse * t
	}
	centered60(string(ch), x, float32(dy), 21, 60, 18, ink, 600).Style(s.Opacity(float32(alpha)), s.ScaleY(float32(scale)), s.ScaleX(float32(sx)), s.Rotate(float32(angle)))
}
