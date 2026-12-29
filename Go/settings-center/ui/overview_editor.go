package ui

import (
	"dotisle/settings/i18n"
	"strings"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"golang.org/x/sys/windows"
)

// overviewEditor edits one overview tile without touching desktop widgets. The
// island owns the content store; this dialog only drafts it.
type overviewEditorState struct {
	kind, title, value, field, label, err string
	config                                map[string]any
	limit                                 int
	saving                                bool
}

var weatherCities = []string{tr(i18n.KeyWidgetCityBeijing), tr(i18n.KeyUiOverviewEditor99f1e469), tr(i18n.KeyUiOverviewEditorD03d2f65), tr(i18n.KeyUiOverviewEditorCaddfb9b), tr(i18n.KeyWidgetCityHangzhou), tr(i18n.KeyUiOverviewEditor1cfe67ed)}
var worldCities = []string{tr(i18n.KeyWidgetCityBeijing), tr(i18n.KeyWidgetCityTokyo), tr(i18n.KeyWidgetCityLondon), tr(i18n.KeyWidgetCityNewYork), tr(i18n.KeyWidgetCitySydney), "UTC"}

// overviewTileConfig returns the saved tile config, or the legacy desktop widget
// config so an existing user starts from what the card already displays.
func (a *App) overviewTileConfig(kind string) map[string]any {
	if items, ok := a.State["overviewWidgets"].([]any); ok {
		for _, raw := range items {
			item, ok := raw.(map[string]any)
			if !ok || stateString(item, "", "kind") != kind {
				continue
			}
			config, _ := item["config"].(map[string]any)
			return config
		}
	}
	if items, ok := a.State["desktopWidgets"].([]any); ok {
		for _, raw := range items {
			item, ok := raw.(map[string]any)
			if !ok || stateString(item, "", "kind") != kind {
				continue
			}
			config, _ := item["config"].(map[string]any)
			return config
		}
	}
	return nil
}

func (a *App) openOverviewEditor(kind string) {
	if !a.extensionEnabled(PageWidgets) || !overviewConfigurable(kind) || a.overviewEditor != nil {
		return
	}
	e := &overviewEditorState{kind: kind, config: map[string]any{}}
	if config := a.overviewTileConfig(kind); config != nil {
		for key, value := range config {
			e.config[key] = value
		}
	}
	e.title = stateString(e.config, "", "title")
	switch kind {
	case "note":
		e.field, e.label, e.limit = "text", tr(i18n.KeyUiOverviewEditor3976abf1), 500
	case "anniversary":
		e.field, e.label, e.limit = "date", tr(i18n.KeyUiOverviewEditor1e846a2f), 10
	case "schedule":
		e.field, e.label, e.limit = "deadline", tr(i18n.KeyUiOverviewEditor3850f233), 16
	case "weather":
		e.field, e.label, e.limit = "city", tr(i18n.KeyUiOverviewEditor7c3a007a), 100
	case "worldClock":
		e.field, e.label, e.limit = "city", tr(i18n.KeyUiOverviewEditorDe0497af), 20
	case "storage":
		e.field, e.label, e.limit = "drive", tr(i18n.KeyUiOverviewEditor37311587), 3
	case "launcher":
		e.field, e.label, e.limit = "target", tr(i18n.KeyUiOverviewEditorCe4ca030), 2048
	}
	e.value = stateString(e.config, "", e.field)
	a.overviewEditor = e
}

func (a *App) saveOverviewEditor(e *overviewEditorState) {
	if a.Win == nil || e.saving {
		return
	}
	e.saving = true
	config := map[string]any{}
	for key, value := range e.config {
		config[key] = value
	}
	config["title"] = e.title
	if e.field != "" {
		config[e.field] = e.value
	}
	a.startAsync(func() {
		reply, err := island.Request("overviewWidgetSet", map[string]any{"kind": e.kind, "config": config})
		a.applyAsync(func() {
			if a.overviewEditor != e {
				return
			}
			e.saving = false
			if err != nil {
				e.err = err.Error()
			} else if reply["success"] != true {
				e.err = stateString(reply, tr(i18n.KeyWidgetEditSaveFailed), "message")
			} else {
				a.overviewEditor = nil
			}
		})
	}, func(any) {
		if a.overviewEditor != e {
			return
		}
		e.saving = false
		e.err = tr(i18n.KeyUiOverviewEditorA22f9b43)
	})
}

// pickLauncherTarget fills the shortcut tile from the native file dialog.
func (a *App) pickLauncherTarget(e *overviewEditorState) {
	if a.Win == nil {
		return
	}
	path := openFileDialog(a.Win.NativeHandle(), tr(i18n.KeyUiOverviewEditorB2776717), tr(i18n.KeyUiOverviewEditor2ca9613f), "")
	if path != "" {
		e.value = path
	}
}

func availableDrives() []string {
	mask, err := windows.GetLogicalDrives()
	if err != nil {
		return nil
	}
	out := []string{}
	for i := 0; i < 26; i++ {
		if mask&(1<<uint(i)) != 0 {
			out = append(out, string(rune('A'+i))+":")
		}
	}
	return out
}

func (a *App) overviewEditorView() {
	e, p := a.overviewEditor, &a.Palette
	s := &p.Scheme
	chips := []string(nil)
	switch e.kind {
	case "weather":
		chips = weatherCities
	case "worldClock":
		chips = worldCities
	case "storage":
		chips = availableDrives()
	}
	height := float32(416)
	if len(chips) > 0 || e.kind == "launcher" {
		height = 460
	}
	open := true
	dismiss := func() {
		if !e.saving {
			a.overviewEditor = nil
			a.requestRebuild()
		}
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .4)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(560)).Style(style.Height(height))
		overlayStyle(&panel, p)
		panel.Children(func() {
			Label(tr(i18n.KeyCommonActionSettings)+kindLabel(e.kind)+tr(i18n.KeyUiOverviewEditor7359f06c), 28, 24, 20, s.OnSurface, true, 480)
			a.dialogField(p, 28, 78, 504, tr(i18n.KeyUiOverviewEditorEc85a654), &e.title, 60)
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if e.field == "text" {
				field := ui.Box().Style(style.Position(style.Absolute), style.Left(28), style.Top(158), style.Width(504), style.Height(122))
				surfaceStyle(&field, p, s.Container, FieldRadius)
				Label(e.label, 42, 166, 12, s.OnSurfaceVariant, true, 476)
				valSig := ui.NewSignal(e.value)
				ui.Effect(func() {
					e.value = valSig.Get()
				})
				ui.TextAreaBase(valSig).MaxLength(e.limit).Style(style.Position(style.Absolute), style.Left(42), style.Top(190), style.Width(476), style.Height(78), style.Font(UIFont), style.FontSize(14), style.TextColor(Col(s.OnSurface)))
			} else if e.field != "" {
				a.dialogField(p, 28, 158, 504, e.label, &e.value, e.limit)
			}
			if len(chips) > 0 {
				cw := (504 - float32(len(chips)-1)*8) / float32(len(chips))
				for i, chip := range chips {
					value := chip
					Chip(p, tr(i18n.KeyUiOverviewEditor70b20820)+chip, 28+float32(i)*(cw+8), 234, cw, 36, chip, strings.EqualFold(e.value, chip), func() { e.value = value })
				}
			}
			if e.kind == "launcher" {
				Button(p, tr(i18n.KeyUiOverviewEditorC92d743f), 28, 234, 160, 36, tr(i18n.KeyUiOverviewEditor77c8c154), "folder_open", true, true, func() { a.pickLauncherTarget(e) })
			}
			if e.err != "" {
				Label(e.err, 28, height-82, 12, s.Error, false, 504)
			}
			Button(p, tr(i18n.KeyUiOverviewEditor25692788), 316, height-56, 96, 40, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, !e.saving, dismiss)
			Button(p, tr(i18n.KeyUiOverviewEditor04c6b83b), 424, height-56, 108, 40, tr(i18n.KeyUiCalendarSyncFadf24db), "", false, !e.saving && a.Connected, func() { a.saveOverviewEditor(e) })
		})
	})
	if !open && !e.saving {
		a.overviewEditor = nil
	}
}
