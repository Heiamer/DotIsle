package ui

import (
	"dotisle/settings/i18n"
	"dotisle/settings/themes"
)

// Disclosures belong to the window. The one-shot scroll target belongs to
// settingsPanelState, which is cleared when navigation leaves settings.
type generalSettingsState60 struct {
	dailyOpen, backupOpen bool
}

type generalTarget60 uint8

const (
	generalDaily60 generalTarget60 = iota + 1
	generalIsland60
	generalBackup60
)

func (a *App) revealGeneralSearch60(query string) {
	switch {
	case containsFold(tr(i18n.KeyUiSettingsGeneral6076e8461c), query):
		a.general60.dailyOpen = true
		a.settingsPanel.generalTarget = generalDaily60
	case containsFold(tr(i18n.KeyUiSettingsGeneral601123230e), query):
		a.settingsPanel.generalTarget = generalIsland60
	default:
		a.settingsPanel.generalTarget = 0
		ensureScroll(&a.Scroll[PageSettings]).ScrollTo(0, 0)
	}
}

func (a *App) openBackupSettings60() {
	a.openSettings(4)
	if a.Shell60 {
		a.general60.backupOpen = true
		a.settingsPanel.generalTarget = generalBackup60
	}
}

// content60 lays out the page with the previous measurement first. Apply
// the measured section top on the frame that uses the expanded height.
func (a *App) revealGeneral60(target generalTarget60, top float32) {
	if a.settingsPanel.generalTarget != target {
		return
	}
	requestAnimFrame(func() {
		if a.settingsPanel.generalTarget != target {
			return
		}
		a.settingsPanel.generalTarget = 0
		if a.Page == PageSettings && a.SettingsTab == 4 && a.topSearchQuery20 == "" {
			ensureScroll(&a.Scroll[PageSettings]).ScrollTo(0, top)
		}
	})
}

func generalAction60(t *tokens60, x, y, w float32, title, detail, label string, kind int, enabled bool, action func()) float32 {
	const pad = themes.CardPad60
	return SettingRow60(t, x+pad, y, w-2*pad, title, detail, false, func(right, top, h float32) {
		Button60(t, label, right-128, top+(h-30)/2, 128, 30, label, "", kind, enabled, action)
	})
}

func generalToggle60(t *tokens60, x, y, w float32, title, detail, key string, on, divider bool, action func()) float32 {
	const pad = themes.CardPad60
	return SettingRow60(t, x+pad, y, w-2*pad, title, detail, divider, func(right, top, h float32) {
		toggle60(t, right-40, top+(h-24)/2, on, action).Label(key).AccessSelected(on)
	})
}

// generalChoice60 is a settings row whose control is a segmented choice; it
// drops below the title when the row is too narrow.
func generalChoice60(t *tokens60, x, y, w float32, title string, options [][2]string, current string, divider bool, pick func(string)) float32 {
	const pad = themes.CardPad60
	labels := make([]string, len(options))
	selected := 0
	for i, opt := range options {
		labels[i] = opt[0]
		if opt[1] == current {
			selected = i
		}
	}
	choose := func(i int) { pick(options[i][1]) }
	width := min(w-2*pad-150, float32(len(labels))*80)
	h := themes.RowHeight56
	if width >= float32(len(labels))*60 {
		label60(title, x+pad, y+(h-19)/2, themes.TypeBodyStrong60.Size, t.text, 500, w-2*pad-width-12)
		segmented60(t, labels, x+w-pad-width, y+12, width, 34, selected, choose)
	} else {
		h = 88
		label60(title, x+pad, y+12, themes.TypeBodyStrong60.Size, t.text, 500, w-2*pad)
		segmented60(t, labels, x+pad, y+40, w-2*pad, 34, selected, choose)
	}
	if divider {
		rule60(t, x+pad, y+h-1, w-2*pad)
	}
	return y + h
}

func generalChoiceH60(w float32, count int) float32 {
	if min(w-2*themes.CardPad60-150, float32(count)*80) >= float32(count)*60 {
		return themes.RowHeight56
	}
	return 88
}

func (a *App) generalDisclosure60(t *tokens60, x, y, w float32, title, detail string, open *bool, target generalTarget60) float32 {
	card60(t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	label := tr(i18n.KeyUiIsland60B0e24833) + title
	if *open {
		label = tr(i18n.KeyUiIsland605d581564) + title
	}
	return generalAction60(t, x, y, w, title, detail, label, ButtonKindSecondary, true, func() {
		*open = !*open
		a.settingsPanel.generalTarget = 0
		if *open {
			a.settingsPanel.generalTarget = target
		}
	}) + themes.CardGap60
}

func (a *App) generalWindow60(p *Palette, x, y, w float32, setTheme func(string)) float32 {
	const gap = themes.CardGap60
	t := theme60(p)
	y = SectionHeader60(&t, tr(i18n.KeyUiPagesLeaves8ae6c466), "", x, y, w)
	rows := []leafToggleRow{
		{tr(i18n.KeyHostTrayAutostart), tr(i18n.KeyUiPagesLeaves0df3d521), "AutoStart", false},
		{tr(i18n.KeyUiPagesLeaves3cdc0534), tr(i18n.KeyUiSettingsGeneral603fc2fd24), "StartupSignatureEnabled", true},
		{tr(i18n.KeyUiPagesLeavesA211053c), tr(i18n.KeyUiPagesLeaves61838e8b), "StartupGreetingEnabled", true},
	}
	card60(&t, x, y, w, float32(len(rows))*themes.RowHeight56+generalChoiceH60(w, 5)+generalChoiceH60(w, 3)+generalChoiceH60(w, 2), themes.RadiusCard60)
	for _, row := range rows {
		on := a.leafBool(row.key, row.def)
		y = generalToggle60(&t, x, y, w, row.title, row.detail, row.key, on, true, func() { a.pushNative(row.key, !on) })
	}
	y = generalChoice60(&t, x, y, w, tr(i18n.KeyUiPagesLeavesA61a3fd4), [][2]string{{tr(i18n.KeyUiCoui205060421d), "overview"}, {tr(i18n.KeyUiCoui2049dca265), "island"}, {tr(i18n.KeyIslandBadgeTimer), "timers"}, {tr(i18n.KeyCommonTodoTitle), "todos"}, {tr(i18n.KeyCommonActionSettings), "settings"}}, a.leafString("ControlCenterStartPage", "overview"), true, func(value string) { a.pushNative("ControlCenterStartPage", value) })
	y = generalChoice60(&t, x, y, w, tr(i18n.KeyUiPagesLeaves31472ea4), [][2]string{{tr(i18n.KeyUiPagesLeavesF4bbd91f), "System"}, {tr(i18n.KeyUiPagesLeaves80ec9e2b), "Light"}, {tr(i18n.KeyUiPagesLeaves30b2c979), "Dark"}}, a.leafString("SettingsTheme", "System"), true, setTheme)
	y = generalChoice60(&t, x, y, w, tr(i18n.KeyCommonLangLabel), [][2]string{{tr(i18n.KeyCommonLangZhCn), string(i18n.LocaleZhCN)}, {tr(i18n.KeyCommonLangEnUs), string(i18n.LocaleEnUS)}}, string(a.locale()), false, a.setLanguage) + gap + 6
	y = SectionHeader60(&t, tr(i18n.KeyUiPagesHomeCards31855adc), "", x, y, w)
	card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	y = generalAction60(&t, x, y, w, tr(i18n.KeyUiSettingsGeneral6066674c49), tr(i18n.KeyUiSettingsGeneral605a56968d), tr(i18n.KeyUiPagesLeaves03876984), ButtonKindSecondary, true, a.openQuickReminder) + gap
	hotkey := a.leafString("QuickReminderHotkey", "")
	if hotkey == "" {
		hotkey = tr(i18n.KeyUiPagesLeavesB5561dd5)
	}
	y = a.leafEditRow(p, x, y, w, "QuickReminderHotkey", tr(i18n.KeyUiPagesLeavesA2c39c2d), hotkey, tr(i18n.KeyUiPagesLeaves00cf7a22), tr(i18n.KeyUiPagesLeaves76de3376))
	y = SectionHeader60(&t, tr(i18n.KeyUiIslandGroups60Dd07e641), "", x, y+6, w)
	a.revealGeneral60(generalDaily60, y)
	y = a.generalDisclosure60(&t, x, y, w, tr(i18n.KeyUiPagesLeaves1a036082), tr(i18n.KeyUiSettingsGeneral601dae7498), &a.general60.dailyOpen, generalDaily60)
	if a.general60.dailyOpen {
		card60(&t, x, y, w, 3*themes.RowHeight56, themes.RadiusCard60)
		city := a.configuredWeatherCity()
		if city == "" {
			city = tr(i18n.KeyUiSettingsGeneral602a6a906e)
		}
		y = generalAction60(&t, x, y, w, tr(i18n.KeyUiPagesLeaves8b438244), city, tr(i18n.KeyWidgetEditSetCity), ButtonKindSecondary, true, func() {
			a.cityPromptAsked = true
			a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
			a.Refresh()
		})
		alerts := a.leafBool("WeatherAlertsEnabled", true)
		y = generalToggle60(&t, x, y, w, tr(i18n.KeyUiPagesLeaves6191034f), tr(i18n.KeyUiSettingsGeneral6051cffa09), "WeatherAlertsEnabled", alerts, true, func() { a.pushNative("WeatherAlertsEnabled", !alerts) })
		y = generalAction60(&t, x, y, w, tr(i18n.KeyUiHome60E4441369), tr(i18n.KeyUiSettingsGeneral60834b72ab), tr(i18n.KeyUiPagesLeavesDf4154c2), ButtonKindSecondary, true, func() { a.navigate(PageOverview60) }) + gap
	}
	a.revealGeneral60(generalIsland60, y)
	// 灵动岛字体与紧凑尺寸设置已统一归位至「灵动岛」主页面，通用设置保持纯净系统选项
	a.checkPendingBackupRecovery()
	a.revealGeneral60(generalBackup60, y)
	detail := tr(i18n.KeyUiSettingsGeneral60779d9282)
	if a.backup.statusText != "" {
		detail = a.backup.statusText
	}
	y = a.generalDisclosure60(&t, x, y, w, tr(i18n.KeyUiSettingsGeneral60Dddaeefb), detail, &a.general60.backupOpen, generalBackup60)
	if a.general60.backupOpen {
		switch {
		case a.backup.busy:
			y = StatusBanner60(&t, themes.ToneNeutral, "", tr(i18n.KeyUiSettingsGeneral6055f95c74), "", x, y, w, "", nil)
		case !a.Connected && a.onCommand == nil:
			y = StatusBanner60(&t, themes.ToneWarning, "", tr(i18n.KeyUiSettingsGeneral60B2ee408d), "", x, y, w, "", nil)
		}
		y = a.backupSettingsSection(p, x, y, w)
	}
	return y
}
