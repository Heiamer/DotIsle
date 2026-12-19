package ui

import (
	"fmt"
	"math"

	"github.com/egoist/mygo/ui"
)

// sliderCommitKind identifies whether a slider commit came from a captured
// pointer release or from a focused keyboard step.
type sliderCommitKind uint8

const (
	sliderCommitNone sliderCommitKind = iota
	sliderCommitRelease
	sliderCommitKeyboard
)

// paletteFocusRingColor returns a high-contrast, theme-aware focus ring color
// for Palette-backed controls in light, dark, dynamic, and high-contrast modes.
func paletteFocusRingColor(p *Palette) ui.Color {
	if p == nil {
		return Col(0x007AFF)
	}
	if p.HighContrast {
		return Col(p.Scheme.OnSurface)
	}
	if p.Scheme.Primary != 0 {
		return Col(p.Scheme.Primary)
	}
	return Col(p.Scheme.OnSurface)
}

// tokens60FocusRingColor returns a high-contrast focus ring color for tokens60
// surfaces in both light and dark themes.
func tokens60FocusRingColor(t *tokens60) ui.Color {
	if t == nil {
		return Col(0x007AFF)
	}
	if t.blue != 0 {
		return Col(t.blue)
	}
	return Col(t.text)
}

// applyFocusRing enables MyGo's keyboard focus ring with a theme-aware color
// and offset so interactive controls always show a visible focus indicator.
func applyFocusRing(e *ui.Element, color ui.Color, offset float32) {
	if e == nil {
		return
	}
	e.FocusRing(true).FocusRingColor(color).FocusRingOffset(offset)
}

// applyRecessedInputFocusRing suppresses the inner borderless input's native
// ring and renders a high-contrast focus ring on the outer styled shell so
// recessed inputs never clip their focus border.
func applyRecessedInputFocusRing(shell, input *ui.Element, color ui.Color, errorBorder bool) {
	if input != nil {
		input.FocusRing(false)
	}
	if shell == nil || input == nil || !input.Focused() {
		return
	}
	if !errorBorder {
		shell.Border(2, color)
	}
	halo := color
	halo.A = 82
	shell.Shadow(0, 0, 0, 2, halo)
}

// accessibleSliderBase constructs a SliderBase with a consistent rounded focus
// indicator matching the active theme.
func accessibleSliderBase(c *ui.Context, slot *float64, lo, hi float64, x, y, w, h float32, label string, ringColor ui.Color) ui.Element {
	knob := ui.SliderBase(c, slot, lo, hi).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(h / 2).Label(label)
	applyFocusRing(&knob, ringColor, 2)
	return knob
}

// accessibleSliderSync unifies captured pointer-release and focused keyboard
// commit semantics for normalized [0, 1] sliders. Keyboard commits stay gated
// on knob.Focused() so background state refreshes never trigger onCommit.
func accessibleSliderSync(st *sliderDrag, knob ui.Element, committedFrac float64, onCommit func(frac float64, kind sliderCommitKind)) bool {
	committed := clamp01(committedFrac)
	btn, down := knob.PressedButton()
	pressed := down && btn == 0
	frac := st.frac
	prev, hadPrev := st.prev, st.hadPrev
	if pressed {
		st.held = true
		st.commit = committed
		st.saw = true
	} else if st.held {
		st.held = false
		finalFrac := clamp01(st.frac)
		if onCommit != nil {
			onCommit(finalFrac, sliderCommitRelease)
		}
		st.commit = finalFrac
		st.saw = true
	} else if hadPrev && frac != prev && knob.Focused() {
		finalFrac := clamp01(frac)
		if onCommit != nil {
			onCommit(finalFrac, sliderCommitKeyboard)
		}
		st.saw = true
	} else {
		if !st.saw || st.commit != committed {
			st.commit = committed
			st.saw = true
			if !hadPrev || frac == prev {
				st.frac = committed
			}
		} else if !knob.Focused() && st.frac != committed {
			st.frac = committed
		}
	}
	st.prev = st.frac
	st.hadPrev = true
	return pressed
}

// handleVerticalReorderKeys binds Up and Down arrow keys on a focused reorder
// handle to move an item one position without pointer dragging.
func handleVerticalReorderKeys(ev ui.InputEvent, index, count int, move func(from, to int)) bool {
	if ev.Kind != ui.InputKeyDown || ev.Mods != 0 || move == nil {
		return false
	}
	switch ev.Key {
	case ui.KeyUp:
		if index > 0 {
			move(index, index-1)
			return true
		}
	case ui.KeyDown:
		if index < count-1 {
			move(index, index+1)
			return true
		}
	}
	return false
}

// reorderActionButtons60 renders compact single-click Move Up and Move Down
// buttons for tokens60 reorderable rows.
func reorderActionButtons60(c *ui.Context, t *tokens60, keyPrefix, itemName string, x, y float32, index, count int, move func(from, to int)) {
	ringColor := tokens60FocusRingColor(t)
	specs := []struct {
		suffix   string
		glyph    string
		label    string
		disabled bool
		target   int
		offsetX  float32
	}{
		{"up", "↑", "上移" + itemName, index <= 0, index - 1, 0},
		{"down", "↓", "下移" + itemName, index >= count-1, index + 1, 30},
	}
	for _, spec := range specs {
		spec := spec
		btn := ui.ButtonBase(c.Key(keyPrefix + "-" + spec.suffix)).
			Absolute().Left(x + spec.offsetX).Top(y).Width(26).Height(26).Radius(6).
			Label(spec.label).Disabled(spec.disabled)
		applyFocusRing(&btn, ringColor, 2)
		if !spec.disabled {
			btn.Cursor(ui.CursorPointer)
			if btn.Hovered() {
				btn.Background(Col(t.rowActive))
			} else {
				btn.Background(Col(t.inset))
			}
			if btn.Clicked() && move != nil {
				move(index, spec.target)
			}
		} else {
			btn.Background(AlphaCol(t.inset, 0.5))
		}
		fg := t.text
		if spec.disabled {
			fg = t.muted
		}
		btn.Children(func() {
			CenteredText(c, spec.glyph, 0, 0, 26, 26, 12, fg, true)
		})
	}
}

func round2(v float64) float64 {
	return math.Round(v*100) / 100
}

// handlePointNudgeKeys moves a normalized [0, 1] x [0, 1] control point with
// arrow keys (0.05 default, 0.01 with Shift).
func handlePointNudgeKeys(ev ui.InputEvent, x, y float64, onChange func(nx, ny float64)) bool {
	if ev.Kind != ui.InputKeyDown || (ev.Mods != 0 && ev.Mods != ui.Shift) || onChange == nil {
		return false
	}
	step := 0.05
	if ev.Mods == ui.Shift {
		step = 0.01
	}
	nx, ny := x, y
	switch ev.Key {
	case ui.KeyLeft:
		nx = clamp01(round2(x - step))
	case ui.KeyRight:
		nx = clamp01(round2(x + step))
	case ui.KeyUp:
		ny = clamp01(round2(y + step))
	case ui.KeyDown:
		ny = clamp01(round2(y - step))
	default:
		return false
	}
	if nx != x || ny != y {
		onChange(nx, ny)
	}
	return true
}

// compactAxisStepper renders a compact single-click stepper (- / value / +)
// for adjusting a normalized [0, 1] coordinate in 0.05 increments.
func compactAxisStepper(c *ui.Context, p *Palette, keyPrefix, axisLabel string, x, y, w float32, value float64, onChange func(float64)) {
	s := &p.Scheme
	ringColor := paletteFocusRingColor(p)
	const btnW, btnH float32 = 24, 24
	const step = 0.05
	Label(c, axisLabel, x, y+4, 11, s.OnSurfaceVariant, true, 36)
	decX := x + 38
	valX := decX + btnW + 4
	valW := max(float32(34), w-38-btnW*2-8)
	incX := valX + valW + 4

	decDisabled := value <= 0.0001
	dec := ui.ButtonBase(c).Key(keyPrefix+"-dec").Absolute().Left(decX).Top(y).Width(btnW).Height(btnH).
		Radius(6).Background(Col(s.High)).Border(1, AlphaCol(s.OnSurface, 0.08)).
		Label("减小" + axisLabel).Disabled(decDisabled)
	applyFocusRing(&dec, ringColor, 2)
	if !decDisabled {
		dec.Cursor(ui.CursorPointer)
		hoverLayer(&dec, Col(s.High), s.OnSurface, true)
		if dec.Clicked() && onChange != nil {
			onChange(clamp01(round2(value - step)))
		}
	}
	dec.Children(func() { CenteredText(c, "−", 0, 0, btnW, btnH, 13, s.OnSurface, true) })

	CenteredText(c, fmt.Sprintf("%.2f", value), valX, y, valW, btnH, 11, s.OnSurface, false)

	incDisabled := value >= 0.9999
	inc := ui.ButtonBase(c).Key(keyPrefix+"-inc").Absolute().Left(incX).Top(y).Width(btnW).Height(btnH).
		Radius(6).Background(Col(s.High)).Border(1, AlphaCol(s.OnSurface, 0.08)).
		Label("增大" + axisLabel).Disabled(incDisabled)
	applyFocusRing(&inc, ringColor, 2)
	if !incDisabled {
		inc.Cursor(ui.CursorPointer)
		hoverLayer(&inc, Col(s.High), s.OnSurface, true)
		if inc.Clicked() && onChange != nil {
			onChange(clamp01(round2(value + step)))
		}
	}
	inc.Children(func() { CenteredText(c, "+", 0, 0, btnW, btnH, 13, s.OnSurface, true) })
}

// listKeyStep computes the next highlighted index for keyboard list navigation.
func listKeyStep(key ui.Key, mods ui.Modifiers, active, count, pageStep int) (next int, moved bool, activate bool) {
	if mods != 0 || count <= 0 {
		return active, false, false
	}
	if active < 0 {
		active = 0
	}
	if active >= count {
		active = count - 1
	}
	if pageStep < 1 {
		pageStep = 1
	}
	switch key {
	case ui.KeyDown:
		return min(count-1, active+1), true, false
	case ui.KeyUp:
		return max(0, active-1), true, false
	case ui.KeyPageDown:
		return min(count-1, active+pageStep), true, false
	case ui.KeyPageUp:
		return max(0, active-pageStep), true, false
	case ui.KeyEnter:
		return active, false, true
	default:
		return active, false, false
	}
}

// ensureListRowVisible adjusts scroll.Y so the given row index is visible inside
// a viewport of height viewportH.
func ensureListRowVisible(scroll *ui.ScrollState, index int, rowH, viewportH float32) {
	if scroll == nil || index < 0 || rowH <= 0 || viewportH <= 0 {
		return
	}
	rowTop := float32(index) * rowH
	rowBottom := rowTop + rowH
	if rowTop < scroll.Y {
		scroll.Y = rowTop
	} else if rowBottom > scroll.Y+viewportH {
		scroll.Y = rowBottom - viewportH
	}
	if scroll.Y < 0 {
		scroll.Y = 0
	}
}
