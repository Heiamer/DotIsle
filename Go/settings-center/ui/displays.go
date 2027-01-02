package ui

import (
	"strings"

	s "github.com/egoist/mygo/style"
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

func (a *App) islandDisplayPicker(x, y, w, h float32) {
	choices := displayChoices(a.State)
	selected, label := displaySelection(choices, a.islandString("Display", ""))
	singlePrimaryOnly := len(choices) == 1 && choices[0].primary
	a.popoverMenu60("island-display-picker", label, "显示器 · "+label, func(m *ui.Menu) {
		m.Item("主显示器（默认）").Checked(selected == "" || (singlePrimaryOnly && selected == choices[0].id)).OnClick(func() {
			a.pushNative("Display", "")
		})
		if singlePrimaryOnly {
			return
		}
		for _, display := range choices {
			display := display
			m.Item(display.label).Checked(selected == display.id).OnClick(func() {
				a.pushNative("Display", display.id)
			})
		}
	}).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h))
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
