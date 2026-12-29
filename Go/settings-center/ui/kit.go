// Native control primitives use HeroUI v3 Default metrics and surfaces.
// Source rules and the screenshot overrides are documented in docs/HEROUI-DEFAULT.md.
// Layout values are float32 DIPs, matching the MyGo APIs.
package ui

import (
	"fmt"
	"math"
	"unicode"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func textFamily(value string) string {
	for _, r := range value {
		if unicode.Is(unicode.Han, r) {
			return "Noto Sans SC, Microsoft YaHei UI, sans-serif"
		}
	}
	return UIFont
}

// Col wraps an opaque RGB color.
func Col(rgb uint32) style.Color {
	return style.RGBA(uint8(rgb>>16&255), uint8(rgb>>8&255), uint8(rgb&255), 1)
}

// AlphaCol wraps an RGB color with a separate alpha, like draw::alpha.
func AlphaCol(rgb uint32, a float64) style.Color {
	return style.RGBA(uint8(rgb>>16&255), uint8(rgb>>8&255), uint8(rgb&255), float32(a))
}

// MixCol blends two opaque colors, identical to widgets::Ui::mix.
func MixCol(a, b uint32, t float64) style.Color {
	return Col(mix(a, b, t))
}

// The fixed line box keeps the original page measurements stable.
func LineHeight(size float32) float32 { return size * 1.35 }

// textLine uses the embedded Noto Sans SC family for Latin and Chinese content.
func textLine(text string, size float32, rgb uint32, bold bool) ui.Element {
	// TODO(mygo 1.0): .Font(textFamily(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .FixedLineHeight(LineHeight(size)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FixedLineHeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .TextColor(Col(rgb)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	t := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(size), style.FixedLineHeight(LineHeight(size)), style.TextColor(Col(rgb)))
	if bold {
		// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
		t = t.Style(style.FontWeight(500))
	}
	return t
}

// Label places one text line at (x, y) with the Vello label semantics; maxw cuts the
// line with an ellipsis like the Vello clip.
func Label(text string, x, y, size float32, rgb uint32, bold bool, maxw float32) *ui.Element {
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(maxw))
	e.Children(func() {
		// TODO(mygo 1.0): .Font(textFamily(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .FixedLineHeight(LineHeight(size)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FixedLineHeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .TextColor(Col(rgb)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		line := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(size), style.FixedLineHeight(LineHeight(size)), style.TextColor(Col(rgb)), style.SingleLine(true))
		if bold {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(style.FontWeight(500))
		}
	})
	return &e
}

// CenteredText centers one line in a rect (widgets::Ui::center).
func CenteredText(text string, x, y, w, h, size float32, rgb uint32, bold bool) *ui.Element {
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center))
	e.Children(func() {
		// TODO(mygo 1.0): .Font(textFamily(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .TextColor(Col(rgb)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		line := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(size), style.FixedLineHeight(size*1.18), style.TextColor(Col(rgb)), style.SingleLine(true))
		if bold {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(style.FontWeight(500))
		}
	})
	return &e
}

// Icon draws a Material Symbol at (x, y) with a size and color.
func Icon(name string, x, y, size float32, rgb uint32) *ui.Element {
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size), style.Justify(style.Center), style.Align(style.Center))
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if svg := Symbol(name); svg != nil {
		e.Children(func() {
			// TODO(mygo 1.0): .TextColor(Col(rgb)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Icon(svg).Style(style.FontSize(size), style.TextColor(Col(rgb)))
		})
	}
	return &e
}

// Panel applies the shared Default card surface.
func Panel(p *Palette, x, y, w, h float32, rgb uint32) *ui.Element {
	// TODO(mygo 1.0): .Background(Col(rgb)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Background(Col(rgb)))
	continuousCardStyle(&e, p, rgb, CardRadius)
	return &e
}

// hoverLayer composites feedback over the real fill, preserving opaque buttons.
func hoverLayer(e *ui.Element, base style.Color, fg uint32, enabled bool) {
	if !enabled {
		return
	}
	// mygo Background replaces the fill (element.go e.bg = c), so the state
	// layer must be composited over the base here: a bare alpha tint would
	// erase solid fills and leave white-on-white controls invisible while the
	// pointer rests on them (widgets.rs blends the state layer over the fill).
	e.Style(
		style.Hover(style.Background(overCol(base, AlphaCol(fg, 0.08)))),
		style.Pressed(style.Background(overCol(base, AlphaCol(fg, 0.12)))),
	)
}

// overCol composites tint over base with source-over alpha, like draw::over.
func overCol(base, tint style.Color) style.Color {
	if base.A == 0 {
		return tint
	}
	ta, ba := float64(tint.A)/255, float64(base.A)/255
	oa := ta + ba*(1-ta)
	if oa <= 0 {
		return style.Transparent
	}
	ch := func(tc, bc uint8) uint8 {
		return uint8(math.Round((float64(tc)*ta + float64(bc)*ba*(1-ta)) / oa))
	}
	return style.RGBA(ch(tint.R, base.R), ch(tint.G, base.G), ch(tint.B, base.B), float32(oa))
}

// FieldOutline strokes the active field of a dialog with the 2px primary line of
// views.rs draw::outline. The box is built on every frame, transparent while the
// field is unfocused, rather than left out of the tree while it is unfocused:
// MyGo identifies an element by its parent and its index among that parent's
// children (mygo ui/context.go: e.id = mix(p.id, uint64(p.nchild)+...)), so a
// decoration inserted on focus shifts the identity of every later sibling, the
// press already bound to a button below the field (mygo ui/input.go pointerDown ->
// rt.pressed) is never read by the button the next frame builds, and the click is
// swallowed until the second press. Keep the panel's child count constant, and
// IgnoreInput so the stroke over the field does not take the field's own press.
func FieldOutline(x, y, w, h, radius float32, focused bool, rgb uint32) {
	border := style.Color{}
	if focused {
		border = Col(rgb)
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(radius), style.BorderWidth(2), style.BorderColor(border)).IgnoreInput(true)
}

// Button is the minimalist monochrome pill button: obsidian black in light mode,
// pure ivory white in dark mode; tonal secondary uses frosted glass.
func Button(p *Palette, label string, x, y, w, h float32, text, iconName string, tonal, enabled bool, onClick func()) *ui.Element {
	if currentBuildApp != nil && currentBuildApp.Shell60 && w > h && text != "" {
		t := theme60(p)
		kind := ButtonKindPrimary
		if tonal {
			kind = ButtonKindSecondary
		}
		btn := Button60(&t, label, x, y, w, h, text, iconName, kind, enabled, onClick)
		btn.Label(label)
		return btn
	}
	s := &p.Scheme
	var bgRGB, fgRGB uint32 = s.SecondaryContainer, s.OnSurface
	if enabled {
		if tonal {
			bgRGB, fgRGB = s.SecondaryContainer, s.OnSecondaryContainer
		} else {
			bgRGB, fgRGB = s.Primary, s.OnPrimary
		}
	}
	radius := h / 2 // ItosEO/COUI-Kit CouiButtonDefaults.shape: 自动全胶囊圆角
	if radius < 10 {
		radius = 10
	}
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center), style.Gap(8), style.Radius(radius), style.Cursor(style.CursorPointer)).Label(label)
	if !enabled {
		// TODO(mygo 1.0): .Opacity is an attribute now: put s.Opacity(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		e.Style(style.Background(Col(bgRGB))).Disabled(true).Style(ui.LiveOpacity(.30))
	} else if !tonal && !p.HighContrast {
		// ItosEO/COUI-Kit CouiButtonDefaults.primaryColors: 主题强调色 + 纯白字，无硬黑块描边
		bg := s.Primary
		fgRGB = s.OnPrimary
		e.Style(
			style.Background(Col(bg)),
			style.Hover(style.Background(Col(mixRGB(bg, 0xFFFFFF, 0.08)))),
			style.Pressed(style.Background(Col(mixRGB(bg, 0x000000, 0.10)))),
		)
	} else if tonal && !p.HighContrast {
		// ItosEO/COUI-Kit CouiButtonDefaults.secondaryColors: Light #14000000 / Dark #1AFFFFFF
		base := AlphaCol(0x000000, 0.08)
		hoverBg := AlphaCol(0x000000, 0.12)
		pressBg := AlphaCol(0x000000, 0.16)
		fgRGB = s.OnSurface
		if p.Dark {
			base = AlphaCol(0xFFFFFF, 0.10)
			hoverBg = AlphaCol(0xFFFFFF, 0.15)
			pressBg = AlphaCol(0xFFFFFF, 0.20)
		}
		e.Style(
			style.Background(base),
			style.Hover(style.Background(overCol(hoverBg, AlphaCol(fgRGB, 0.08)))),
			style.Pressed(style.Background(overCol(pressBg, AlphaCol(fgRGB, 0.12)))),
		)
	} else {
		e.Style(style.Background(Col(bgRGB)))
		if p.HighContrast {
			e.Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
		}
		hoverLayer(&e, Col(bgRGB), fgRGB, true)
	}
	pressMotion(p, &e, enabled)
	if enabled && onClick != nil {
		e.OnClick(wrapClick(onClick))
	}
	e.Children(func() {
		if iconName != "" {
			ui.Icon(Symbol(iconName)).Style(style.FontSize(16), style.TextColor(Col(fgRGB)))
		}
		ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(14), style.FixedLineHeight(LineHeight(14)), style.TextColor(Col(fgRGB)), style.FontWeight(500), style.SingleLine(true))
	})
	return &e
}

// IconButton is the minimalist glass icon control.
func IconButton(p *Palette, label string, x, y, w, h float32, iconName string, filled, enabled bool, onClick func()) *ui.Element {
	s := &p.Scheme
	var fgRGB uint32 = s.OnSurfaceVariant
	var bg style.Color = style.Transparent
	if filled && enabled {
		bg, fgRGB = Col(s.Primary), s.OnPrimary
	} else if !enabled {
		bg = Col(s.High)
	}
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center), style.Radius(ButtonRadius), style.Background(bg), style.Cursor(style.CursorPointer)).Label(label)
	if !enabled {
		e.Disabled(true).Style(ui.LiveOpacity(.5))
	} else if filled && !p.HighContrast {
		// ItosEO/COUI-Kit CouiButtonDefaults.primaryColors
		fill := s.Primary
		fgRGB = s.OnPrimary
		e.Style(
			style.Background(Col(fill)),
			style.Hover(style.Background(Col(mixRGB(s.Primary, 0xFFFFFF, 0.10)))),
			style.Pressed(style.Background(Col(mixRGB(s.Primary, 0x000000, 0.12)))),
		)
	} else {
		if !p.HighContrast {
			glassHover := AlphaCol(0x111827, 0.055)
			if p.Dark {
				glassHover = AlphaCol(0xFFFFFF, 0.10)
			}
			e.Style(
				style.Hover(style.Background(glassHover)),
				style.Pressed(style.Background(overCol(bg, AlphaCol(fgRGB, 0.12)))),
			)
		} else {
			hoverLayer(&e, bg, fgRGB, enabled)
		}
	}
	pressMotion(p, &e, enabled)
	if enabled && onClick != nil {
		e.OnClick(wrapClick(onClick))
	}
	e.Children(func() {
		ui.Icon(Symbol(iconName)).Style(style.FontSize(18), style.TextColor(Col(fgRGB)))
	})
	return &e
}

// Chip is the selection pill: minimalist muted unselected, pure white floating when selected.
func Chip(p *Palette, label string, x, y, w, h float32, text string, selected bool, onClick func()) *ui.Element {
	if currentBuildApp != nil && currentBuildApp.Shell60 {
		t := theme60(p)
		kind := ButtonKindInset
		if selected {
			kind = ButtonKindChipOn
		}
		btn := Button60(&t, label, x, y, w, h, text, "", kind, true, onClick)
		btn.Label(label).AccessSelected(selected)
		return btn
	}
	s := &p.Scheme
	radius, bg, fg := float32(24), Col(s.SecondaryContainer), Col(s.OnSurfaceVariant)
	if !p.HighContrast {
		if p.Dark {
			bg = AlphaCol(0xFFFFFF, 0.06)
		} else {
			bg = AlphaCol(0x111827, 0.05)
		}
	}
	if selected {
		bg, fg = Col(s.Container), Col(s.OnSurface)
	}
	e := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center), style.Radius(radius), style.Background(bg), style.Cursor(style.CursorPointer)).Label(label)
	if selected {
		surfaceStyle(&e, p, s.Container, radius)
	} else if !p.HighContrast {
		e.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0x111827, 0.05)))
		if p.Dark {
			e.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, 0.08)))
		}
	} else {
		e.Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
	}
	hoverLayer(&e, bg, s.OnSurface, true)
	if onClick != nil {
		e.OnClick(wrapClick(onClick))
	}
	e.Children(func() {
		t := ui.Text(text).Style(style.Font(textFamily(text)), style.FontSize(14), style.FixedLineHeight(LineHeight(14)), style.TextColor(fg), style.SingleLine(true))
		if selected {
			t.Style(style.FontWeight(500))
		}
	})
	return &e
}

// Keep old call sites centered in their 44dp slots while using the shell switch.
func Switch(p *Palette, label string, x, y float32, on bool, onClick func()) *ui.Element {
	if currentBuildApp != nil && currentBuildApp.Shell60 {
		t := theme60(p)
		btn := toggle60(&t, x+2, y+1, on, onClick)
		btn.Key(fmt.Sprintf("switch-%.0f-%.0f-%s", x, y, label)).Label(label).AccessSelected(on)
		return btn
	}
	s := &p.Scheme
	track := s.SecondaryContainer
	if on {
		track = s.Primary
	}
	keyBase := fmt.Sprintf("%.0f-%.0f-%s", x, y, label)
	e := ui.ButtonBase().Key("switch-"+keyBase).Style(style.Position(style.Absolute), style.Left(x), style.Top(y+1), style.Width(44), style.Height(24), style.Radius(12), style.Cursor(style.CursorPointer)).Label(label)
	thumbCol := uint32(0xFFFFFF)
	if on {
		thumbCol = s.OnPrimary
	} else if p.HighContrast {
		thumbCol = s.OnSurface
	}
	if !p.HighContrast && on {
		e.Style(
			style.Background(Col(s.Primary)),
			style.Hover(style.Background(Col(mixRGB(s.Primary, 0xFFFFFF, 0.08)))),
		)
	} else if !p.HighContrast && !on {
		offBg := AlphaCol(0x000000, 0.16)
		if p.Dark {
			offBg = AlphaCol(0xFFFFFF, 0.25)
		}
		e.Style(style.Background(offBg))
		hoverLayer(&e, offBg, s.OnSurface, true)
	} else {
		e.Style(style.Background(Col(track)))
		e.Style(style.BorderWidth(1), style.BorderColor(Col(s.Outline)))
		hoverLayer(&e, Col(track), s.OnSurface, true)
	}
	if onClick != nil {
		e.OnClick(wrapClick(onClick))
	}
	thumbOffset := float32(0)
	if on {
		thumbOffset = 20
	}
	e.Children(func() {
		thumb := ui.Box().Key("switch-thumb-"+keyBase).Style(style.Position(style.Absolute), style.Left(3), style.Top(3), style.Width(18), style.Height(18), style.Radius(9), style.Background(Col(thumbCol))).IgnoreInput(true)
		thumb.Style(style.X(appSpringValue(thumb, "thumb-x", thumbOffset, motionSettle, p.ReducedMotion)), style.Y(0))
		if !p.HighContrast {
			if !p.Dark {
				thumb.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, .14)}))
			} else {
				thumb.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, .28)}))
			}
		}
	})
	return &e
}

// ToggleRow is a settings row: title 16 at y+9, detail 12 at y+36, switch right.
func ToggleRow(p *Palette, label string, x, y, w float32, title, detail string, on bool, onClick func()) *ui.Element {
	Label(title, x, y+9, 14, p.Scheme.OnSurface, false, w-100)
	Label(detail, x, y+32, 12, p.Scheme.OnSurfaceVariant, false, w-100)
	return Switch(p, label, x+w-52, y+8, on, onClick)
}

// Slider is the 5px track with a 22px thumb (widgets::Ui::slider look). Dragging
// previews locally; releasing commits once — the shell.rs pointer-up path — so a
// slow pipe round trip never snaps the knob back mid-drag. Idle frames follow the
// committed value when it changed elsewhere (snapshot sync).
type sliderDrag struct {
	fracSig    *ui.Signal[float64]
	pressedSig *ui.Signal[bool]
	frac       float64
	prev       float64
	hadPrev    bool
	commit     float64
	saw        bool
	held       bool // the pointer was down in some build since the last release
	pressed    bool
}

var sliderDrags = map[string]*sliderDrag{}

func Slider(p *Palette, label string, x, y, w, h float32, committed float64, enabled bool, onCommit func(fraction float64)) *ui.Element {
	return sliderControl(p, label, x, y, w, h, committed, enabled, onCommit, sliderVisualReactive, sliderVisual)
}

// Seekbar keeps the native captured drag and keyboard contract with Kore's thin track.
func Seekbar(p *Palette, label string, x, y, w, h float32, committed float64, enabled bool, onCommit func(float64)) *ui.Element {
	return sliderControl(p, label, x, y, w, h, committed, enabled, onCommit, koreSeekVisualReactive, koreSeekVisual)
}

func sliderControl(
	p *Palette,
	label string,
	x, y, w, h float32,
	committed float64,
	enabled bool,
	onCommit func(float64),
	reactiveVisual func(*Palette, float32, float32, *ui.Signal[float64], *ui.Signal[bool], bool),
	staticVisual func(*Palette, float32, float32, float64, bool, bool),
) *ui.Element {
	st := sliderDrags[label]
	if st == nil {
		v := clamp01(committed)
		st = &sliderDrag{
			fracSig:    ui.NewSignal(v),
			pressedSig: ui.NewSignal(false),
			frac:       v,
			commit:     v,
			saw:        true,
		}
		sliderDrags[label] = st
	}
	if st.fracSig == nil {
		st.fracSig = ui.NewSignal(st.frac)
	}
	if st.pressedSig == nil {
		st.pressedSig = ui.NewSignal(st.pressed)
	}
	var e ui.Element
	if enabled {
		// 空闲态同步外部快照变更的提交值，拖拽期间保持本地预览值不被覆盖。
		if !st.held && (!st.saw || st.commit != clamp01(committed)) {
			st.commit = clamp01(committed)
			st.saw = true
			if !st.hadPrev || st.frac == st.prev {
				st.frac = clamp01(committed)
				st.fracSig.Set(st.frac)
			}
		}
		knob := ui.SliderBase(st.fracSig, 0, 1).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h)).
			Label(label).FocusRing(false)
		knob.OnPointer(func(ev ui.PointerEvent) {
			switch ev.Kind {
			case ui.PointerPress:
				if ev.Button == 0 {
					st.pressed = true
					st.held = true
					st.pressedSig.Set(true)
					st.commit = clamp01(committed)
					st.saw = true
				}
			case ui.PointerRelease, ui.PointerCancel:
				if st.held {
					st.pressed = false
					st.held = false
					st.pressedSig.Set(false)
					v := clamp01(st.fracSig.Peek())
					st.frac = v
					st.commit = v
					st.saw = true
					if onCommit != nil {
						onCommit(v)
					}
				}
			}
		})
		// 拖拽移动仅更新本地信号预览；非按压态下的方向键微调立即触发 onCommit。
		knob.OnChange(func() {
			v := clamp01(st.fracSig.Peek())
			st.frac = v
			if !st.held && onCommit != nil {
				st.commit = v
				st.saw = true
				onCommit(v)
			}
		})
		knob.Children(func() { reactiveVisual(p, w, h, st.fracSig, st.pressedSig, true) })
		st.prev = st.frac
		st.hadPrev = true
		e = knob
	} else {
		box := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h)).Label(label)
		box.Children(func() { staticVisual(p, w, h, committed, false, false) })
		e = box
	}
	return &e
}

func clamp01(v float64) float64 {
	if v < 0 {
		return 0
	}
	if v > 1 {
		return 1
	}
	return v
}
