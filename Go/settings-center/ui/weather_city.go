package ui

import (
	"strings"
	"time"
	"unicode/utf8"

	"dotisle/settings/diagnostics"
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"github.com/egoist/mygo/ui"
)

type cityPromptState struct {
	text, sent, error, location string
	saving, locating            bool
}

// Background widget startup must not ask for input until the center is shown.
func (a *App) BeginCenterVisit() {
	a.centerVisible = true
	a.loadCenterLayout()
	a.cityPromptAsked = a.layout.WeatherCityPromptDismissed
	if a.cityPrompt == nil || !a.cityPrompt.saving {
		a.cityPrompt = nil
	}
	a.Refresh()
}

func (a *App) dismissCityPrompt() {
	a.loadCenterLayout()
	a.cityPrompt = nil
	a.cityPromptAsked = true
	if !a.layout.WeatherCityPromptDismissed {
		a.layout.WeatherCityPromptDismissed = true
		a.saveCenterLayout60()
	}
	a.Refresh()
}

func (a *App) EndCenterVisit() {
	a.centerVisible = false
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
	a.loadCenterLayout()
	if a.layout.WeatherCityPromptDismissed {
		return
	}
	if a.Page != PageHome && a.Page != PageOverview60 || a.layoutEdit60 {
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
	isModal := a.cityPrompt == draft
	isInline := &a.inlineWeather == draft
	if !isModal && !isInline {
		return
	}
	draft.saving = false
	if err != nil {
		draft.error = a.inlineMappedError("天气城市", "保存城市", err)
		a.Refresh()
		return
	}
	if reply["success"] != true {
		rawMsg, _ := reply["message"].(string)
		if strings.TrimSpace(rawMsg) == "" {
			draft.error = a.inlineMappedError("天气城市", "保存城市", diagnostics.NewKeyError("err.weather.city_save_failed"))
		} else {
			draft.error = a.inlineBackendError("天气城市", "保存城市", rawMsg)
		}
		a.Refresh()
		return
	}
	// Update the visible snapshot only after the backend confirms persistence.
	if a.State == nil {
		a.State = map[string]any{}
	}
	settings, _ := a.State["settings"].(map[string]any)
	if settings == nil {
		settings = map[string]any{}
		a.State["settings"] = settings
	}
	settings["WeatherCity"] = draft.sent
	if isModal {
		a.cityPrompt = nil
	}
	a.pushToast("城市已保存")
}

func (a *App) saveCityDraft(draft *cityPromptState) {
	if draft == nil || draft.saving {
		return
	}
	city := strings.TrimSpace(draft.text)
	if city == "" {
		draft.error = i18n.T("err.weather.city_empty")
		return
	}
	if utf8.RuneCountInString(city) > 64 {
		draft.error = i18n.T("err.weather.city_too_long")
		return
	}
	if a.Win == nil || !a.Connected {
		draft.error = i18n.T("err.weather.not_connected")
		return
	}
	draft.saving, draft.sent, draft.error = true, city, ""
	a.startAsync(func() {
		reply, err := island.Request("update", map[string]any{"key": "WeatherCity", "value": city})
		a.applyAsync(func() { a.applyCitySaveReply(draft, reply, err) })
	})
}

func (a *App) saveCityPrompt() {
	a.saveCityDraft(a.cityPrompt)
}

func (a *App) cityPromptView(c *ui.Context) {
	draft := a.cityPrompt
	t := theme60(&a.Palette)
	open := true
	w, _ := c.Size()
	dw, dh := min(float32(460), w-32), float32(334)
	if draft.location != "" {
		dh += 20
	}
	if draft.error != "" {
		dh += 20
	}
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, .32))
		panel.Width(dw).Height(dh)
		modalSurface60(&panel, &t)
		panel.Children(func() {
			heading60(c, "设置所在城市", 24, 23, 17, t.text, dw-96)
			label60(c, "填写城市后，查看当地天气和降水提醒。", 24, 49, 13, t.secondary, 400, dw-48)
			close := ui.ButtonBase(c).Key("city-dismiss").Absolute().Left(dw - 52).Top(16).Width(28).Height(28).
				Radius(8).Background(Col(t.inset)).Label("稍后填写城市").Disabled(draft.saving)
			if close.Hovered() && !draft.saving {
				close.Background(Col(t.control))
			}
			if close.Clicked() && !draft.saving {
				open = false
			}
			close.Children(func() { icon60(c, "close", 7, 7, 14, t.secondary).IgnoreInput(true) })

			label60(c, "城市", 24, 83, 12, t.text, 500, dw-48)
			const inputTop, inputH, locationTop = 104, 40, 172
			ui.Box(c).Absolute().Left(24).Top(inputTop).Width(dw-48).Height(inputH).Radius(8).
				Background(Col(t.inset)).Border(1, Col(t.border)).IgnoreInput(true)
			input := ui.TextInputBase(c, &draft.text).Absolute().Left(35).Top(inputTop+9).
				Width(dw-70).Height(22).FixedLineHeight(22).Font(textFamily60("城市")).FontSize(14).
				Placeholder("例如 上海 / Beijing").TextColor(Col(t.text)).Background(ui.Transparent).
				Border(0, ui.Transparent).MaxLength(64).Label("城市 · 例如 上海 / Beijing").Disabled(draft.saving)
			FieldOutline(c, 24, inputTop, dw-48, inputH, 8, input.Focused() && !draft.saving, t.blue)

			locationLabel := "定位当前城市"
			if draft.locating {
				locationLabel = "正在定位…"
			}
			Button60(c, &t, locationLabel, 24, locationTop, 112, 30, locationLabel, "", 3, !draft.locating && !draft.saving, func() {
				a.requestWeatherLocation(draft)
			}).Label("定位当前城市")
			label60(c, "按网络 IP 估算（wttr.in），不上传 GPS。", 148, locationTop+7, 12, t.secondary, 400, dw-172)
			statusY := float32(213)
			if draft.location != "" {
				label60(c, i18n.Tf("center.weather.location_result", draft.location), 24, statusY, 12, t.secondary, 400, dw-48)
				statusY += 20
			}
			if draft.error != "" {
				label60(c, draft.error, 24, statusY, 12, t.red, 400, dw-48)
			}
			rule60(c, &t, 24, dh-61, dw-48)
			Button60(c, &t, "稍后填写", dw-210, dh-47, 84, 32, "稍后填写", "", 3, !draft.saving, func() { open = false })
			label := "保存城市"
			kind := 0
			if draft.saving {
				label = "正在保存…"
			}
			if draft.saving || !a.Connected {
				kind = 1
			}
			Button60(c, &t, "保存城市", dw-118, dh-47, 94, 32, label, "", kind, !draft.saving && a.Connected, a.saveCityPrompt).
				Label("保存城市")
		})
	})
	if !open && !draft.saving {
		a.dismissCityPrompt()
	}
}
