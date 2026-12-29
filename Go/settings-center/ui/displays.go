package ui

import (
	"dotisle/settings/i18n"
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
		return "", tr(i18n.KeyUiDisplays8f65208d)
	}
	for _, choice := range choices {
		if strings.EqualFold(saved, choice.id) || strings.EqualFold(saved, choice.device) {
			return choice.id, choice.label
		}
	}
	return "", tr(i18n.KeyUiDisplays58427177)
}

func (a *App) islandDisplayPicker(x, y, w, h float32) {
	choices := displayChoices(a.State)
	selected, label := displaySelection(choices, a.islandString("Display", ""))
	ui.PopoverMenuButton(label, func(m *ui.Menu) {
		m.Item(tr(i18n.KeyUiDisplays8f65208d)).Checked(selected == "").OnClick(func() {
			a.pushNative("Display", "")
		})
		for _, display := range choices {
			m.Item(display.label).Checked(selected == display.id).OnClick(func() {
				a.pushNative("Display", display.id)
			})
		}
	}).Label(tr(i18n.KeyUiDisplaysD6b89350)+label).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h))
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
		return tr(i18n.KeyUiDisplays0a97c69e)
	}
	_, label := displaySelection(choices, saved)
	return label
}
