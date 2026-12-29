package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
)

type hubModuleSpec struct {
	id, group, name, icon, desc string
	isEnabled                   func(*App) bool
	onToggle                    func(*App, bool)
	openAction                  func(*App)
}

// Use the same page for the switch, the navigation guard and the destination.
func hubExtension(id, group, name, icon, desc string, page int) hubModuleSpec {
	return hubModuleSpec{
		id: id, group: group, name: name, icon: icon, desc: desc,
		isEnabled:  func(a *App) bool { return a.extensionEnabled(page) },
		onToggle:   func(a *App, next bool) { a.toggleExtension(id, next) },
		openAction: func(a *App) { a.navigate(page) },
	}
}

func (a *App) hubModulesCatalog() []hubModuleSpec {
	toggleOf := func(id string) (func(*App) bool, func(*App, bool)) {
		return func(app *App) bool { return app.hubModuleEnabled(id) },
			func(app *App, next bool) { app.setHubModuleEnabled(id, next) }
	}
	mediaOn, mediaToggle := toggleOf("media")
	notifOn, notifToggle := toggleOf("notifications")
	btOn, btToggle := toggleOf("bluetooth")
	focusOn, focusToggle := toggleOf("focus")
	shelfOn, shelfToggle := toggleOf("shelf")
	pluginOn, pluginToggle := toggleOf("plugins")
	return []hubModuleSpec{
		{id: "media", group: tr(i18n.KeyUiModulesHub1d42f4d1), name: tr(i18n.KeyUiIsland60768d60e4), icon: "music_note", desc: tr(i18n.KeyUiModulesHub25808dc7),
			isEnabled: mediaOn, onToggle: mediaToggle, openAction: func(a *App) { a.navigate(PageIsland60) }},
		{id: "notifications", group: tr(i18n.KeyUiModulesHub1d42f4d1), name: tr(i18n.KeyUiModulesHub6f982495), icon: "volume_up", desc: tr(i18n.KeyUiModulesHubB427433e),
			isEnabled: notifOn, onToggle: notifToggle, openAction: func(a *App) { a.navigate(PageNotifications) }},
		{id: "bluetooth", group: tr(i18n.KeyUiModulesHub1d42f4d1), name: tr(i18n.KeyUiModulesHubD5906040), icon: "bluetooth", desc: tr(i18n.KeyUiModulesHub97e2680c),
			isEnabled: btOn, onToggle: btToggle, openAction: func(a *App) { a.openSettings(5) }},
		{id: "focus", group: tr(i18n.KeyUiModulesHub64e7029f), name: tr(i18n.KeyUiCoui20Ffd7dc92), icon: "timer", desc: tr(i18n.KeyUiModulesHub1e73721c),
			isEnabled: focusOn, onToggle: focusToggle, openAction: func(a *App) { a.navigate(PageFocus60) }},
		{id: "shelf", group: tr(i18n.KeyUiModulesHub64e7029f), name: tr(i18n.KeyUiCoui20F0f598fd), icon: "widgets", desc: tr(i18n.KeyUiModulesHubEe94e0f4),
			isEnabled: shelfOn, onToggle: shelfToggle, openAction: func(a *App) { a.navigate(PageShelf60) }},
		hubExtension("widgets", tr(i18n.KeyUiModulesHub64e7029f), tr(i18n.KeyUiModulesHubF5f4160a), "folder", tr(i18n.KeyUiModulesHub16046117), PageWidgets),
		hubExtension("quota", tr(i18n.KeyUiModulesHubB1dda4e8), tr(i18n.KeyUiModulesHubBa0934d9), "bolt", tr(i18n.KeyUiModulesHub9af7d947), PageQuota60),
		hubExtension("mail", tr(i18n.KeyUiModulesHubB1dda4e8), tr(i18n.KeyUiCoui20Dfb8560a), "mail", tr(i18n.KeyUiModulesHub4a5e7fb7), PageMail60),
		hubExtension("calendar", tr(i18n.KeyUiModulesHubB1dda4e8), tr(i18n.KeyUiExtensionManagementFa0bc354), "calendar", tr(i18n.KeyUiModulesHub5ea89d34), PageCalendar60),
		hubExtension("hydration", tr(i18n.KeyUiModulesHub4dc903d1), tr(i18n.KeyUiExtensionManagementCd2ff969), "water", tr(i18n.KeyUiModulesHubAf2ad7a9), PageHydration60),
		hubExtension("sedentary", tr(i18n.KeyUiModulesHub4dc903d1), tr(i18n.KeyUiExtensionManagement1733f2c2), "stand", tr(i18n.KeyUiModulesHub78212ccc), PageSedentary60),
		{id: "plugins", group: tr(i18n.KeyUiModulesHub4dc903d1), name: tr(i18n.KeyUiModulesHub4dba2bd4), icon: "puzzle", desc: tr(i18n.KeyUiModulesHubB6c787e4),
			isEnabled: pluginOn, onToggle: pluginToggle, openAction: func(a *App) { a.openSettings(tabExtensions) }},
	}
}

// Distinguish a saved switch value from evidence of a live connection.
func (m hubModuleSpec) status(a *App, on bool) (themes.StatusTone60, string, string) {
	if !a.Connected {
		return themes.ToneNeutral, tr(i18n.KeyUiModulesHubF2f3e980), m.desc
	}
	if a.extensionPending[m.id] {
		return themes.ToneAccent, tr(i18n.KeyCommonStatusProcessing), tr(i18n.KeyUiModulesHub4f4976bf)
	}
	if !on {
		return themes.ToneNeutral, tr(i18n.KeyUiModulesHub8bb38ef0), m.desc
	}
	switch m.id {
	case "media":
		if a.hasTrack() {
			return themes.ToneAccent, tr(i18n.KeyUiModulesHub32f6c056), m.desc
		}
	case "focus":
		return themes.ToneNeutral, fmt.Sprintf(tr(i18n.KeyUiModulesHub7e0b139b), len(a.todayTodos60())), m.desc
	case "quota":
		state, _ := a.quotaState60()
		readings := quotaReadings60(state)
		if len(readings) == 0 {
			return themes.ToneWarning, tr(i18n.KeyUiModulesHub89be4d6f), tr(i18n.KeyUiModulesHubCf4728d2)
		}
		for _, r := range readings {
			if quotaNeedsAuth60(stateString(r, "", "status")) {
				return themes.ToneWarning, tr(i18n.KeyUiModulesHub6a6813f4), tr(i18n.KeyUiModulesHubB383ab59)
			}
		}
	case "calendar":
		state, _ := a.calendarState60()
		if len(calendarList60(state, "sources")) == 0 {
			return themes.ToneWarning, tr(i18n.KeyWidgetStatusUnconfigured), tr(i18n.KeyUiModulesHub063916bf)
		}
		for _, st := range calendarList60(state, "statuses") {
			if stateString(st, "", "error") != "" {
				return themes.ToneWarning, tr(i18n.KeyUiModulesHubD60bcc29), tr(i18n.KeyUiModulesHub1540e576)
			}
		}
	case "mail":
		if a.mail.unreadable {
			return themes.ToneWarning, tr(i18n.KeyUiModulesHubD9f607a2), tr(i18n.KeyUiModulesHub237c6cf7)
		}
		if len(a.mail.accounts) == 0 {
			return themes.ToneWarning, tr(i18n.KeyWidgetStatusUnconfigured), tr(i18n.KeyUiModulesHub1f93dbfa)
		}
		for _, account := range a.mail.accounts {
			if account != nil && account.status != "" && account.status != tr(i18n.KeyUiMailboxStateWindows75a70858) && account.status != tr(i18n.KeyUiMailboxStateWindowsAca6e5ed) {
				return themes.ToneWarning, tr(i18n.KeyUiModulesHubCf539eb8), tr(i18n.KeyUiModulesHubCe72f446)
			}
		}
	case "plugins":
		if stateString(a.State, "", "pluginError") != "" {
			return themes.ToneWarning, tr(i18n.KeyUiModulesHub654667e5), tr(i18n.KeyUiModulesHub44219b74)
		}
		for _, entry := range a.plugins() {
			if stateString(entry, "", "error") != "" {
				return themes.ToneWarning, tr(i18n.KeyUiModulesHub654667e5), tr(i18n.KeyUiModulesHub9fe83025)
			}
		}
	}
	if m.onToggle == nil {
		return themes.ToneNeutral, tr(i18n.KeyUiModulesHub09ceea76), m.desc
	}
	return themes.ToneSuccess, tr(i18n.KeyUiExtensionManagement25d28431), m.desc
}

func (a *App) hubCard60(t *tokens60, m hubModuleSpec, x, y, w float32) {
	const pad = themes.CardPad60
	on := m.isEnabled == nil || m.isEnabled(a)
	available := a.Connected && !a.extensionPending[m.id]
	tone, status, detail := m.status(a, on)
	card60(t, x, y, w, hubCardHeight, themes.RadiusCard60)

	iconTile60(t, m.icon, x+pad, y+14, 34, boolColor(on, t.blue, t.muted))
	heading60(m.name, x+pad+44, y+21, 14, t.text, w-2*pad-54-badgeWidth60(status)).Style(s.Overflow(s.Clip))
	Badge60(t, tone, status, x+w-pad-badgeWidth60(status), y+20)

	label60(detail, x+pad, y+60, 12, t.secondary, 400, w-2*pad).Style(s.Overflow(s.Clip))
	rule60(t, x+pad, y+96, w-2*pad)

	if m.onToggle != nil {
		toggle60(t, x+pad, y+107, on, func() {
			if available {
				m.onToggle(a, !on)
			}
		}).Key("hub-switch-" + m.id).Label(m.name).Disabled(!available)
		label60(boolText(on, tr(i18n.KeyUiExtensionManagement25d28431), tr(i18n.KeyUiExtensionPlugins6c7dcbb7)), x+pad+44, y+110, 12, t.muted, 400, 72)
	} else {
		label60(tr(i18n.KeyUiModulesHub7f757d87), x+pad, y+110, 12, t.muted, 400, 110)
	}

	action := tr(i18n.KeyUiModulesHubD7d7ce79)
	if !on {
		action = tr(i18n.KeyUiModulesHubD4e9ca3d)
	}
	canOpen := m.onToggle == nil || available || (m.id == "plugins" && on)
	Button60(t, m.id, x+w-pad-76, y+105, 76, 30, action, "", ButtonKindSecondary, canOpen, func() {
		if !on {
			m.onToggle(a, true)
			return
		}
		m.openAction(a)
	}).Key("hub-action-" + m.id).Label(action + m.name)
}

const hubCardHeight float32 = 144

func (a *App) modulesHubPage(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	const gap = themes.CardGap60
	cursor := y + themes.SpaceMD60
	if a.Connected {
		label60(tr(i18n.KeyUiModulesHub5e4827ab), x, cursor, themes.TypeBody60.Size, t.secondary, themes.TypeBody60.Weight, w)
		cursor += themes.TypeBody60.LineHeight + gap
	} else {
		cursor = StatusBanner60(&t, themes.ToneWarning, "", tr(i18n.KeyUiModulesHubC223d802), "", x, cursor, w, "", nil) + gap
	}
	filters := []string{tr(i18n.KeyUiDesktopApple778fc8f9), tr(i18n.KeyUiModulesHub1d42f4d1), tr(i18n.KeyUiModulesHub64e7029f), tr(i18n.KeyUiModulesHubB1dda4e8), tr(i18n.KeyUiModulesHub4dc903d1)}
	fx := x
	rule60(&t, x, cursor+36, w)
	for i, name := range filters {
		bw := textWidth60(name, 14) + 24
		if fx > x && fx+bw > x+w {
			fx = x
			cursor += 44
			rule60(&t, x, cursor+36, w)
		}
		tabItem60(&t, fmt.Sprintf("mod-hub-filter-%d", i), tr(i18n.KeyUiModulesHubCd72ec0f)+name, name, fx, cursor, bw, 36, a.modulesFilter20 == i, func() {
			a.modulesFilter20 = i
			a.requestRebuild()
		})
		fx += bw + themes.SpaceSM60
	}
	cursor += 36 + themes.SpaceLG60
	catalog := a.hubModulesCatalog()
	cols := 1
	if w >= 928 {
		cols = 3
	} else if w >= 660 {
		cols = 2
	}
	colW := (w - float32(cols-1)*gap) / float32(cols)
	for idx, group := range filters[1:] {
		if a.modulesFilter20 > 0 && a.modulesFilter20 != idx+1 {
			continue
		}
		cursor = SectionHeader60(&t, group, "", x, cursor, w)
		count := 0
		for _, m := range catalog {
			if m.group != group {
				continue
			}
			a.hubCard60(&t, m, x+float32(count%cols)*(colW+gap), cursor+float32(count/cols)*(hubCardHeight+gap), colW)
			count++
		}
		cursor += float32((count+cols-1)/cols) * (hubCardHeight + gap)
	}
	return cursor
}
