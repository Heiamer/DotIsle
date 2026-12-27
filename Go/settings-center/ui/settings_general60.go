package ui

import "dotisle/settings/themes"

// Disclosures belong to the window. The one-shot scroll target belongs to
// settingsPanelState, which is cleared when navigation leaves settings.
type generalSettingsState60 struct {
	moreOpen, dailyOpen, backupOpen bool
}

type generalTarget60 uint8

const (
	generalDaily60 generalTarget60 = iota + 1
	generalIsland60
	generalBackup60
)

func (a *App) revealGeneralSearch60(query string) {
	switch {
	case containsFold("所在城市 天气 降水 降雪 用机时长", query):
		a.general60.dailyOpen = true
		a.settingsPanel.generalTarget = generalDaily60
	case containsFold("紧凑尺寸 恢复尺寸 字体加载 选择字体", query):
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

func (a *App) settingsCategories60(t *tokens60, active int, x, y, w float32) float32 {
	left := x
	rule60(t, x, y+36, w)
	chip := func(text, label string, selected bool, action func()) {
		bw := textWidth60(text, 14) + 24
		if left > x && left+bw > x+w {
			left, y = x, y+44
			rule60(t, x, y+36, w)
		}
		tabItem60(t, label, label, text, left, y, bw, 36, selected, action)
		left += bw + 8
	}
	category := func(idx int, title string) {
		cat := settingsCategories[idx]
		chip(title, "设置分类 "+cat.name, idx == active, func() {
			if idx != active {
				a.openSettings(cat.sections[0].tab)
			}
		})
	}
	primary := func(tab uint8) bool { return tab == 4 || tab == 0 || tab == tabShelfClipboardInbox || tab == 3 }
	for _, tab := range []uint8{4, 0, tabShelfClipboardInbox, 3} {
		idx, _ := settingLocation(tab)
		name := settingsCategories[idx].name
		if tab == tabShelfClipboardInbox {
			name = "隐私与效率工具"
		}
		category(idx, name)
	}
	secondary := !primary(settingsCategories[active].sections[0].tab)
	expanded := a.general60.moreOpen || secondary
	title := "更多设置 ＋"
	if expanded {
		title = "收起更多设置"
	}
	chip(title, "更多设置", expanded, func() {
		a.general60.moreOpen = !expanded
		if secondary {
			a.openSettings(4)
		}
	})
	if expanded {
		left, y = x, y+44
		rule60(t, x, y+36, w)
		for i, cat := range settingsCategories {
			if !primary(cat.sections[0].tab) {
				category(i, cat.name)
			}
		}
	}
	return y + 36 + themes.CardGap60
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

func generalChoice60(t *tokens60, x, y, w float32, title string, options [][2]string, current string, pick func(string)) float32 {
	const pad = themes.CardPad60
	labels := make([]string, len(options))
	selected := -1
	for i, opt := range options {
		labels[i] = opt[0]
		if opt[1] == current {
			selected = i
		}
	}
	if selected < 0 {
		selected = 0
	}
	// Keep choice labels near their controls instead of stretching each
	// segment across a third of the entire window.
	width := min(w-2*pad-164, float32(len(labels))*96)
	if width >= float32(len(labels))*68 {
		card60(t, x, y, w, 64, themes.RadiusCard60)
		heading60(title, x+pad, y+21, 14, t.text, w-2*pad-width-12)
		segmented60(t, labels, x+w-pad-width, y+14, width, 36, selected, func(i int) { pick(options[i][1]) })
		return y + 64 + themes.CardGap60
	}
	card60(t, x, y, w, 92, themes.RadiusCard60)
	heading60(title, x+pad, y+12, 14, t.text, w-2*pad)
	segmented60(t, labels, x+pad, y+40, w-2*pad, 36, selected, func(i int) { pick(options[i][1]) })
	return y + 92 + themes.CardGap60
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
	card60(&t, x, y, w, float32(len(rows))*themes.RowHeight56, themes.RadiusCard60)
	for i, row := range rows {
		on := a.leafBool(row.key, row.def)
		y = generalToggle60(&t, x, y, w, row.title, row.detail, row.key, on, i < len(rows)-1, func() { a.pushNative(row.key, !on) })
	}
	y = generalChoice60(&t, x, y+gap, w, "控制中心打开页面", [][2]string{{"概览", "overview"}, {"灵动岛", "island"}, {"计时", "timers"}, {"待办", "todos"}, {"设置", "settings"}}, a.leafString("ControlCenterStartPage", "overview"), func(value string) { a.pushNative("ControlCenterStartPage", value) })
	y = generalChoice60(&t, x, y, w, "界面主题", [][2]string{{"跟随系统", "System"}, {"浅色", "Light"}, {"深色", "Dark"}}, a.leafString("SettingsTheme", "System"), setTheme)
	card60(&t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	y = generalAction60(&t, x, y, w, "快速提醒", "输入提醒内容和时间。", "一句话创建提醒", ButtonKindSecondary, true, a.openQuickReminder) + gap
	hotkey := a.leafString("QuickReminderHotkey", "")
	if hotkey == "" {
		hotkey = "尚未设置"
	}
	y = a.leafEditRow(p, x, y, w, "QuickReminderHotkey", "全局快捷键", hotkey, "修改快捷键", "例如 Ctrl+Alt+R · 留空关闭")
	y = SectionHeader60(&t, "高级设置", "", x, y, w)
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
	card60(&t, x, y, w, 2*themes.RowHeight56, themes.RadiusCard60)
	y = generalAction60(&t, x, y, w, "紧凑尺寸", "恢复灵动岛的宽度、字号与固定位置。", "恢复尺寸", ButtonKindSecondary, true, func() { a.command("resetAppearance", nil) })
	family := a.leafString("IslandFontFamily", "")
	if family == "" {
		family = "默认字体"
	}
	if !a.Connected {
		family += " · 连接主程序后可更换"
	}
	y = generalAction60(&t, x, y, w, "灵动岛字体", family, "选择字体", ButtonKindPrimary, a.Connected, a.openFontPicker) + gap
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
