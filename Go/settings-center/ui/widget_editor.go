package ui

import (
	"dotisle/settings/i18n"
	"math"
	"strconv"
	"strings"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type widgetEditorState struct {
	id, kind, title, value, field, label, err string
	config                                    map[string]any
	limit                                     int
	saving                                    bool
	appFolder                                 appFolderEditor
	opacity, scale                            string
	minimum, maximum, initial                 int
}

func (a *App) openWidgetEditor(id string) {
	if !a.extensionEnabled(PageWidgets) {
		return
	}
	items, _ := a.State["desktopWidgets"].([]any)
	for _, raw := range items {
		item, ok := raw.(map[string]any)
		if !ok || stateString(item, "", "id") != id {
			continue
		}
		e := &widgetEditorState{id: id, kind: stateString(item, "", "kind"), config: map[string]any{}}
		if config, ok := item["config"].(map[string]any); ok {
			for key, value := range config {
				e.config[key] = value
			}
		}
		opacity, ok := stateFloat(item, "opacity")
		if _, scaled := item["scale"]; !ok || (!scaled && math.Abs(opacity-0.88) < 0.001) {
			opacity = 1
		}
		scale, ok := stateFloat(item, "scale")
		if !ok {
			scale = 1.25
		}
		e.opacity = strconv.Itoa(int(math.Round(opacity * 100)))
		e.scale = strconv.Itoa(int(math.Round(scale * 100)))
		e.title = stateString(e.config, "", "title")
		switch e.kind {
		case "note":
			e.field, e.label, e.limit = "text", tr(i18n.KeyUiOverviewEditor3976abf1), 500
		case "anniversary", "countdown":
			e.field, e.label, e.limit = "date", tr(i18n.KeyUiOverviewEditor1e846a2f), 10
		case "schedule":
			e.field, e.label, e.limit = "deadline", tr(i18n.KeyUiOverviewEditor3850f233), 16
		case "pomodoro", "focus":
			e.field, e.label, e.limit = "minutes", tr(i18n.KeyUiWidgetEditorF7f8bd75), 3
			e.minimum, e.maximum, e.initial = 1, 240, 25
		case "waterGoal", "hydration":
			e.field, e.label, e.limit = "goalMl", tr(i18n.KeyUiWidgetEditor2121d7dc), 5
			e.minimum, e.maximum, e.initial = 1, 20000, 2000
			plugins, _ := a.State["reminderPlugins"].(map[string]any)
			water, _ := plugins["hydration"].(map[string]any)
			if goal, ok := stateFloat(water, "dailyGoalMl"); ok {
				e.initial = int(goal)
			}
		case "habitTracker":
			e.field, e.label, e.limit = "goal", tr(i18n.KeyUiWidgetEditor122d7b38), 3
			e.minimum, e.maximum, e.initial = 1, 999, 1
		case "screenTime", "focusStats", "activityRings":
			e.field, e.label, e.limit = "minutes", tr(i18n.KeyUiWidgetEditorD58c0dc5), 4
			e.minimum, e.maximum, e.initial = 1, 1440, 60
		case "weather", "weatherForecast", "daylight":
			e.field, e.label, e.limit = "city", tr(i18n.KeyUiOverviewEditor7c3a007a), 100
		case "squareClock":
			e.field, e.label, e.limit = "faceStyle", tr(i18n.KeyUiWidgetEditorDb64bff7), 20
		case "quickToggle":
			e.field, e.label, e.limit = "toggleKind", tr(i18n.KeyUiWidgetEditor84f5bc11), 20
		case "worldClock":
			e.field, e.label, e.limit = "city", tr(i18n.KeyUiOverviewEditorDe0497af), 20
		case "storage":
			e.field, e.label, e.limit = "drive", tr(i18n.KeyUiOverviewEditor37311587), 3
		case "launcher":
			e.field, e.label, e.limit = "target", tr(i18n.KeyUiOverviewEditorCe4ca030), 2048
		case "photoFrame", "dropzone":
			e.field, e.label, e.limit = "folder", tr(i18n.KeyUiWidgetEditorFca6dd7e), 512
		case "quote":
			e.field, e.label, e.limit = "text", tr(i18n.KeyUiWidgetEditorFc25dc88), 200
		case "appFolder":
			e.field, e.label, e.limit = "caption", tr(i18n.KeyUiWidgetEditorBb730914), 2
			e.appFolder.items = strings.Join(appFolderConfigItems(e.config), "\n")
		}
		e.value = stateString(e.config, "", e.field)
		if e.maximum > 0 {
			e.value = strconv.Itoa(e.initial)
			if n, ok := stateFloat(e.config, e.field); ok {
				e.value = strconv.Itoa(int(n))
			}
		}
		a.widgetEditor = e
		return
	}
	a.pushToast(tr(i18n.KeyUiWidgetEditor79e21ce1))
}

func (a *App) saveWidgetEditor(e *widgetEditorState) {
	if a.Win == nil || e.saving {
		return
	}
	opacity, errOpacity := strconv.Atoi(strings.TrimSpace(e.opacity))
	scale, errScale := strconv.Atoi(strings.TrimSpace(e.scale))
	if errOpacity != nil || opacity < 5 || opacity > 100 || errScale != nil || scale < 75 || scale > 200 {
		e.err = tr(i18n.KeyUiWidgetEditor595b6fd2)
		return
	}
	var value any = strings.TrimSpace(e.value)
	if e.maximum > 0 {
		n, err := strconv.Atoi(value.(string))
		if err != nil || n < e.minimum || n > e.maximum {
			e.err = tr(i18n.KeyUiWidgetEditor9f2d0dd3)
			return
		}
		value = n
	} else if value != "" {
		text := value.(string)
		switch e.field {
		case "drive":
			drive := strings.ToUpper(strings.TrimRight(text, ":/\\"))
			if len(drive) != 1 || drive[0] < 'A' || drive[0] > 'Z' {
				e.err = tr(i18n.KeyWidgetEditDriveErr)
				return
			}
			value = drive + ":"
		case "date", "deadline":
			layout := "2006-01-02"
			if e.field == "deadline" {
				layout += " 15:04"
			}
			if _, err := time.ParseInLocation(layout, text, time.Local); err != nil {
				e.err = tr(i18n.KeyUiWidgetEditorF7ff76e0)
				return
			}
		}
	}
	var appItems []string
	if e.kind == "appFolder" {
		var err string
		appItems, err = parseAppFolderEditorItems(e.appFolder.items)
		if err != "" {
			e.err = err
			return
		}
	}
	e.saving = true
	config := map[string]any{}
	for key, value := range e.config {
		config[key] = value
	}
	config["title"] = e.title
	if e.field != "" {
		config[e.field] = value
	}
	if e.kind == "appFolder" {
		config["items"] = appItems
	}
	a.startAsync(func() {
		reply, err := island.Request("widgetUpdate", map[string]any{"id": e.id, "config": config, "opacity": float64(opacity) / 100, "scale": float64(scale) / 100})
		a.applyAsync(func() {
			if a.widgetEditor != e {
				return
			}
			e.saving = false
			if err != nil {
				e.err = err.Error()
			} else if reply["success"] != true {
				e.err = stateString(reply, tr(i18n.KeyWidgetEditSaveFailed), "message")
			} else {
				a.widgetEditor = nil
			}
		})
	}, func(any) {
		if a.widgetEditor != e {
			return
		}
		e.saving = false
		e.err = tr(i18n.KeyUiWidgetEditorFfd6a1bc)
	})
}

func (a *App) widgetEditorView() {
	e, p := a.widgetEditor, &a.Palette
	s := &p.Scheme
	open := true
	dismiss := func() {
		if !e.saving {
			a.widgetEditor = nil
			a.requestRebuild()
		}
	}
	const configTop float32 = 158
	height, errorTop := float32(416), float32(298)
	if e.kind == "appFolder" {
		height, errorTop = 540, 440
	}
	height += 78
	errorTop += 78
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .4)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(560)).Style(style.Height(height))
		if e.kind == "appFolder" {
			setupDialogStyle(&panel, p)
		} else {
			overlayStyle(&panel, p)
		}
		panel.Children(func() {
			Label(tr(i18n.KeyIslandAiEdit)+widgetKindLabel(e.kind), 28, 24, 20, s.OnSurface, true, 480)
			a.dialogField(p, 28, 78, 504, tr(i18n.KeyUiWidgetEditor748d7dc7), &e.title, 60)
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if e.field == "text" {
				field := ui.Box().Style(style.Position(style.Absolute), style.Left(28), style.Top(158), style.Width(504), style.Height(122))
				surfaceStyle(&field, p, s.Container, FieldRadius)
				Label(e.label, 42, 166, 12, s.OnSurfaceVariant, true, 476)
				valSig := ui.NewSignal(e.value)
				ui.Effect(func() { e.value = valSig.Get() })
				ui.TextAreaBase(valSig).MaxLength(e.limit).Style(style.Position(style.Absolute), style.Left(42), style.Top(190), style.Width(476), style.Height(78), style.Font(UIFont), style.FontSize(14), style.TextColor(Col(s.OnSurface)))
			} else if e.field != "" {
				a.dialogField(p, 28, configTop, 504, e.label, &e.value, e.limit)
			}
			if e.kind == "appFolder" {
				a.appFolderEditorFields(p, e, configTop+dialogFieldHeight+14)
			}
			a.dialogField(p, 28, errorTop-76, 244, tr(i18n.KeyUiWidgetEditor15b4a91b), &e.opacity, 3)
			a.dialogField(p, 288, errorTop-76, 244, tr(i18n.KeyUiWidgetEditorD7c658ea), &e.scale, 3)
			if e.err != "" {
				Label(e.err, 28, errorTop, 12, s.Error, false, 504)
			}
			Button(p, tr(i18n.KeyUiWidgetEditorB43783a0), 316, height-68, 96, 40, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, !e.saving, dismiss)
			Button(p, tr(i18n.KeyUiWidgetEditor4d21d439), 424, height-68, 108, 40, tr(i18n.KeyUiCalendarSyncFadf24db), "", false, !e.saving && a.Connected, func() { a.saveWidgetEditor(e) })
		})
	})
	if !open && !e.saving {
		a.widgetEditor = nil
	}
}
