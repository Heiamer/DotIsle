package ui

import (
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
	{"quota", "AI 额度", "bolt", "检查已接入的 AI 服务额度与余额。", PageQuota60},
	{"calendar", "日历同步", "calendar", "同步 ICS / CalDAV 订阅，灵动岛展示日程倒计时与一键入会。", PageCalendar60},
	{"mail", "智能邮箱", "mail", "未读收件箱速览、新邮件与验证码自动上岛。", PageMail60},
	{"hydration", "喝水提醒", "water", "按活跃用机时间提醒喝水，并记录饮水量。", PageHydration60},
	{"sedentary", "久坐提醒", "stand", "达到连续用机时长后提醒起身。", PageSedentary60},
	{"widgets", "小组件系统", "folder", "管理桌面小组件，关闭后停止组件宿主。", PageWidgets},
}

func (a *App) reminderPluginEnabled60(id string) bool {
	if a.layout.DisabledModules != nil && a.layout.DisabledModules[id] {
		return false
	}
	settings, _ := a.reminderPluginMap60(id)
	return settings["enabled"] == true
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
		return a.reminderPluginEnabled60("hydration")
	case "sedentary":
		return a.reminderPluginEnabled60("sedentary")
	case "media":
		return a.islandBool("MediaEnabled", true)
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

func (a *App) clearDisabledModule(id string) {
	if id == "" || a.layout.DisabledModules == nil || !a.layout.DisabledModules[id] {
		return
	}
	delete(a.layout.DisabledModules, id)
	a.saveCenterLayout60()
}

func (a *App) clearDisabledModuleForNativeKey(key string, value any) {
	enabled, ok := value.(bool)
	if !ok || !enabled {
		return
	}
	switch key {
	case "NotificationsEnabled":
		a.clearDisabledModule("notifications")
	case "DeviceRemindersEnabled":
		a.clearDisabledModule("bluetooth")
	case "MediaEnabled":
		a.clearDisabledModule("media")
	case "FileShelfEnabled", "ClipboardHistoryEnabled":
		a.clearDisabledModule("shelf")
	case "MailExtensionEnabled":
		a.clearDisabledModule("mail")
	case "WidgetSystemEnabled":
		a.clearDisabledModule("widgets")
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
		if id == "shelf" && a.retainDisabledPage60 == PageShelf60 {
			a.retainDisabledPage60 = 0
		}
		if (id == "hydration" || id == "sedentary") && (a.retainDisabledPage60 == PageHydration60 || a.retainDisabledPage60 == PageSedentary60) {
			a.retainDisabledPage60 = 0
		}
	}
	a.saveCenterLayout60()
	switch id {
	case "widgets", "quota", "mail", "calendar", "hydration", "sedentary":
		a.toggleExtension(id, enabled)
	case "media":
		a.pushNative("MediaEnabled", enabled)
	case "bluetooth":
		a.pushNative("DeviceRemindersEnabled", enabled)
	case "notifications":
		a.pushNative("NotificationsEnabled", enabled)
	case "shelf":
		a.pushNative("FileShelfEnabled", enabled)
		if !enabled {
			a.pushNative("ClipboardHistoryEnabled", false)
		}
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
	case PageHydration60:
		if !a.Shell60 {
			return a.reminderPluginEnabled60("hydration")
		}
		return a.reminderPluginEnabled60("hydration") || a.reminderPluginEnabled60("sedentary")
	case PageSedentary60:
		if a.Shell60 {
			return a.reminderPluginEnabled60("hydration") || a.reminderPluginEnabled60("sedentary")
		}
		return a.reminderPluginEnabled60("sedentary")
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

func (a *App) isRetainedDisabledPage60(page int) bool {
	if a.retainDisabledPage60 != page {
		return false
	}
	return page == PageHydration60 || page == PageSedentary60 || page == PageShelf60
}

func (a *App) syncExtensionPages() {
	if !a.extensionEnabled(a.Page) && !a.isRetainedDisabledPage60(a.Page) {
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
		a.Scroll[PageWidgets] = *ui.NewScrollState()
		a.contentH[PageWidgets] = 0
		if !a.overview.widgetsDisabled {
			a.overview = overviewState{}
		}
	}
}

func (a *App) toggleExtension(id string, enabled bool) {
	if enabled {
		a.clearDisabledModule(id)
	}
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
		a.pushToast("切换扩展状态时发生内部异常，请重试")
	})
}

func (a *App) extensionSettings(p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	const pad, rowH = themes.CardPad60, themes.RowHeight56
	if a.Shell60 {
		card60(&t, x, y, w, rowH, themes.RadiusCard60)
		y = generalAction60(&t, x, y, w, "功能开关", "额度、日历、邮箱、健康提醒与桌面组件在功能中心启停。", "前往功能中心", ButtonKindSecondary, true, func() {
			a.navigate(PageModules60)
		})
		return a.extensionPluginRows(&t, x, y, w)
	}
	y = SectionHeader60(&t, "功能开关", "", x, y, w)
	card60(&t, x, y, w, rowH*float32(len(extensions60)), themes.RadiusCard60)
	for i, extension := range extensions60 {
		rowY := y + float32(i)*rowH
		if i > 0 {
			rule60(&t, x+pad+30, rowY, w-2*pad-30)
		}
		icon60(extension.icon, x+pad, rowY+(rowH-20)/2, 20, t.blue)
		enabled := a.extensionEnabled(extension.page)
		available := a.Connected && !a.extensionPending[extension.id]
		status := pluginChoice(enabled, "已启用", "已关闭")
		detail := extension.detail
		if a.extensionPending[extension.id] {
			detail = "正在切换，请等待点屿确认。"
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
