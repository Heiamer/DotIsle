package ui

import (
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type extension60 struct {
	id, name, icon, detail string
	page                   int
}

var extensions60 = [...]extension60{
	{"quota", tr(i18n.KeyWidgetQuotaTitle), "bolt", tr(i18n.KeyUiExtensionManagementAe047ec8), PageQuota60},
	{"calendar", tr(i18n.KeyUiExtensionManagementFa0bc354), "calendar", tr(i18n.KeyUiExtensionManagementD799d5f3), PageCalendar60},
	{"mail", tr(i18n.KeyUiCoui20Dfb8560a), "mail", tr(i18n.KeyUiExtensionManagement897d8984), PageMail60},
	{"hydration", tr(i18n.KeyUiExtensionManagementCd2ff969), "water", tr(i18n.KeyUiExtensionManagement33b28869), PageHydration60},
	{"sedentary", tr(i18n.KeyUiExtensionManagement1733f2c2), "stand", tr(i18n.KeyUiExtensionManagement047594d4), PageSedentary60},
	{"widgets", tr(i18n.KeyUiExtensionManagement665aa3a2), "folder", tr(i18n.KeyUiExtensionManagement9333278d), PageWidgets},
}

func (a *App) hubModuleEnabled(id string) bool {
	if a.layout.DisabledModules != nil && a.layout.DisabledModules[id] {
		return false
	}
	switch id {
	case "widgets":
		return a.extensionEnabled(PageWidgets)
	case "quota":
		return a.extensionEnabled(PageQuota60)
	case "mail":
		return a.extensionEnabled(PageMail60)
	case "calendar":
		return a.extensionEnabled(PageCalendar60)
	case "hydration":
		return a.extensionEnabled(PageHydration60)
	case "sedentary":
		return a.extensionEnabled(PageSedentary60)
	case "bluetooth":
		return a.islandBool("DeviceRemindersEnabled", true)
	case "notifications":
		return a.islandBool("NotificationsEnabled", true)
	case "shelf":
		return a.leafBool("FileShelfEnabled", true) || a.leafBool("ClipboardHistoryEnabled", false)
	default:
		return true
	}
}

func (a *App) setHubModuleEnabled(id string, enabled bool) {
	if a.layout.DisabledModules == nil {
		a.layout.DisabledModules = map[string]bool{}
	}
	if enabled {
		delete(a.layout.DisabledModules, id)
	} else {
		a.layout.DisabledModules[id] = true
	}
	a.saveCenterLayout60()
	switch id {
	case "widgets", "quota", "mail", "calendar", "hydration", "sedentary":
		a.toggleExtension(id, enabled)
	case "bluetooth":
		a.pushNative("DeviceRemindersEnabled", enabled)
	case "notifications":
		a.pushNative("NotificationsEnabled", enabled)
	case "shelf":
		a.pushNative("FileShelfEnabled", enabled)
	}
	a.requestRebuild()
}

func (a *App) extensionEnabled(page int) bool {
	switch page {
	case PageQuota60:
		_, settings := a.quotaState60()
		return settings["enabled"] == true
	case PageCalendar60:
		_, settings := a.calendarState60()
		return settings["enabled"] == true
	case PageMail60:
		return a.settings()["MailExtensionEnabled"] != false
	case PageWidgets:
		if enabled, ok := a.settings()["WidgetSystemEnabled"].(bool); ok {
			return enabled
		}
		return !a.startupWidgetsOff
	case PageHydration60, PageSedentary60:
		id := "hydration"
		if page == PageSedentary60 {
			id = "sedentary"
		}
		settings, _ := a.reminderPluginMap60(id)
		return settings["enabled"] == true
	case PageShelf60:
		return a.hubModuleEnabled("shelf")
	case PageNotifications:
		return a.hubModuleEnabled("notifications")
	case PagePlugins:
		return a.hubModuleEnabled("plugins")
	default:
		return true
	}
}

func (a *App) syncExtensionPages() {
	if !a.extensionEnabled(a.Page) {
		a.navigate(a.overviewLandingPage())
	}
	if a.Page == PageSettings && !a.extensionEnabled(a.settingsPanel.returnPage) {
		a.settingsPanel.returnPage = a.overviewLandingPage()
	}
	if !a.extensionEnabled(PageQuota60) {
		a.quotaSources.Cancel()
		a.CancelQuotaLogin()
		a.quotaSources = quotaSourcePanel{}
		a.quotaSearch60 = ""
	}
	if !a.extensionEnabled(PageWidgets) {
		a.widgetEditor, a.overviewEditor = nil, nil
		a.widgetExamples, a.widgetLibrary = nil, nil
		a.widgetSizes = nil
		// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
		a.Scroll[PageWidgets] = ui.ScrollState{}
		a.contentH[PageWidgets] = 0
		if !a.overview.widgetsDisabled {
			a.overview = overviewState{}
		}
	}
}

func (a *App) toggleExtension(id string, enabled bool) {
	payload := map[string]any{"id": id, "enabled": enabled}
	if a.onCommand != nil {
		a.onCommand("extensionSetEnabled", payload)
		return
	}
	if !a.Connected || a.extensionPending[id] {
		return
	}
	if a.extensionPending == nil {
		a.extensionPending = make(map[string]bool)
	}
	a.extensionPending[id] = true
	a.startAsync(func() {
		reply, err := island.Request("extensionSetEnabled", payload)
		a.applyAsync(func() {
			delete(a.extensionPending, id)
			a.applyCommandReply("extensionSetEnabled", reply, err)
		})
	}, func(any) {
		delete(a.extensionPending, id)
		a.pushToast(tr(i18n.KeyUiExtensionManagementC92548aa))
	})
}

func (a *App) extensionSettings(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	y = SectionHeader60(&t, tr(i18n.KeyUiExtensionManagement728ecc14), "", x, y, w)
	card60(&t, x, y, w, rowH*float32(len(extensions60)), themes.RadiusCard60)
	for i, extension := range extensions60 {
		rowY := y + float32(i)*rowH
		if i > 0 {
			rule60(&t, x+pad+30, rowY, w-2*pad-30)
		}
		icon60(extension.icon, x+pad, rowY+(rowH-20)/2, 20, t.blue)
		enabled := a.extensionEnabled(extension.page)
		available := a.Connected && !a.extensionPending[extension.id]
		status := pluginChoice(enabled, tr(i18n.KeyUiExtensionManagement25d28431), tr(i18n.KeyUiExtensionManagementF628761b))
		detail := extension.detail
		if a.extensionPending[extension.id] {
			detail = tr(i18n.KeyUiExtensionManagement5101b30f)
		}
		label60(extension.name, x+pad+30, rowY+7, themes.TypeBodyStrong60.Size, t.text, themes.TypeBodyStrong60.Weight, w-2*pad-88)
		label60(detail, x+pad+30, rowY+28, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, w-2*pad-88).Style(s.Overflow(s.Clip)).Tooltip(detail)
		toggle60(&t, x+w-pad-40, rowY+(rowH-24)/2, enabled, func() {
			if available {
				a.toggleExtension(extension.id, !enabled)
			}
		}).Label(extension.name + " · " + status).Disabled(!available)
	}
	return a.extensionPluginRows(&t, x, y+rowH*float32(len(extensions60)), w)
}
