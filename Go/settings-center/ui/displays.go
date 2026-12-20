package ui

import (
	"strings"

	"github.com/egoist/mygo/ui"
)

type displayChoice struct {
	id, device, label string
	primary           bool
}

func displayChoices(state map[string]any) []displayChoice {
	raw, _ := state["displays"].([]any)
	choices := make([]displayChoice, 0, len(raw))
	for _, item := range raw {
		display, ok := item.(map[string]any)
		if !ok {
			continue
		}
		id := stateString(display, "", "id")
		label := stateString(display, "", "label")
		if id != "" && label != "" {
			choices = append(choices, displayChoice{id, stateString(display, "", "device"), label, stateBool(display, "primary")})
		}
	}
	return choices
}

func displaySelection(choices []displayChoice, saved string) (id, label string) {
	if saved == "" {
		return "", "主显示器（默认）"
	}
	for _, choice := range choices {
		if strings.EqualFold(saved, choice.id) || strings.EqualFold(saved, choice.device) {
			return choice.id, choice.label
		}
	}
	return "", "已回退到主显示器"
}

func (a *App) islandDisplayPicker(c *ui.Context, x, y, w, h float32) {
	choices := displayChoices(a.State)
	selected, label := displaySelection(choices, a.islandString("Display", ""))
	t := theme60(&a.Palette)
	btn := ui.PopoverMenuButton(c, label+" ›", func(m *ui.Menu) {
		if m.Item("主显示器（默认）").Checked(selected == "").Chosen() {
			a.pushNative("Display", "")
		}
		for _, display := range choices {
			if m.Item(display.label).Checked(selected == display.id).Chosen() {
				a.pushNative("Display", display.id)
			}
		}
	}).Label("显示器 · "+label).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(10).Background(ui.Transparent).Border(0, ui.Transparent).TextColor(Col(t.secondary))
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
		btn.Border(1, Col(t.border))
	}
	if btn.Hovered() {
		btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	couiPressMotion(c, t.reducedMotion, &btn, true, true, w*h)
}

func widgetDisplayLabel(choices []displayChoice, widget map[string]any) string {
	position, _ := widget["displayPosition"].(map[string]any)
	saved := stateString(position, "", "display")
	if saved == "" {
		for _, display := range choices {
			if display.primary {
				return display.label
			}
		}
		return "主显示器"
	}
	_, label := displaySelection(choices, saved)
	return label
}
