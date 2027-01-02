package ui

import (
	"fmt"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"

	"dotisle/settings/themes"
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
		{id: "media", group: "影音与系统", name: "音乐与歌词", icon: "music_note", desc: "选择播放器，调整歌词同步和卡片布局。",
			isEnabled: mediaOn, onToggle: mediaToggle, openAction: func(a *App) { a.navigate(PageIsland60) }},
		{id: "notifications", group: "影音与系统", name: "通知与 IM 消息", icon: "volume_up", desc: "查看通知记录与收件箱，管理免打扰。",
			isEnabled: notifOn, onToggle: notifToggle, openAction: func(a *App) { a.navigate(PageNotifications) }},
		{id: "bluetooth", group: "影音与系统", name: "蓝牙外设提醒", icon: "bluetooth", desc: "选择需要连接和低电量提醒的设备。",
			isEnabled: btOn, onToggle: btToggle, openAction: func(a *App) { a.openSettings(5) }},
		{id: "focus", group: "效率与桌面", name: "专注与待办", icon: "timer", desc: "使用番茄钟、倒计时、秒表和今日待办。",
			isEnabled: focusOn, onToggle: focusToggle, openAction: func(a *App) { a.navigate(PageFocus60) }},
		{id: "shelf", group: "效率与桌面", name: "暂存架与剪贴板", icon: "widgets", desc: "文件暂存拖放中转与剪贴板历史。",
			isEnabled: shelfOn, onToggle: shelfToggle, openAction: func(a *App) { a.navigate(PageShelf60) }},
		hubExtension("widgets", "效率与桌面", "桌面小组件", "folder", "添加桌面小组件，调整尺寸和样式。", PageWidgets),
		hubExtension("quota", "连接与智能", "AI 额度与会话", "bolt", "查看服务余量，管理编程会话审批。", PageQuota60),
		hubExtension("mail", "连接与智能", "智能邮箱", "mail", "收发邮件，新邮件与验证码上岛并直达。", PageMail60),
		hubExtension("calendar", "连接与智能", "日历同步", "calendar", "管理日历订阅、会议提醒和入会链接。", PageCalendar60),
		{id: "hydration", group: "健康与生态", name: "喝水提醒", icon: "water", desc: "设置提醒间隔和杯量，记录今日饮水。",
			isEnabled:  func(a *App) bool { return a.hubModuleEnabled("hydration") },
			onToggle:   func(a *App, next bool) { a.setHubModuleEnabled("hydration", next) },
			openAction: func(a *App) { a.navigate(PageHydration60) }},
		{id: "sedentary", group: "健康与生态", name: "久坐提醒", icon: "stand", desc: "设置连续用机多久后提醒起身。",
			isEnabled:  func(a *App) bool { return a.hubModuleEnabled("sedentary") },
			onToggle:   func(a *App, next bool) { a.setHubModuleEnabled("sedentary", next) },
			openAction: func(a *App) { a.navigate(PageSedentary60) }},
		{id: "plugins", group: "健康与生态", name: "第三方插件与 API", icon: "puzzle", desc: "导入和管理插件，查看本地 API 卡片。",
			isEnabled: pluginOn, onToggle: pluginToggle, openAction: func(a *App) { a.openSettings(tabExtensions) }},
	}
}

// Distinguish a saved switch value from evidence of a live connection.
func (m hubModuleSpec) status(a *App, on bool) (themes.StatusTone60, string, string) {
	if !a.Connected {
		return themes.ToneNeutral, "未连接", m.desc
	}
	if a.extensionPending[m.id] {
		return themes.ToneAccent, "处理中", "请等待点屿确认更改。"
	}
	if !on {
		return themes.ToneNeutral, "未启用", m.desc
	}
	switch m.id {
	case "media":
		if a.hasTrack() {
			return themes.ToneAccent, "已识别曲目", m.desc
		}
	case "focus":
		return themes.ToneNeutral, fmt.Sprintf("今日 %d 项待办", len(a.todayTodos60())), m.desc
	case "quota":
		state, _ := a.quotaState60()
		readings := quotaReadings60(state)
		if len(readings) == 0 {
			return themes.ToneWarning, "待接入", "进入配置，选择额度来源并完成授权。"
		}
		for _, r := range readings {
			if quotaNeedsAuth60(stateString(r, "", "status")) {
				return themes.ToneWarning, "来源异常", "进入配置，检查来源授权并刷新。"
			}
		}
	case "calendar":
		state, _ := a.calendarState60()
		if len(calendarList60(state, "sources")) == 0 {
			return themes.ToneWarning, "待配置", "进入配置，导入 .ics 文件或订阅日历。"
		}
		for _, st := range calendarList60(state, "statuses") {
			if stateString(st, "", "error") != "" {
				return themes.ToneWarning, "同步异常", "进入配置，检查日历地址和凭据后重试。"
			}
		}
	case "mail":
		if a.mail.unreadable {
			return themes.ToneWarning, "读取失败", "请检查当前 Windows 账户和邮箱凭据。"
		}
		if len(a.mail.accounts) == 0 {
			return themes.ToneWarning, "待配置", "进入配置，添加你的第一个邮箱账户。"
		}
		for _, account := range a.mail.accounts {
			if account != nil && account.status != "" && account.status != "正在检查收件箱…" && account.status != "已连接" {
				return themes.ToneWarning, "连接异常", "进入配置，检查邮箱账户并刷新收件箱。"
			}
		}
	case "plugins":
		if stateString(a.State, "", "pluginError") != "" {
			return themes.ToneWarning, "插件异常", "进入配置，检查插件目录和清单文件。"
		}
		for _, entry := range a.plugins() {
			if stateString(entry, "", "error") != "" {
				return themes.ToneWarning, "插件异常", "进入配置，查看出错的插件并检查文件。"
			}
		}
	}
	if m.onToggle == nil {
		return themes.ToneNeutral, "内置", m.desc
	}
	return themes.ToneSuccess, "已启用", m.desc
}

func (a *App) hubCard60(t *tokens60, m hubModuleSpec, x, y, w float32) {
	const pad = themes.CardPad60
	on := m.isEnabled == nil || m.isEnabled(a)
	available := a.Connected && !a.extensionPending[m.id]
	tone, status, detail := m.status(a, on)
	card60(t, x, y, w, hubCardHeight, themes.RadiusCard60)

	iconTile60(t, m.icon, x+pad, y+14, 34, boolColor(on, t.blue, t.muted))
	nameW := w - 2*pad - 44 - 48
	if tone == themes.ToneWarning || !a.Connected || a.extensionPending[m.id] {
		badgeW := badgeWidth60(status)
		Badge60(t, tone, status, x+w-pad-48-badgeW, y+20)
		nameW -= badgeW + 6
	} else if m.id == "focus" || m.id == "media" && a.hasTrack() {
		detail = status
	}
	heading60(m.name, x+pad+44, y+21, 14, t.text, nameW)
	if m.onToggle != nil {
		toggle60(t, x+w-pad-36, y+19, on, func() {
			if available {
				m.onToggle(a, !on)
			}
		}).Key("hub-switch-" + m.id).Label(m.name).Disabled(!available)
	}

	action := "配置"
	if !on {
		action = "启用"
	}
	canOpen := m.onToggle == nil || available || (m.id == "plugins" && on)
	const actionW float32 = 64
	Button60(t, m.id, x+w-pad-actionW, y+hubCardHeight-42, actionW, 30, action, "", ButtonKindSecondary, canOpen, func() {
		if !on {
			m.onToggle(a, true)
			return
		}
		m.openAction(a)
	}).Key("hub-action-" + m.id).Label(action + m.name)

	ui.Text(detail).Tooltip(detail).Style(style.Position(style.Absolute), style.Left(x+pad), style.Top(y+58), style.Width(w-2*pad-actionW-12),
		style.Font(UIFont), style.FontSize(12), style.FixedLineHeight(18), style.MaxLines(2), style.TextColor(Col(t.secondary)))
}

const hubCardHeight float32 = 104

func (a *App) modulesHubPage(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	const gap = themes.CardGap60
	cursor := y
	if !a.Connected {
		cursor = StatusBanner60(&t, themes.ToneWarning, "", "请启动点屿主程序，连接后即可启停功能和导入插件。", "", x, cursor, w, "", nil) + gap
	}
	filters := []string{"全部", "影音与系统", "效率与桌面", "连接与智能", "健康与生态"}
	const filterH float32 = 38
	var totalFilterW float32 = 6
	var fWidths [5]float32
	for i, name := range filters {
		fWidths[i] = textWidth60(name, 13) + 24
		totalFilterW += fWidths[i]
		if i > 0 {
			totalFilterW += 2
		}
	}
	if totalFilterW <= w {
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(x), style.Top(cursor), style.Width(totalFilterW), style.Height(filterH),
			style.Radius(themes.RadiusInset60), style.Background(Col(t.inset)),
		).IgnoreInput(true)
		fx := x + 3
		for i, name := range filters {
			i, name := i, name
			bw := fWidths[i]
			selected := a.modulesFilter20 == i
			btn := ui.ButtonBase().Key(fmt.Sprintf("mod-hub-filter-%d", i)).Label("筛选 "+name).AccessSelected(selected).Style(
				style.Position(style.Absolute), style.Left(fx), style.Top(cursor+3), style.Width(bw), style.Height(filterH-6),
				style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer), style.Pressed(style.Scale(0.97)), poseOnlySnappy,
			)
			if selected {
				btn.Style(style.Background(Col(t.controlSelected)))
				if t.highContrast {
					btn.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
				} else {
					btn.Style(style.Shadow(style.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha)}))
				}
			} else {
				btn.Style(style.Background(style.Transparent), style.Hover(style.Background(hoverFill60(&t))))
			}
			btn.OnClick(wrapClick(func() {
				a.modulesFilter20 = i
				a.requestRebuild()
			}))
			btn.Children(func() {
				centered60(name, 0, 0, bw, filterH-6, 13, boolColor(selected, t.text, t.secondary), boolWeight(selected, 600, 400)).IgnoreInput(true)
			})
			fx += bw + 2
		}
	} else {
		fx := x
		for i, name := range filters {
			bw := fWidths[i]
			if fx > x && fx+bw > x+w {
				fx = x
				cursor += 42
			}
			tabItem60(&t, fmt.Sprintf("mod-hub-filter-%d", i), "筛选 "+name, name, fx, cursor, bw, 36, a.modulesFilter20 == i, func() {
				a.modulesFilter20 = i
				a.requestRebuild()
			})
			fx += bw + themes.SpaceSM60
		}
	}
	cursor += filterH + themes.SpaceLG60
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
