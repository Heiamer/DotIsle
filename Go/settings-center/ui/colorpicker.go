// Compact reference color card, with an HSV pad, pastel hue strip and HEX field.
package ui

import (
	"fmt"
	"math"
	"math/rand/v2"
	"strings"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

var pickerPresets = [9]uint32{0xEE3F68, 0xCF4BE8, 0x8866ED, 0x32B68B, 0x26B4CD, 0x31B58A, 0x8ACB35, 0xF3A128, 0xFC722D}

type hsv struct{ h, s, v float64 }

func hsvFromRgb(rgb uint32) hsv {
	r := float64(rgb>>16&255) / 255
	g := float64(rgb>>8&255) / 255
	b := float64(rgb&255) / 255
	max, min := r, r
	if g > max {
		max = g
	}
	if b > max {
		max = b
	}
	if g < min {
		min = g
	}
	if b < min {
		min = b
	}
	delta := max - min
	v := max
	s := 0.0
	if max > 0 {
		s = delta / max
	}
	hh := 0.0
	if delta > 0 {
		switch max {
		case r:
			hh = (g - b) / delta
			if g < b {
				hh += 6
			}
		case g:
			hh = (b-r)/delta + 2
		default:
			hh = (r-g)/delta + 4
		}
		hh /= 6
	}
	return hsv{hh, s, v}
}

func (c hsv) rgb() uint32 {
	h := c.h - float64(int(c.h))
	i := int(h * 6)
	f := h*6 - float64(i)
	p := c.v * (1 - c.s)
	q := c.v * (1 - f*c.s)
	t := c.v * (1 - (1-f)*c.s)
	var r, g, b float64
	switch i % 6 {
	case 0:
		r, g, b = c.v, t, p
	case 1:
		r, g, b = q, c.v, p
	case 2:
		r, g, b = p, c.v, t
	case 3:
		r, g, b = p, q, c.v
	case 4:
		r, g, b = t, p, c.v
	default:
		r, g, b = c.v, p, q
	}
	return uint32(r*255+0.5)<<16 | uint32(g*255+0.5)<<8 | uint32(b*255+0.5)
}

// pickerState holds the draft until outside-click or Enter commits it.
type pickerState struct {
	key, title         string
	original, fallback uint32
	hsv                hsv
	hsvSig             *ui.Signal[hsv]
	hex, err           string
	hexSig             *ui.Signal[string]
	anchor             ui.Rect
	onCommit           func(hex string)
	onReset            func()
}

func (a *App) openPicker(key, title string, current, def uint32) {
	a.openPickerCallback(key, title, current, def, nil, nil)
}

// openPickerCallback 打开复用的 Color Card 取色板，并在提交或重置时回调自定义处理函数（用于按组件自定义彩卡颜色等场景）。
func (a *App) openPickerCallback(key, title string, current, def uint32, onCommit func(hex string), onReset func()) {
	a.paletteOpen = false
	hex := fmt.Sprintf("#%06X", current)
	initialHSV := hsvFromRgb(current)
	a.picker = &pickerState{
		key: key, title: title, original: current, fallback: def,
		hsv: initialHSV, hsvSig: ui.NewSignal(initialHSV), hex: hex, hexSig: ui.NewSignal(hex),
		onCommit: onCommit, onReset: onReset,
	}
	a.Refresh()
}

func (a *App) anchorPicker(e *ui.Element, key string) {
	if a.picker != nil && a.picker.key == key && a.picker.anchor.W == 0 {
		a.picker.anchor = e.Bounds()
	}
}

func (p *pickerState) setRGB(rgb uint32) {
	next := hsvFromRgb(rgb)
	if next.s == 0 {
		next.h = p.hsv.h
	}
	p.hsv, p.hex, p.err = next, fmt.Sprintf("#%06X", rgb), ""
	if p.hsvSig != nil {
		p.hsvSig.Set(p.hsv)
	}
	if p.hexSig != nil {
		p.hexSig.Set(p.hex)
	}
}

func (p *pickerState) updateHex() {
	nextHex := fmt.Sprintf("#%06X", p.hsv.rgb())
	p.hex, p.err = nextHex, ""
	if p.hsvSig != nil {
		p.hsvSig.Set(p.hsv)
	}
	if p.hexSig != nil {
		p.hexSig.Set(nextHex)
	}
}

func (a *App) pickerSave() {
	p := a.picker
	if p == nil {
		return
	}
	rgb, ok := parseHexColor(strings.TrimSpace(p.hex))
	if !ok {
		p.err = "请输入 6 位 HEX 色值"
		return
	}
	hex := fmt.Sprintf("#%06X", rgb)
	if p.onCommit != nil {
		commit := p.onCommit
		a.picker = nil
		commit(hex)
		a.toast, a.toastAt = "颜色已更新", a.frameNow
		return
	}
	if p.key == "IslandDynamicSeedColor" {
		a.pushNative("IslandColorSource", "Custom")
	}
	a.pushNative(p.key, hex)
	a.picker = nil
	a.toast, a.toastAt = "颜色已更新", a.frameNow
}

func (p *pickerState) bounds(w, h float32) ui.Rect {
	const pw, ph = float32(360), float32(540)
	x, y := (w-pw)/2, (h-ph)/2
	if p.anchor.W > 0 {
		x, y = p.anchor.X+p.anchor.W-pw, p.anchor.Y+p.anchor.H+10
		if y+ph > h-16 {
			y = p.anchor.Y - ph - 10
		}
		if y < TitlebarH+8 {
			y = h - ph - 16
		}
	}
	return ui.Rect{X: max(16, min(x, w-pw-16)), Y: max(TitlebarH+8, min(y, h-ph-16)), W: pw, H: ph}
}

func (a *App) colorPickerView(w, h float32) {
	p := a.picker
	if p == nil {
		return
	}
	if p.hexSig == nil {
		p.hexSig = ui.NewSignal(p.hex)
	}
	if p.hsvSig == nil {
		p.hsvSig = ui.NewSignal(p.hsv)
	}
	previousHSV := p.hsv
	ui.Overlay(func() {
		back := ui.Box().Key("color-overlay").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h)).
			Modal().Role(ui.RoleDialog).Label("调色板 · " + p.title)
		back.OverlayShortcut(0, ui.KeyEscape, func() {
			a.picker = nil
			a.requestRebuild()
		})
		back.OverlayShortcut(0, ui.KeyEnter, func() {
			a.pickerSave()
			a.requestRebuild()
		})
		back.OnClick(func() {
			a.pickerSave()
			a.requestRebuild()
		})
		back.Children(func() {
			t := theme60(&a.Palette)
			r := p.bounds(w, h)
			card := ui.Box().Key("color-card").Style(style.Position(style.Absolute), style.Left(r.X), style.Top(r.Y), style.Width(r.W), style.Height(r.H), style.Radius(32), style.Background(Col(t.surface)), style.BorderWidth(1), style.BorderColor(flatBorder60(&a.Palette))).Label("颜色卡片")
			elevationStyle(&card, &a.Palette, elevationPopover)
			popoverMotion(&a.Palette, &card)
			card.OnClick(func() {})
			card.Children(func() {
				for i, rgb := range pickerPresets {
					rgbVal := rgb
					swatch := ui.ButtonBase().Key("preset-"+itoa(i)).Style(style.Position(style.Absolute), style.Left(17+float32(i)*36), style.Top(16), style.Width(36), style.Height(40), style.Radius(20), style.Cursor(style.CursorPointer)).Label(fmt.Sprintf("预设颜色 #%06X", rgbVal))
					swatch.OnClick(func() {
						p.setRGB(rgbVal)
						a.requestRebuild()
					})
					swatch.Children(func() {
						ui.Box().Style(style.Position(style.Absolute), style.Left(6), style.Top(8), style.Width(24), style.Height(24), style.Radius(12), style.Background(Col(rgbVal))).IgnoreInput(true)
					})
				}
				const padW, padH = float32(336), float32(336)
				pad := ui.Box().Key("color-sv").Style(style.Position(style.Absolute), style.Left(12), style.Top(60), style.Width(padW), style.Height(padH), style.Radius(24), style.Overflow(style.Clip), style.Cursor(style.CursorCrosshair)).Focusable().Label("饱和度与明度")
				padClick(&pad, padW, padH, func(x, y float64) {
					p.hsv.s, p.hsv.v = x, 1-y
					p.updateHex()
				}, func() {
					a.requestRebuild()
				})
				pad.OnShortcut(0, ui.KeyLeft, func() {
					p.hsv.s = clamp01(p.hsv.s - .01)
					p.updateHex()
					a.requestRebuild()
				})
				pad.OnShortcut(0, ui.KeyRight, func() {
					p.hsv.s = clamp01(p.hsv.s + .01)
					p.updateHex()
					a.requestRebuild()
				})
				pad.OnShortcut(0, ui.KeyUp, func() {
					p.hsv.v = clamp01(p.hsv.v + .01)
					p.updateHex()
					a.requestRebuild()
				})
				pad.OnShortcut(0, ui.KeyDown, func() {
					p.hsv.v = clamp01(p.hsv.v - .01)
					p.updateHex()
					a.requestRebuild()
				})
				pad.Children(func() {
					ui.Dynamic(func() {
						cur := p.hsvSig.Get()
						ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(padW), style.Height(padH), ui.GradientFill(ui.LinearGradient{From: Col(0xFFFFFF), To: Col(hsv{cur.h, 1, 1}.rgb()), Angle: 90})).IgnoreInput(true)
						ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(padW), style.Height(padH), ui.GradientFill(ui.LinearGradient{From: AlphaCol(0, 0), To: Col(0), Angle: 180})).IgnoreInput(true)
						x := max(float32(12), min(float32(cur.s)*padW, padW-12))
						y := max(float32(12), min(float32(1-cur.v)*padH, padH-12))
						ui.Box().Style(style.Position(style.Absolute), style.Left(x-11), style.Top(y-11), style.Width(22), style.Height(22), style.Radius(11), style.BorderWidth(3.5), style.BorderColor(Col(0xFFFFFF)), style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0, .24)})).IgnoreInput(true)
					})
				})

				const hueW, hueH = float32(264), float32(30)
				hue := ui.Box().Key("color-hue").Style(style.Position(style.Absolute), style.Left(18), style.Top(416), style.Width(hueW), style.Height(hueH), style.Radius(15), style.Overflow(style.Clip), style.Cursor(style.CursorPointer)).Focusable().Label("色相")
				padClick(&hue, hueW, hueH, func(x, _ float64) {
					p.hsv.h = math.Mod(.94-x+1, 1)
					p.updateHex()
				}, func() {
					a.requestRebuild()
				})
				hue.OnShortcut(0, ui.KeyLeft, func() {
					p.hsv.h = clamp01(p.hsv.h - .005)
					p.updateHex()
					a.requestRebuild()
				})
				hue.OnShortcut(0, ui.KeyRight, func() {
					p.hsv.h = clamp01(p.hsv.h + .005)
					p.updateHex()
					a.requestRebuild()
				})
				stops := make([]ui.GradientStop, 7)
				for i := range stops {
					at := float64(i) / 6
					h := math.Mod(.94-at+1, 1)
					stops[i] = ui.GradientStop{Color: Col(hsv{h, .30, 1}.rgb()), At: float32(at)}
				}
				hue.Style(ui.GradientFill(ui.LinearGradient{Angle: 90, Stops: stops}))
				hue.Children(func() {
					ui.Dynamic(func() {
						cur := p.hsvSig.Get()
						x := 15 + float32(math.Mod(.94-cur.h+1, 1))*(hueW-30)
						ui.Box().Style(style.Position(style.Absolute), style.Left(x-11), style.Top(4), style.Width(22), style.Height(22), style.Radius(11), style.BorderWidth(3.5), style.BorderColor(Col(0xFFFFFF)), style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 2, Spread: 0, Color: AlphaCol(0, .16)})).IgnoreInput(true)
					})
				})
				shuffle := ui.ButtonBase().Key("color-shuffle").Style(style.Position(style.Absolute), style.Left(294), style.Top(407), style.Width(48), style.Height(48), style.Radius(24), style.Background(Col(t.inset)), style.Cursor(style.CursorPointer)).Label("随机颜色").Tooltip("随机颜色")
				hoverLayer(&shuffle, Col(t.inset), t.text, true)
				shuffle.OnClick(func() {
					p.hsv = hsv{rand.Float64(), .5 + rand.Float64()*.4, .8 + rand.Float64()*.2}
					p.updateHex()
					a.requestRebuild()
				})
				shuffle.Children(func() { Icon("shuffle", 13, 13, 22, t.text) })

				field := ui.Box().Key("color-field").Style(style.Position(style.Absolute), style.Left(18), style.Top(468), style.Width(324), style.Height(54), style.Radius(18), style.Background(Col(t.inset)))
				if p.err != "" {
					field.Style(style.BorderWidth(1), style.BorderColor(Col(t.red)))
				}
				field.Children(func() {
					reset := ui.ButtonBase().Key("color-reset").Style(style.Position(style.Absolute), style.Left(8), style.Top(7), style.Width(40), style.Height(40), style.Radius(20), style.Cursor(style.CursorPointer)).Label("恢复默认颜色").Tooltip("恢复默认颜色")
					reset.OnClick(func() {
						p.setRGB(p.fallback)
						if p.onReset != nil {
							resetFn := p.onReset
							a.picker = nil
							resetFn()
							a.toast, a.toastAt = "已恢复自动语义色", a.frameNow
						}
						a.requestRebuild()
					})
					reset.Children(func() {
						ui.Dynamic(func() {
							cur := p.hsvSig.Get()
							ui.Box().Style(style.Position(style.Absolute), style.Left(8), style.Top(8), style.Width(24), style.Height(24), style.Radius(12), style.Background(Col(cur.rgb()))).IgnoreInput(true)
						})
					})
					ui.Effect(func() {
						v := p.hexSig.Get()
						if v != p.hex {
							p.hex = v
							p.err = ""
							if rgb, ok := parseHexColor(p.hex); ok {
								next := hsvFromRgb(rgb)
								if next.s == 0 {
									next.h = p.hsv.h
								}
								p.hsv = next
								if p.hsvSig != nil {
									p.hsvSig.Set(p.hsv)
								}
							}
							a.requestAnimFrame()
						}
					})
					ui.TextInput(p.hexSig).
						MaxLength(7).
						OnTextKey(func(k ui.TextKey) bool {
							if k.Key != ui.KeyEnter || k.Mods != 0 {
								return false
							}
							p.hex = k.Text()
							a.pickerSave()
							a.requestRebuild()
							return true
						}).Style(style.Position(style.Absolute), style.Left(60), style.Top(8), style.Width(246), style.Height(38), style.Font(UIFont), style.FontSize(21), style.FontWeight(400), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).FocusRing(false).Label("HEX 色值")
				})
				if p.err != "" {
					Label(p.err, 26, 446, 11, t.red, false, 258)
				}
			})
		})
	})
	if p.hsv != previousHSV {
		a.requestAnimFrame()
	}
}

var padDragging bool

// PointerPosition is local to the element. Keep capture when dragging outside.
func padClick(e *ui.Element, w, h float32, onPoint func(fx, fy float64), onDone func()) {
	e.OnPointer(func(ev ui.PointerEvent) {
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button == 0 {
				padDragging = true
				onPoint(clamp01(float64(ev.X/w)), clamp01(float64(ev.Y/h)))
			}
		case ui.PointerMove:
			if padDragging && ev.Button == 0 {
				onPoint(clamp01(float64(ev.X/w)), clamp01(float64(ev.Y/h)))
			}
		case ui.PointerRelease, ui.PointerCancel:
			wasDragging := padDragging
			padDragging = false
			if wasDragging && onDone != nil {
				onDone()
			}
		}
	})
}
