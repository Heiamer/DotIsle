package ui

import "dotisle/settings/themes"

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
	generalHotkeys60
)

func (a *App) revealGeneralSearch60(query string) {
	switch {
	case containsFold("所在城市 天气 降水 降雪 用机时长", query):
		a.general60.dailyOpen = true
		a.settingsPanel.generalTarget = generalDaily60
	case containsFold("紧凑尺寸 恢复尺寸 字体加载 选择字体", query):
		a.settingsPanel.generalTarget = generalIsland60
	case containsFold("全局快捷键 快捷键 热键 剪贴板 暂存架 专注计时 快速入会 AI 会话", query):
		a.settingsPanel.generalTarget = generalHotkeys60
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
	label := "展开" + title
	if *open {
		label = "收起" + title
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
	y = SectionHeader60(&t, "启动与窗口", "", x, y, w)
	rows := []leafToggleRow{
		{"开机启动", "登录 Windows 后驻留托盘。", "AutoStart", false},
		{"设置开场动画", "打开控制中心时播放动画，点击可跳过。", "StartupSignatureEnabled", true},
		{"开机问候", "启动时显示昨日用机时长和今日天气。", "StartupGreetingEnabled", true},
	}
	card60(&t, x, y, w, float32(len(rows))*themes.RowHeight56+generalChoiceH60(w, 5)+generalChoiceH60(w, 3), themes.RadiusCard60)
	for _, row := range rows {
		on := a.leafBool(row.key, row.def)
		y = generalToggle60(&t, x, y, w, row.title, row.detail, row.key, on, true, func() { a.pushNative(row.key, !on) })
	}
	startPage := a.leafString("ControlCenterStartPage", "overview")
	if startPage == "todos" || startPage == "focus" {
		startPage = "timers"
	}
	y = generalChoice60(&t, x, y, w, "控制中心打开页面", [][2]string{{"概览", "overview"}, {"灵动岛", "island"}, {"专注与待办", "timers"}, {"桌面组件", "widgets"}, {"通用设置", "settings"}}, startPage, true, func(value string) { a.pushNative("ControlCenterStartPage", value) })
	y = generalChoice60(&t, x, y, w, "界面主题", [][2]string{{"跟随系统", "System"}, {"浅色", "Light"}, {"深色", "Dark"}}, a.leafString("SettingsTheme", "System"), false, setTheme) + gap + 6
	y = SectionHeader60(&t, "快速提醒", "", x, y, w)
	card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	canQuick := a.Connected || a.onCommand != nil
	quickDetail := "输入提醒内容和时间。"
	if !canQuick {
		quickDetail = "连接灵动岛后可解析并创建一句话提醒。"
	}
	y = generalAction60(&t, x, y, w, "一句话提醒", quickDetail, "一句话创建提醒", ButtonKindSecondary, canQuick, a.openQuickReminder) + gap
	hotkey := a.leafString("QuickReminderHotkey", "")
	if hotkey == "" {
		hotkey = "尚未设置"
	}
	y = a.leafEditRow(p, x, y, w, "QuickReminderHotkey", "全局快捷键", hotkey, "修改快捷键", "例如 Ctrl+Alt+R · 留空关闭")
	a.revealGeneral60(generalHotkeys60, y+6)
	y = a.islandHotkeysSection60(&t, x, y+6, w)
	y = SectionHeader60(&t, "高级设置", "", x, y+6, w)
	a.revealGeneral60(generalDaily60, y)
	y = a.generalDisclosure60(&t, x, y, w, "天气与日常", "所在城市、降水提醒与用机时长", &a.general60.dailyOpen, generalDaily60)
	if a.general60.dailyOpen {
		card60(&t, x, y, w, 3*themes.RowHeight56, themes.RadiusCard60)
		city := a.configuredWeatherCity()
		if city == "" {
			city = "定位后确认，或手动选择天气城市。"
		}
		y = generalAction60(&t, x, y, w, "所在城市", city, "设置城市", ButtonKindSecondary, true, func() {
			a.cityPromptAsked = true
			a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
			a.Refresh()
		})
		alerts := a.leafBool("WeatherAlertsEnabled", true)
		y = generalToggle60(&t, x, y, w, "降水与降雪提醒", "预计提前约两小时提醒，精度取决于天气数据。", "WeatherAlertsEnabled", alerts, true, func() { a.pushNative("WeatherAlertsEnabled", !alerts) })
		y = generalAction60(&t, x, y, w, "用机时长", "本机累计，锁屏、休眠或连续 5 分钟无操作时暂停。", "查看概览", ButtonKindSecondary, true, func() { a.navigate(PageOverview60) }) + gap
	}
	a.revealGeneral60(generalIsland60, y)
	// 灵动岛字体与紧凑尺寸设置已统一归位至「灵动岛」主页面，通用设置保持纯净系统选项
	a.checkPendingBackupRecovery()
	a.revealGeneral60(generalBackup60, y)
	detail := "导出配置、导入恢复与恢复出厂设置"
	if a.backup.statusText != "" {
		detail = a.backup.statusText
	}
	y = a.generalDisclosure60(&t, x, y, w, "备份与恢复", detail, &a.general60.backupOpen, generalBackup60)
	if a.general60.backupOpen {
		switch {
		case a.backup.busy:
			y = StatusBanner60(&t, themes.ToneNeutral, "", "正在处理备份操作，请等待完成。", "", x, y, w, "", nil)
		case !a.Connected && a.onCommand == nil:
			y = StatusBanner60(&t, themes.ToneWarning, "", "请启动点屿主程序，连接后可导出、导入或恢复出厂设置。", "", x, y, w, "", nil)
		}
		y = a.backupSettingsSection(p, x, y, w)
	}
	return y
}
