package ui

import (
	"dotisle/settings/i18n"
	"maps"
	"strings"
	"time"
	"unicode/utf8"

	"dotisle/settings/island"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type cityPromptState struct {
	text, sent, error, location string
	saving, locating            bool
}

// SetCenterVisible 切换控制中心窗口可见性；恢复可见时若隐藏期积累了脏标记，则统一触发一次重建与重绘。
func (a *App) SetCenterVisible(visible bool) {
	if a == nil {
		return
	}
	a.centerVisible = visible
	a.mailPollGate.SetVisible(visible)
	if visible && a.dirtyWhileHidden {
		a.dirtyWhileHidden = false
		a.Refresh()
	}
}

// Background widget startup must not ask for input until the center is shown.
func (a *App) BeginCenterVisit() {
	a.centerVisible = true
	a.dirtyWhileHidden = false
	a.mailPollGate.SetVisible(true)
	if a.tutorialRequired {
		a.forceGestureTutorial()
	}
	a.cityPromptAsked = false
	if a.cityPrompt == nil || !a.cityPrompt.saving {
		a.cityPrompt = nil
	}
	a.Refresh()
}

func (a *App) EndCenterVisit() {
	a.centerVisible = false
	a.mailPollGate.SetVisible(false)
	a.nativeIslandPreview60.reset()
	a.musicStage.native.reset()
	a.musicStage.start = time.Time{}
	a.closeMailDialog()
	a.cancelWechatWarning()
	a.cancelGestureTutorial()
	a.signaturePending = false
	a.signatureStart = time.Time{}
	a.cancelOverviewGesture()
	if e := a.musicEditor; e != nil {
		e.Preview = nil
		e.PreviewKey = layoutPreviewKey{}
	}
}

func (a *App) configuredWeatherCity() string {
	if city := strings.TrimSpace(stateString(a.settings(), "", "WeatherCity")); city != "" {
		return city
	}
	if city := stateString(a.State, "", "weatherCity"); city != "" {
		return city
	}
	for _, key := range []string{"overviewWidgets", "desktopWidgets"} {
		items, _ := a.State[key].([]any)
		for _, item := range items {
			widget, _ := item.(map[string]any)
			if stateString(widget, "", "kind") != "weather" {
				continue
			}
			config, _ := widget["config"].(map[string]any)
			if city := strings.TrimSpace(stateString(config, "", "city")); city != "" {
				return city
			}
		}
	}
	return ""
}

func (a *App) maybePromptCity() {
	if a.Shell60 && (a.Page != PageIsland60 && a.Page != PageHome && a.Page != PageOverview60 || a.layoutEdit60) {
		return
	}
	if !a.EnableCityPrompt || !a.centerVisible || !a.Connected || a.cityPromptAsked || a.cityPrompt != nil || a.mailOpen {
		return
	}
	if _, ready := a.State["settings"].(map[string]any); !ready {
		return
	}
	if a.configuredWeatherCity() != "" || a.signaturePending || !a.signatureStart.IsZero() {
		return
	}
	if a.picker != nil || a.showRuleDialog || a.showQuickReminder || a.widgetEditor != nil || a.overviewEditor != nil || a.todoDialog || a.fontPicker != nil || a.gestureTutorial != nil || a.paletteOpen || a.navigationOpen || a.overview.manage {
		return
	}
	a.cityPromptAsked = true
	a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
}

func (a *App) applyCitySaveReply(draft *cityPromptState, reply map[string]any, err error) {
	if a.cityPrompt != draft {
		return
	}
	draft.saving = false
	if err != nil {
		draft.error = tr(i18n.KeyUiCalendarSyncB1216300) + err.Error()
		a.Refresh()
		return
	}
	if reply["success"] != true {
		draft.error = stateString(reply, tr(i18n.KeyUiWeatherCity68585590), "message")
		a.Refresh()
		return
	}
	// Update the visible snapshot only after the backend confirms persistence.
	// Copy-on-write both the snapshot map and nested settings map so any other
	// consumer holding a previous snapshot reference never observes a mutation.
	nextState := maps.Clone(a.State)
	if nextState == nil {
		nextState = map[string]any{}
	}
	existingSettings, _ := nextState["settings"].(map[string]any)
	nextSettings := maps.Clone(existingSettings)
	if nextSettings == nil {
		nextSettings = map[string]any{}
	}
	nextSettings["WeatherCity"] = draft.sent
	nextState["settings"] = nextSettings
	a.State = nextState
	a.cityPrompt = nil
	a.pushToast(tr(i18n.KeyUiWeatherCity5c7c9f86))
}

func (a *App) saveCityPrompt() {
	draft := a.cityPrompt
	if draft == nil || draft.saving {
		return
	}
	city := strings.TrimSpace(draft.text)
	if city == "" {
		draft.error = tr(i18n.KeyUiWeatherCityD0f70f0f)
		return
	}
	if utf8.RuneCountInString(city) > 64 {
		draft.error = tr(i18n.KeyUiWeatherCityEa15702a)
		return
	}
	if a.Win == nil || !a.Connected {
		draft.error = tr(i18n.KeyUiWeatherCity47b8b637)
		return
	}
	draft.saving, draft.sent, draft.error = true, city, ""
	a.startAsync(func() {
		reply, err := island.Request("update", map[string]any{"key": "WeatherCity", "value": city})
		a.applyAsync(func() { a.applyCitySaveReply(draft, reply, err) })
	}, func(any) {
		draft.saving = false
		draft.error = tr(i18n.KeyUiWeatherCityB049260d)
	})
}

func (a *App) cityPromptView() {
	c := ui.Current()
	draft := a.cityPrompt
	t := theme60(&a.Palette)
	open := true
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	w, _ := _sz.Width, _sz.Height
	dw, dh := min(float32(460), w-32), float32(334)
	if draft.location != "" {
		dh += 20
	}
	if draft.error != "" {
		dh += 20
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, func() {
		if !draft.saving {
			a.cityPrompt = nil
		}
		a.requestRebuild()
	}, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(s.Background(AlphaCol(0, .32)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(s.Width(dw)).Style(s.Height(dh))
		modalSurface60(&panel, &t)
		panel.Children(func() {
			heading60(tr(i18n.KeyUiWeatherCityB1e6abeb), 24, 23, 17, t.text, dw-96)
			label60(tr(i18n.KeyUiWeatherCityA8133470), 24, 49, 13, t.secondary, 400, dw-48)
			// TODO(mygo 1.0): .Left(dw - 52) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			close := ui.ButtonBase().Key("city-dismiss").Style(s.Position(s.Absolute), s.Left(dw-52), s.Top(16), s.Width(28), s.Height(28), s.Radius(8), s.Background(Col(t.inset))).Label(tr(i18n.KeyUiWeatherCityFb9cb2d5)).Disabled(draft.saving)
			if !draft.saving {
				close.Style(s.Hover(s.Background(Col(t.control))))
			}
			close.OnClick(func() {
				if !draft.saving {
					open = false
					a.cityPrompt = nil
					a.requestRebuild()
				}
			})
			close.Children(func() { icon60("close", 7, 7, 14, t.secondary).IgnoreInput(true) })

			label60(tr(i18n.KeyUiWeatherCity590157b8), 24, 83, 12, t.text, 500, dw-48)
			const inputTop, inputH, locationTop = 104, 40, 172
			// TODO(mygo 1.0): .Width(dw - 48) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Border(Col(t.border)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(24), s.Top(inputTop), s.Width(dw-48), s.Height(inputH), s.Radius(8), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(Col(t.border))).IgnoreInput(true)
			textSig := ui.NewSignal(draft.text)
			ui.Effect(func() { draft.text = textSig.Get() })
			input := ui.TextInputBase(textSig).
				Placeholder(tr(i18n.KeyUiWeatherCity8e6f78c9)).
				MaxLength(64).Style(s.Position(s.Absolute), s.Left(35), s.Top(inputTop+9), s.Width(dw-70), s.Height(22), s.FixedLineHeight(22), s.Font(textFamily60(tr(i18n.KeyUiWeatherCity590157b8))), s.FontSize(14), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label(tr(i18n.KeyUiWeatherCityA8978a65)).Disabled(draft.saving)
			FieldOutline(24, inputTop, dw-48, inputH, 8, input.Focused() && !draft.saving, t.blue)

			locationLabel := tr(i18n.KeyUiWeatherCityC668c9ee)
			if draft.locating {
				locationLabel = tr(i18n.KeyUiWeatherCityCab9215e)
			}
			Button60(&t, locationLabel, 24, locationTop, 112, 30, locationLabel, "", 3, !draft.locating && !draft.saving, func() {
				a.requestWeatherLocation(draft)
			}).Label(tr(i18n.KeyUiWeatherCityC668c9ee))
			label60(tr(i18n.KeyUiWeatherCityB4f75864), 148, locationTop+7, 12, t.secondary, 400, dw-172)
			statusY := float32(213)
			if draft.location != "" {
				label60(tr(i18n.KeyUiWeatherCity09325c32)+draft.location+tr(i18n.KeyUiWeatherCityE19b3d83), 24, statusY, 12, t.secondary, 400, dw-48)
				statusY += 20
			}
			if draft.error != "" {
				label60(draft.error, 24, statusY, 12, t.red, 400, dw-48)
			}
			rule60(&t, 24, dh-61, dw-48)
			Button60(&t, tr(i18n.KeyUiWeatherCity93507a85), dw-210, dh-47, 84, 32, tr(i18n.KeyUiWeatherCity93507a85), "", 3, !draft.saving, func() {
				if !draft.saving {
					open = false
					a.cityPrompt = nil
				}
			})
			label := tr(i18n.KeyUiWeatherCity649aa20f)
			kind := 0
			if draft.saving {
				label = tr(i18n.KeyUiWeatherCity9ca32f98)
			}
			if draft.saving || !a.Connected {
				kind = 1
			}
			Button60(&t, tr(i18n.KeyUiWeatherCity649aa20f), dw-118, dh-47, 94, 32, label, "", kind, !draft.saving && a.Connected, a.saveCityPrompt).
				Label(tr(i18n.KeyUiWeatherCity649aa20f))
		})
	})
	if !open && !draft.saving {
		a.cityPrompt = nil
	}
}
