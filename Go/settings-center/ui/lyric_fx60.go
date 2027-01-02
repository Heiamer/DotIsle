package ui

import (
	"math"
	"time"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type lyricLayers60 [4]bool

var lyricLayerOptions60 = [...]struct {
	key, title string
	accent     uint32
}{
	{"LyricEmojiEnabled", "Emoji", 0xF59E0B},
	{"LyricSnowEnabled", "飘雪", 0x38BDF8},
	{"LyricPetalsEnabled", "落樱", 0xFB7185},
	{"LyricStarsEnabled", "星芒", 0xEAB308},
}

func (a *App) lyricLayers60(t *tokens60, x, y, w float32) lyricLayers60 {
	var layers lyricLayers60
	m, live := &a.musicStage, a.Connected
	const pad float32 = 3
	innerW := w - pad*2
	cell := (innerW - 18) / 4
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(chipH60+pad*2),
		s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)),
	).IgnoreInput(true)
	for i, opt := range lyricLayerOptions60 {
		i, opt := i, opt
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
		trayPill60(t, "layer-"+opt.key, opt.title, opt.title,
			x+pad+float32(i)*(cell+6), y+pad, cell, chipH60,
			on, true, opt.accent, true, func() {
				if live != a.Connected {
					return
				}
				if live {
					m.liveLayers[i] = !on
					m.liveLayersBase[i] = on
					m.liveLayersAt[i] = ui.Current().Now()
					a.pushNative(opt.key, !on)
				} else {
					m.layers[i] = !on
				}
				if (a.Page == PageHome || a.Page == PageIsland60) && !on {
					m.plain, m.userPaused, m.playing = false, false, true
					m.start, m.elapsed = time.Time{}, stageDuration60/2-220*time.Millisecond
				}
				a.requestRebuild()
			})
	}
	return layers
}

// Miniature vector faces keep the sample colorful even with a text-only UI font.
func stageBurstAnchor60(seconds float64) (anchor, age float64) {
	// Preview has two four-second lines of eight 21-DIP glyph cells.
	progress := math.Mod(max(0, seconds), 4) * 2
	index, fraction := math.Modf(progress)
	return 16.5 + index*21, fraction * .5
}

// lyricLayerAmbientPreview60 在胶囊态与展开卡全画幅中持续渲染飘雪/花瓣/星光/音符粒子，确保动效预演直观可见。
func lyricLayerAmbientPreview60(layers lyricLayers60, w, h float32, seconds float64) {
	if layers == (lyricLayers60{}) {
		return
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(w), s.Height(h), s.Overflow(s.Clip)).IgnoreInput(true).Draw(func(p *ui.Painter, r ui.Rect) {
		dot := func(x, y, dw, dh float64, rgb uint32, opacity float64) {
			if opacity <= 0.02 {
				return
			}
			p.Fill(ui.Rect{X: r.X + float32(x-dw/2), Y: r.Y + float32(y-dh/2), W: float32(dw), H: float32(dh)}, AlphaCol(rgb, opacity), float32(min(dw, dh)/2))
		}
		wf, hf := float64(r.W), float64(r.H)
		// 飘雪（多层晶莹雪粒缓慢飘落 + 轻摇）
		if layers[1] {
			for i := 0; i < 18; i++ {
				fi := float64(i)
				speed := 0.16 + 0.04*math.Mod(fi*1.7, 3)
				cy := math.Mod(fi*0.173+seconds*speed, 1.0)*(hf+10) - 5
				cx := math.Mod(fi*0.291+0.07*math.Sin(seconds*1.4+fi), 1.0) * wf
				sz := 2.4 + math.Mod(fi, 3)*1.1
				alpha := 0.45 + 0.45*math.Sin(seconds*2.1+fi)
				dot(cx, cy, sz, sz, 0xE6F6FF, alpha)
				dot(cx, cy, sz*2.2, sz*2.2, 0xBAE6FD, alpha*0.24)
			}
		}
		// 樱花瓣（柔粉椭圆斜向旋落）
		if layers[2] {
			for i := 0; i < 14; i++ {
				fi := float64(i)
				speed := 0.14 + 0.03*math.Mod(fi*1.3, 3)
				cy := math.Mod(fi*0.211+seconds*speed, 1.0)*(hf+12) - 6
				cx := math.Mod(fi*0.337+seconds*0.04+0.08*math.Cos(seconds*1.8+fi), 1.0) * wf
				pw := 5.5 + 2.5*math.Abs(math.Sin(seconds*2.6+fi))
				ph := 3.2 + 1.5*math.Abs(math.Cos(seconds*2.6+fi))
				dot(cx, cy, pw, ph, 0xFDA4C8, 0.78)
				dot(cx+1.2, cy-0.6, pw*0.55, ph*0.55, 0xFFE4EF, 0.65)
			}
		}
		// 星光（金色四角星芒呼吸闪烁）
		if layers[3] {
			for i := 0; i < 14; i++ {
				fi := float64(i)
				cx := math.Mod(fi*0.371+0.11, 1.0) * wf
				cy := math.Mod(fi*0.263+0.15, 1.0) * hf
				twinkle := 0.5 + 0.5*math.Sin(seconds*3.6+fi*1.9)
				if twinkle > 0.15 {
					arm := 3.5 + 4.5*twinkle
					dot(cx, cy, arm, 1.4, 0xFFE082, 0.85*twinkle)
					dot(cx, cy, 1.4, arm, 0xFFF4C4, 0.85*twinkle)
					dot(cx, cy, 2.6, 2.6, 0xFFFFFF, 0.9*twinkle)
				}
			}
		}
		// 音符/表情气泡（柔和彩球浮动）
		if layers[0] {
			cols := [4]uint32{0xFFCB39, 0xFF7EB6, 0x7DD3FC, 0xA7F3D0}
			for i := 0; i < 6; i++ {
				fi := float64(i)
				cy := hf - math.Mod(fi*0.19+seconds*0.22, 1.0)*(hf+14) + 7
				cx := math.Mod(fi*0.23+0.12+0.06*math.Sin(seconds*2+fi), 1.0) * wf
				dot(cx, cy, 9, 9, cols[i%4], 0.78)
				dot(cx-1.5, cy-1.5, 2.5, 2.5, 0xFFFFFF, 0.72)
			}
		}
	})
}

func lyricLayerPreview60(layers lyricLayers60, seconds float64) {
	if layers == (lyricLayers60{}) {
		return
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(56), s.Top(0), s.Width(182), s.Height(60), s.Overflow(s.Clip)).IgnoreInput(true).Draw(func(p *ui.Painter, r ui.Rect) {
		dot := func(x, y, w, h float64, rgb uint32, opacity float64) {
			p.Fill(ui.Rect{X: r.X + float32(x-w/2), Y: r.Y + float32(y-h/2), W: float32(w), H: float32(h)}, AlphaCol(rgb, opacity), float32(min(w, h)/2))
		}
		anchor, age := stageBurstAnchor60(seconds)
		u := age / .56
		fade := min(u*13, (1-u)*3.4)
		for i := 0; i < 5; i++ {
			k := float64(i)
			x := anchor + (k-2)*u*12
			y := 30 - math.Sin(u*math.Pi)*(10+k*2)
			if layers[1] {
				for j := 0; j < 6; j++ {
					a := float64(j)*math.Pi/3 + u*2
					dot(x+2.4*math.Cos(a), y+2.4*math.Sin(a), 1.6, 1.6, 0xDBF3FF, fade)
				}
				dot(x, y, 2.5, 2.5, 0xDBF3FF, fade)
			}
			if layers[2] {
				dot(x+1, y+4, 5+2*math.Sin(k+u*5), 3, 0xFFA8C8, fade)
				dot(x+2, y+2.5, 3, 3, 0xFFE1ED, fade)
			}
			if layers[3] {
				sx := anchor + (k-2)*u*16
				dot(sx, y-3, 1.5, 6, 0xFFDD85, fade)
				dot(sx, y-3, 5, 1.5, 0xFFF2BF, fade)
			}
		}
		if !layers[0] {
			return
		}
		for i := 0; i < 1; i++ {
			if u <= 0 || u >= 1 {
				continue
			}
			bounce := math.Sin(u * math.Pi / .72)
			if u > .72 {
				bounce = .37 * math.Sin((u-.72)*math.Pi/.28)
			}
			x := max(9., min(173., anchor+math.Sin(float64(i)*7.1+seconds)*(5+u*12)))
			y := 30 - 21*bounce
			z := min(1., min(u*11, (1-u)*5))
			face := func(dx, dy, w, h float64, c uint32) { dot(x+dx*z, y+dy*z, w*z, h*z, c, 1) }
			face(0, 0, 16, 16, 0xFFCB39)
			style := (i + int(seconds/4)) % 3
			if style == 2 {
				face(0, -2, 14, 1.5, 0x251B2A)
			}
			for _, dir := range []float64{-1, 1} {
				switch style {
				case 0:
					face(dir*3, -2, 2, 3.5, 0x402226)
				case 1:
					face(dir*3, -2, 4.8, 3.6, 0xEF305A)
					face(dir*3, -.5, 2, 2, 0xEF305A)
				case 2:
					face(dir*3, -1, 5, 4, 0x201B35)
				}
			}
			face(0, 3, 7, 4, 0x702439)
			face(0, 2, 6, 1.5, 0xFFFFFF)
		}
	})
}
