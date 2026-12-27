package ui

import (
	"math"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type lyricLayers60 [4]bool

var lyricLayerOptions60 = [...]struct{ key, title string }{
	{"LyricEmojiEnabled", "Emoji"},
	{"LyricSnowEnabled", "飘雪"},
	{"LyricPetalsEnabled", "落樱"},
	{"LyricStarsEnabled", "星芒"},
}

func (a *App) lyricLayers60(t *tokens60, x, y, w float32) lyricLayers60 {
	var layers lyricLayers60
	m, live := &a.musicStage, a.Connected
	cell := (w - 18) / 4
	for i, opt := range lyricLayerOptions60 {
		i, opt := i, opt
		on := a.leafBool(opt.key, false)
		if !live {
			on = m.layers[i]
		}
		layers[i] = on
		kind := ButtonKindInset
		if on {
			kind = ButtonKindPrimary
		}
		Button60(t, "layer-"+opt.key, x+float32(i)*(cell+6), y, cell, 30, opt.title, "", kind, true, func() {
			if live != a.Connected {
				return
			}
			if live {
				a.pushNative(opt.key, !on)
			} else {
				m.layers[i] = !on
			}
			if a.Page == PageHome && !on {
				m.plain = false
				if !t.reducedMotion {
					m.start, m.elapsed, m.playing = time.Time{}, stageDuration60/2-180*time.Millisecond, true
				}
			}
			a.requestRebuild()
		}).AccessSelected(on)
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
