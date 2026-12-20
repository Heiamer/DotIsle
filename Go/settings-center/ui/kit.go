// Native control primitives use HeroUI v3 Default metrics and surfaces.
// Source rules and the screenshot overrides are documented in docs/HEROUI-DEFAULT.md.
// Layout values are float32 DIPs, matching the MyGo APIs.
package ui

import (
	"fmt"
	"math"
	"unicode"

	"dotisle/settings/i18n"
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
func Col(rgb uint32) ui.Color {
	return ui.RGBA(uint8(rgb>>16&255), uint8(rgb>>8&255), uint8(rgb&255), 1)
}

// AlphaCol wraps an RGB color with a separate alpha, like draw::alpha.
func AlphaCol(rgb uint32, a float64) ui.Color {
	return ui.RGBA(uint8(rgb>>16&255), uint8(rgb>>8&255), uint8(rgb&255), float32(a))
}

// MixCol blends two opaque colors, identical to widgets::Ui::mix.
func MixCol(a, b uint32, t float64) ui.Color {
	return Col(mix(a, b, t))
}

// The fixed line box keeps the original page measurements stable.
func LineHeight(size float32) float32 { return size * 1.35 }

// textLine uses the embedded Noto Sans SC family for Latin and Chinese content.
func textLine(c *ui.Context, text string, size float32, rgb uint32, bold bool) ui.Element {
	text = i18n.Tr(text)
	sz := scaledSize(c, size)
	t := ui.Text(c, text).Font(textFamily(text)).FontSize(sz).FixedLineHeight(LineHeight(sz)).TextColor(Col(rgb))
	if bold {
		t = t.FontWeight(500)
	}
	return t
}

// Label places one text line at (x, y) with the Vello label semantics; maxw cuts the
// line with an ellipsis at 100% scale and wraps cleanly when text scaling is active.
func Label(c *ui.Context, text string, x, y, size float32, rgb uint32, bold bool, maxw float32) *ui.Element {
	text = i18n.Tr(text)
	ts := textScale(c)
	sz := size * ts
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(maxw)
	e.Children(func() {
		line := ui.Text(c, text).Font(textFamily(text)).FontSize(sz).FixedLineHeight(LineHeight(sz)).
			TextColor(Col(rgb))
		if ts <= 1.01 {
			line.SingleLine()
		}
		if bold {
			line.FontWeight(500)
		}
	})
	return &e
}

// ErrorAlert renders an inline validation error message with RoleAlert so screen readers
// announce it via MyGo's live-region alert channel without moving keyboard focus.
func ErrorAlert(c *ui.Context, text string, x, y, size float32, rgb uint32, bold bool, maxw float32) *ui.Element {
	e := Label(c, text, x, y, size, rgb, bold, maxw)
	e.Role(ui.RoleAlert).Label(text)
	return e
}

// CenteredText centers one line in a rect (widgets::Ui::center).
func CenteredText(c *ui.Context, text string, x, y, w, h, size float32, rgb uint32, bold bool) *ui.Element {
	text = i18n.Tr(text)
	ts := textScale(c)
	sz := size * ts
	if ts > 1.01 {
		h = max(h, sz*1.25)
	}
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center)
	e.Children(func() {
		line := ui.Text(c, text).Font(textFamily(text)).FontSize(sz).FixedLineHeight(sz * 1.18).TextColor(Col(rgb))
		if ts <= 1.01 {
			line.SingleLine()
		}
		if bold {
			line.FontWeight(500)
		}
	})
	return &e
}

// Icon draws a Material Symbol at (x, y) with a size and color.
func Icon(c *ui.Context, name string, x, y, size float32, rgb uint32) *ui.Element {
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).
		Justify(ui.Center).AlignItems(ui.Center)
	if svg := Symbol(name); svg != nil {
		e.Children(func() {
			ui.Icon(c, svg).FontSize(size).TextColor(Col(rgb))
		})
	}
	return &e
}

// Panel applies the shared Default card surface.
func Panel(c *ui.Context, p *Palette, x, y, w, h float32, rgb uint32) *ui.Element {
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Background(Col(rgb))
	continuousCardStyle(&e, p, rgb, CardRadius)
	return &e
}

// MinHitTargetDIP is the WCAG 2.2 Success Criterion 2.5.8 (Level AA) minimum pointer target floor.
const MinHitTargetDIP float32 = 24

// MinHitTarget enforces at least a 24x24 DIP pointer hit box on e,
// modeled on WCAG 2.2 Technique C42 (min-width and min-height).
func MinHitTarget(e ui.Element) ui.Element {
	return e.MinWidth(MinHitTargetDIP).MinHeight(MinHitTargetDIP)
}

// MinHitBounds expands a visual rect (x, y, w, h) to at least 24x24 DIP,
// returning the expanded hit rect and the (padX, padY) offset needed to keep
// the visual control centered inside the hit wrapper.
func MinHitBounds(x, y, w, h float32) (hitX, hitY, hitW, hitH, padX, padY float32) {
	hitW, hitH = w, h
	if hitW < MinHitTargetDIP {
		padX = (MinHitTargetDIP - hitW) / 2
		hitW = MinHitTargetDIP
	}
	if hitH < MinHitTargetDIP {
		padY = (MinHitTargetDIP - hitH) / 2
		hitH = MinHitTargetDIP
	}
	hitX = x - padX
	hitY = y - padY
	return
}

// hoverLayer composites feedback over the real fill, preserving opaque buttons.
func hoverLayer(e *ui.Element, base ui.Color, fg uint32, enabled bool) {
	hoverLayerFrom(e, e, base, fg, enabled)
}

func hoverLayerFrom(target, source *ui.Element, base ui.Color, fg uint32, enabled bool) {
	if !enabled {
		return
	}
	a := 0.0
	if source.Hovered() {
		a = 0.08
	}
	if source.Pressed() {
		a = 0.12
	}
	if a == 0 {
		return
	}
	// mygo Background replaces the fill (element.go e.bg = c), so the state
	// layer must be composited over the base here: a bare alpha tint would
	// erase solid fills and leave white-on-white controls invisible while the
	// pointer rests on them (widgets.rs blends the state layer over the fill).
	target.Background(overCol(base, AlphaCol(fg, a)))
}

// overCol composites tint over base with source-over alpha, like draw::over.
func overCol(base, tint ui.Color) ui.Color {
	if base.A == 0 {
		return tint
	}
	ta, ba := float64(tint.A)/255, float64(base.A)/255
	oa := ta + ba*(1-ta)
	if oa <= 0 {
		return ui.Transparent
	}
	ch := func(tc, bc uint8) uint8 {
		return uint8(math.Round((float64(tc)*ta + float64(bc)*ba*(1-ta)) / oa))
	}
	return ui.RGBA(ch(tint.R, base.R), ch(tint.G, base.G), ch(tint.B, base.B), float32(oa))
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
func FieldOutline(c *ui.Context, x, y, w, h, radius float32, focused bool, rgb uint32) {
	border := ui.Color{}
	if focused {
		border = Col(rgb)
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(radius).Border(2, border).IgnoreInput(true)
}

// Button renders a ColorOS 17 (COUI 17) full-pill button: brand accent primary
// and clean recessed neutral secondary with zero shadows and CouiPressMotion.
func Button(c *ui.Context, p *Palette, label string, x, y, w, h float32, text, iconName string, tonal, enabled bool, onClick func()) *ui.Element {
	text = i18n.Tr(text)
	label = i18n.Tr(label)
	s := &p.Scheme
	var bgRGB, fgRGB uint32 = s.SecondaryContainer, s.OnSurface
	if enabled {
		if tonal {
			bgRGB, fgRGB = s.SecondaryContainer, s.OnSecondaryContainer
		} else {
			bgRGB, fgRGB = s.Primary, s.OnPrimary
		}
	}
	ts := textScale(c)
	fontSz := 14 * ts
	if ts > 1.01 {
		h = max(h, LineHeight(fontSz)+12)
	}
	e := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center).Gap(8).
		Radius(h / 2).Label(label).Cursor(ui.CursorPointer)
	if !enabled {
		e.Background(Col(bgRGB)).Disabled(true).Opacity(.5)
	} else if !tonal && !p.HighContrast {
		bg := s.Primary
		fgRGB = s.OnPrimary
		if e.Hovered() {
			bg = mix(bg, 0xFFFFFF, 0.10)
		}
		if e.Pressed() {
			bg = mix(bg, 0x000000, 0.10)
		}
		e.Background(Col(bg)).NoShadow()
	} else if tonal && !p.HighContrast {
		bg := uint32(0xEAECEF)
		fgRGB = s.OnSurface
		if p.Dark {
			bg = 0x262629
		}
		if e.Hovered() {
			bg = mix(bg, s.OnSurface, 0.06)
		}
		if e.Pressed() {
			bg = mix(bg, s.OnSurface, 0.10)
		}
		e.Background(Col(bg)).NoShadow()
		if p.Dark {
			e.Border(1, AlphaCol(0xFFFFFF, 0.10))
		}
	} else {
		e.Background(Col(bgRGB)).Border(1, Col(s.Outline))
		hoverLayer(&e, Col(bgRGB), fgRGB, true)
	}
	pressMotion(c, p, &e, enabled)
	if enabled && onClick != nil && e.Clicked() {
		onClick()
	}
	e.Children(func() {
		if iconName != "" {
			ui.Icon(c, Symbol(iconName)).FontSize(16 * (1 + (ts-1)*0.5)).TextColor(Col(fgRGB))
		}
		line := ui.Text(c, text).Font(textFamily(text)).FontSize(fontSz).FixedLineHeight(LineHeight(fontSz)).TextColor(Col(fgRGB)).FontWeight(500)
		if ts <= 1.01 {
			line.SingleLine()
		}
	})
	return &e
}

// IconButton renders a ColorOS 17 circular/pill icon control with zero shadows.
func IconButton(c *ui.Context, p *Palette, label string, x, y, w, h float32, iconName string, filled, enabled bool, onClick func()) *ui.Element {
	s := &p.Scheme
	var fgRGB uint32 = s.OnSurfaceVariant
	var bg ui.Color = ui.Transparent
	if filled && enabled {
		bg, fgRGB = Col(s.Primary), s.OnPrimary
	} else if !enabled {
		bg = Col(s.High)
	}
	e := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center).
		Radius(min(w, h) / 2).Background(bg).NoShadow().
		Label(label).Cursor(ui.CursorPointer)
	if !enabled {
		e.Disabled(true).Opacity(.5)
	} else if filled && !p.HighContrast {
		fill := s.Primary
		fgRGB = s.OnPrimary
		if e.Hovered() {
			fill = mix(fill, 0xFFFFFF, 0.10)
		}
		if e.Pressed() {
			fill = mix(fill, 0x000000, 0.10)
		}
		e.Background(Col(fill))
	} else {
		if !p.HighContrast && e.Hovered() {
			wash := AlphaCol(0x0F172A, 0.06)
			if p.Dark {
				wash = AlphaCol(0xFFFFFF, 0.10)
			}
			e.Background(wash)
		} else {
			hoverLayer(&e, bg, fgRGB, enabled)
		}
	}
	pressMotion(c, p, &e, enabled)
	if enabled && onClick != nil && e.Clicked() {
		onClick()
	}
	e.Children(func() {
		ui.Icon(c, Symbol(iconName)).FontSize(18).TextColor(Col(fgRGB))
	})
	return &e
}

// Chip renders a ColorOS 17 full-pill selection chip with CouiPressMotion.
func Chip(c *ui.Context, p *Palette, label string, x, y, w, h float32, text string, selected bool, onClick func()) *ui.Element {
	text = i18n.Tr(text)
	label = i18n.Tr(label)
	s := &p.Scheme
	ts := textScale(c)
	fontSz := 14 * ts
	if ts > 1.01 {
		h = max(h, LineHeight(fontSz)+10)
	}
	radius := h / 2
	bg, fg := Col(s.SecondaryContainer), Col(s.OnSurfaceVariant)
	if !p.HighContrast {
		if p.Dark {
			bg = Col(0x262629)
		} else {
			bg = Col(0xEAECEF)
		}
	}
	if selected {
		if p.HighContrast {
			bg, fg = Col(s.Container), Col(s.OnSurface)
		} else {
			bg, fg = AlphaCol(s.Primary, 0.14), Col(s.Primary)
		}
	}
	e := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Justify(ui.Center).AlignItems(ui.Center).
		Radius(radius).Background(bg).NoShadow().
		Role(ui.RoleToggleButton).Checked(selected).
		Label(label).Cursor(ui.CursorPointer)
	if p.HighContrast {
		e.Border(1, Col(s.Outline))
	} else if selected {
		e.Border(1, AlphaCol(s.Primary, 0.28))
	}
	hoverLayer(&e, bg, s.OnSurface, true)
	pressMotion(c, p, &e, true)
	if onClick != nil && e.Clicked() {
		onClick()
	}
	e.Children(func() {
		t := ui.Text(c, text).Font(textFamily(text)).FontSize(fontSz).FixedLineHeight(LineHeight(fontSz)).TextColor(fg)
		if ts <= 1.01 {
			t.SingleLine()
		}
		if selected {
			t.FontWeight(600)
		}
	})
	return &e
}

// Switch renders the ColorOS 17 CouiSwitch: 44x24px capsule track with brand
// accent on-fill, neutral off-track, and pure white circular thumb stretching
// up to 1.3x mid-travel via CouiSwitchMotion.
func Switch(c *ui.Context, p *Palette, label string, x, y float32, on bool, onClick func()) *ui.Element {
	const (
		switchW float32 = 44
		switchH float32 = 24
		knobD   float32 = 20
		pad     float32 = 2
	)
	s := &p.Scheme
	track := s.Outline
	if on {
		track = s.Primary
	} else if !p.HighContrast {
		if p.Dark {
			track = 0x3A3A3D
		} else {
			track = 0xD2D6DC
		}
	}
	keyBase := fmt.Sprintf("%.0f-%.0f-%s", x, y, label)
	hitX, hitY, hitW, hitH, padX, padY := MinHitBounds(x, y, switchW, switchH)
	e := MinHitTarget(ui.ButtonBase(c.Key("switch-" + keyBase)).Absolute().Left(hitX).Top(hitY).Width(hitW).Height(hitH).
		Radius(hitH / 2).Role(ui.RoleSwitch).Checked(on).Label(label).Cursor(ui.CursorPointer))
	if onClick != nil && e.Clicked() {
		onClick()
	}
	e.Children(func() {
		trackBox := ui.Box(c).Absolute().Left(padX).Top(padY).Width(switchW).Height(switchH).Radius(switchH / 2).IgnoreInput(true)
		bg := Col(track)
		trackBox.Background(bg)
		hoverLayerFrom(&trackBox, &e, bg, s.OnSurface, true)
		trackBox.Children(func() {
			progress, widthScale := couiSwitchSample(c, e, "coui-switch-"+keyBase, on, p.ReducedMotion)
			thumbW := min(switchW-2*pad, knobD*widthScale)
			maxTravel := switchW - 2*pad - thumbW
			knobX := pad + clamp01F(progress)*maxTravel
			thumbRGB := uint32(0xFFFFFF)
			if p.HighContrast || (on && p.Dark) {
				thumbRGB = s.OnPrimary
			}
			ui.Box(c.Key("switch-thumb-" + keyBase)).Absolute().Left(knobX).Top(pad).Width(thumbW).Height(knobD).
				Radius(knobD / 2).Background(Col(thumbRGB)).IgnoreInput(true)
		})
	})
	return &e
}

// ToggleRow is a settings row: title 14 at y+9, detail 12 below it, switch right.
func ToggleRow(c *ui.Context, p *Palette, label string, x, y, w float32, title, detail string, on bool, onClick func()) *ui.Element {
	ts := textScale(c)
	detailY := y + 32
	if ts > 1.01 {
		detailY = y + 9 + LineHeight(14*ts) + 4
	}
	Label(c, title, x, y+9, 14, p.Scheme.OnSurface, false, max(80, w-100))
	Label(c, detail, x, detailY, 12, p.Scheme.OnSurfaceVariant, false, max(80, w-100))
	return Switch(c, p, label, x+w-52, y+8, on, onClick)
}

// Slider is the 5px track with a 22px thumb (widgets::Ui::slider look). Dragging
// previews locally; releasing commits once — the shell.rs pointer-up path — so a
// slow pipe round trip never snaps the knob back mid-drag. Idle frames follow the
// committed value when it changed elsewhere (snapshot sync).
type sliderDrag struct {
	frac    float64
	prev    float64
	hadPrev bool
	commit  float64
	saw     bool
	held    bool // the pointer was down in some build since the last release
}

var sliderDrags = map[string]*sliderDrag{}

func Slider(c *ui.Context, p *Palette, label string, x, y, w, h float32, committed float64, enabled bool, onCommit func(fraction float64)) *ui.Element {
	return sliderControl(c, p, label, x, y, w, h, committed, enabled, onCommit, sliderVisual)
}

// Seekbar keeps the native captured drag and keyboard contract with Kore's thin track.
func Seekbar(c *ui.Context, p *Palette, label string, x, y, w, h float32, committed float64, enabled bool, onCommit func(float64)) *ui.Element {
	return sliderControl(c, p, label, x, y, w, h, committed, enabled, onCommit, koreSeekVisual)
}

func sliderControl(c *ui.Context, p *Palette, label string, x, y, w, h float32, committed float64, enabled bool, onCommit func(float64), visual func(*ui.Context, *Palette, float32, float32, float64, bool, bool)) *ui.Element {
	st := sliderDrags[label]
	if st == nil {
		st = &sliderDrag{frac: clamp01(committed), commit: clamp01(committed), saw: true}
		sliderDrags[label] = st
	}
	var e ui.Element
	if enabled {
		knob := accessibleSliderBase(c, &st.frac, 0, 1, x, y, w, h, label, paletteFocusRingColor(p))
		pressed := accessibleSliderSync(st, knob, committed, func(frac float64, _ sliderCommitKind) {
			if onCommit != nil {
				onCommit(frac)
			}
		})
		knob.Children(func() { visual(c, p, w, h, st.frac, true, pressed) })
		e = knob
	} else {
		box := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Label(label)
		box.Children(func() { visual(c, p, w, h, committed, false, false) })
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
