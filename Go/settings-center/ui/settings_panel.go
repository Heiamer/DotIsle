package ui

import (
	"slices"
	"strconv"
	"strings"

	"github.com/egoist/mygo/ui"
)

// Settings navigation is deliberately two levels. Single-page categories skip
// the subcategory strip. Legacy IPC destinations map to a real leaf on entry.
type settingSection struct {
	tab                uint8
	name, detail, tags string
}

type settingCategory struct {
	name, icon string
	sections   []settingSection
}

const (
	tabExtensions       = 10
	tabWeatherDaily     = 11
	tabHotkeysReminders = 12
)

var settingsCategories = []settingCategory{
	{"通用与窗口", "settings", []settingSection{
		{4, "启动与窗口", "启动行为、开场动画、默认启动页与紧凑尺寸。", "开机 开机启动 问候 开场动画 托盘 关闭 隐藏 启动页 紧凑"},
		{tabWeatherDaily, "天气与日常", "所在城市、降水降雪提醒与本机用机时长。", "所在城市 城市 天气 降水 降雪 用机时长"},
		{tabHotkeysReminders, "快捷键与提醒", "一句话快速提醒与全局快捷键设置。", "提醒 快捷键 全局 展开 隐藏 切换"},
	}},
	{"控制中心外观", "light_mode", []settingSection{
		{0, "主题与背景", "选择明暗主题、动态取色与窗口背景。", "颜色 深色 浅色 壁纸 背景 莫奈"},
	}},
	{"音乐与歌词", "music_note", []settingSection{
		{132, "播放器与同步", "选择媒体来源，调整同步偏移。", "浏览器 媒体源 播放器 歌词延时"},
		{1, "歌词与本地文件", "设置翻译、高亮和本地歌词匹配。", "翻译 逐字 歌词路径 歌词柔光 LRC"},
	}},
	{"通知与提醒", "volume_up", []settingSection{
		{2, "应用通知", "配置通知的接收、筛选与历史保留。", "微信 QQ 屏蔽 暂停 允许列表 清理"},
		{5, "设备连接", "设置耳机、手柄等设备的连接提醒。", "蓝牙 电量 键盘 鼠标"},
		{6, "提醒音效", "为通知、计时和设备连接选择提示音。", "声音 音量 铃声"},
		{7, "按应用提醒", "管理进入应用和使用时长规则。", "提醒规则 应用规则 限时"},
	}},
	{"计时与待办", "timer", []settingSection{
		{8, "计时、待办与剪贴板", "设置锁屏暂停、到期提醒、待办默认颜色与剪贴板历史。", "专注 番茄钟 颜色 剪贴板 快捷键 隐私 置顶 历史"},
	}},
	{"扩展管理", "puzzle", []settingSection{
		{tabExtensions, "扩展管理", "关闭后隐藏扩展入口并停止后台运行。", "插件 AI 额度 邮箱验证 喝水提醒 久坐提醒"},
	}},
	{"关于与更新", "download", []settingSection{
		{3, "关于与更新", "查看版本、更新说明，管理更新源与渠道，导出诊断包与反馈问题。", "检查更新 OTA 正式版 测试版 Gitee GitCode GitHub 诊断 日志 错误 反馈 问题 文档 数据目录"},
	}},
}

// islandSectionForTab maps legacy IPC island settings tabs to their new
// top-level PageIsland60 section index.
func islandSectionForTab(tab uint8) (int, bool) {
	switch tab {
	case 240:
		return islandSectionOverview, true
	case 128, 129, TabLayoutEditor:
		return islandSectionAppearance, true
	case 130:
		return islandSectionInteraction, true
	case 131:
		return islandSectionMotion, true
	}
	return 0, false
}

func settingLeaf(tab uint8) uint8 {
	switch tab {
	case TabRoot, 244:
		return 4
	case 240:
		return 128
	case 241:
		return 132
	case 242:
		return 2
	case 243:
		return 8
	case 245:
		return 3
	}
	return tab
}

func settingLocation(tab uint8) (int, settingSection) {
	for i, category := range settingsCategories {
		for _, section := range category.sections {
			if section.tab == tab {
				return i, section
			}
		}
	}
	return 0, settingsCategories[0].sections[0]
}

func searchSettings(query string, matches []uint8) []uint8 {
	for _, category := range settingsCategories {
		for _, section := range category.sections {
			haystack := category.name + " " + section.name + " " + section.detail + " " + section.tags
			if containsFold(haystack, query) {
				matches = append(matches, section.tab)
			}
		}
	}
	return matches
}

func (a *App) searchSettings(query string, matches []uint8) []uint8 {
	matches = searchSettings(query, matches)
	if a.extensionEnabled(PageWidgets) && containsFold("小组件系统 桌面组件 概览组件 widgets", query) && !slices.Contains(matches, tabExtensions) {
		matches = append(matches, tabExtensions)
	}
	return matches
}

type settingsPanelState struct {
	returnPage        int
	query             string
	navScroll, scroll ui.ScrollState
	bodyHeight        float32
}

func (a *App) centerPage() int {
	if a.Page == PageSettings {
		if a.Shell60 {
			return PageSettings
		}
		return a.settingsPanel.returnPage
	}
	return a.Page
}

func (a *App) settingsPalette60() Palette {
	p := a.Palette
	t := theme60(&p)
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	return p
}

// settingsInline60 renders System Settings directly inside content60 so the
// primary sidebar60 remains visible without a full-screen dialog overlay.
func (a *App) settingsInline60(c *ui.Context, t *tokens60, w, h float32) {
	p := a.settingsPalette60()
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]

	navW := min(float32(196), max(float32(160), w*0.24))
	card60(c, t, 0, 0, navW, h, 14)
	a.settingsInlineNav60(c, t, navW, h, category)

	x := navW + 20
	bodyW := max(float32(240), w-x)
	top := float32(4)
	heading60(c, group.name, x, top, 16, t.text, bodyW)
	label60(c, section.detail, x, top+26, 12, t.secondary, 400, bodyW)
	top += 50
	if len(group.sections) > 1 {
		top = a.settingsSubcategories(c, t, group.sections, section.tab, x, top, bodyW) + 12
	}
	bodyBottom := h
	if section.tab == tabExtensions {
		bodyBottom = h - extensionFooterHeight
	}
	ui.Scroll(c).Key("settings-body-" + strconv.Itoa(int(section.tab))).Absolute().Left(x - 3).Top(top).
		Width(bodyW + 6).Height(max(0, bodyBottom-top)).Scrollbars(false).TrackScroll(&state.scroll).
		Label("设置选项").Children(func() {
		ui.Box(c).Width(bodyW + 6).Height(state.bodyHeight).Children(func() {
			height := a.settingsBody(c, &p, section.tab, 3, 4, bodyW-6) + 16
			if state.bodyHeight != height {
				state.bodyHeight = height
				c.AnimationFrame()
			}
		})
	})
	if section.tab == tabExtensions {
		a.extensionFooter(c, t, x, bodyBottom, bodyW)
	}
}

func (a *App) settingsInlineNav60(c *ui.Context, t *tokens60, w, h float32, active int) {
	state := &a.settingsPanel
	ui.Box(c).Absolute().Left(10).Top(12).Width(w-20).Height(32).Radius(8).
		Background(Col(t.inset)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).IgnoreInput(true)
	icon60(c, "search", 19, 20, 15, t.secondary).IgnoreInput(true)
	old := state.query
	ui.TextInputBase(c, &state.query).Absolute().Left(40).Top(19).Width(w-56).Height(19).FixedLineHeight(19).
		Placeholder("搜索设置").Font(textFamily60("搜索设置")).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).
		Border(0, ui.Transparent).Label("搜索设置").OnTextKey(func(k ui.TextKey) bool {
		if k.Mods != 0 || k.Key != ui.KeyEnter {
			return false
		}
		query := strings.TrimSpace(k.Text())
		if matches := a.searchSettings(query, nil); query != "" && len(matches) != 0 {
			a.openSettings(matches[0])
			return true
		}
		return false
	})
	if old != state.query {
		state.navScroll = ui.ScrollState{}
	}
	query := strings.TrimSpace(state.query)
	const top = float32(56)
	ui.Scroll(c).Key("settings-navigation").Absolute().Left(10).Top(top).Width(w - 20).Height(max(0, h-top-10)).
		Scrollbars(false).TrackScroll(&state.navScroll).Label("设置分类").Children(func() {
		if query == "" {
			ui.Box(c).Width(w - 20).Height(float32(len(settingsCategories)) * sidebarPitch60).Children(func() {
				for i, category := range settingsCategories {
					tab := category.sections[0].tab
					a.settingsNavItem(c, t, "设置分类 "+category.name, category.name, category.icon, w-20, float32(i)*sidebarPitch60, i == active, func() {
						if i != active {
							a.openSettings(tab)
						}
					})
				}
			})
			return
		}
		var buffer [24]uint8
		matches := a.searchSettings(query, buffer[:0])
		if len(matches) == 0 {
			label60(c, "没有匹配的设置", 6, 6, 13, t.secondary, 400, w-32)
			return
		}
		ui.Box(c).Width(w - 20).Height(float32(len(matches)) * sidebarPitch60).Children(func() {
			for i, tab := range matches {
				category, section := settingLocation(tab)
				a.settingsNavItem(c, t, "设置搜索结果 "+section.name, section.name, settingsCategories[category].icon,
					w-20, float32(i)*sidebarPitch60, false, func() { a.openSettings(tab) })
			}
		})
	})
}

func (a *App) closeSettings() {
	if a.Page == PageSettings {
		a.navigate(a.settingsPanel.returnPage)
	}
}

func (a *App) settingsPanelView(c *ui.Context, w, h float32) {
	if a.Page != PageSettings {
		return
	}
	p := a.Palette
	t := theme60(&p)
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	side := min(sidebarW60, max(float32(164), w*.24))
	ui.Overlay(c, func() {
		back := ui.Box(c).Key("settings-overlay").Absolute().Fill().Modal().Role(ui.RoleDialog).
			Label("点屿设置面板").Background(Col(t.canvas))
		if back.OverlayShortcut(0, ui.KeyEscape) {
			a.closeSettings()
			c.AnimationFrame()
			return
		}
		back.Children(func() {
			ui.Box(c).Absolute().Left(0).Top(0).Width(side).Height(h).Background(Col(t.sidebar)).IgnoreInput(true)
			ui.Box(c).Absolute().Left(side - 1).Top(0).Width(1).Height(h).IgnoreInput(true).
				Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))
			ui.Box(c).Absolute().Left(side).Top(0).Width(w - side).Height(48).DragWindow()
			a.settingsSidebar(c, &t, side, h, category)
			x := side + 26
			bodyW, top := w-x-26, float32(84)
			heading60(c, group.name, x, 23, 17, t.text, bodyW-100)
			label60(c, section.detail, x, 53, 12, t.secondary, 400, bodyW)
			if len(group.sections) > 1 {
				top = a.settingsSubcategories(c, &t, group.sections, section.tab, x, top, bodyW) + 12
			}
			bodyBottom := h - 20
			if section.tab == tabExtensions {
				bodyBottom = h - extensionFooterHeight
			}
			ui.Scroll(c).Key("settings-body-" + strconv.Itoa(int(section.tab))).Absolute().Left(x - 3).Top(top).
				Width(bodyW + 14).Height(max(0, bodyBottom-top)).Scrollbars(false).TrackScroll(&state.scroll).
				Label("设置选项").Children(func() {
				ui.Box(c).Width(bodyW + 9).Height(state.bodyHeight).Children(func() {
					height := a.settingsBody(c, &p, section.tab, 3, 5, bodyW) + 12
					if state.bodyHeight != height {
						state.bodyHeight = height
						c.AnimationFrame()
					}
				})
			})
			if section.tab == tabExtensions {
				a.extensionFooter(c, &t, x, bodyBottom, bodyW)
			}
			Button60(c, &t, "关闭设置", w-106, 17, 80, 30, "返回", "", 3, true, a.closeSettings).Label("关闭设置")
		})
	})
}

func (a *App) settingsSidebar(c *ui.Context, t *tokens60, w, h float32, active int) {
	state := &a.settingsPanel
	icon60(c, "settings", 21, 22, 17, t.blue).IgnoreInput(true)
	heading60(c, "系统设置", 48, 23, 13, t.text, w-62)
	ui.Box(c).Absolute().Left(13).Top(54).Width(w-26).Height(32).Radius(8).
		Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).IgnoreInput(true)
	icon60(c, "search", 23, 62, 16, t.secondary).IgnoreInput(true)
	old := state.query
	ui.TextInputBase(c, &state.query).Absolute().Left(45).Top(61).Width(w-62).Height(19).FixedLineHeight(19).
		Placeholder("搜索设置").Font(textFamily60("搜索设置")).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).
		Border(0, ui.Transparent).Label("搜索设置").OnTextKey(func(k ui.TextKey) bool {
		if k.Mods != 0 || k.Key != ui.KeyEnter {
			return false
		}
		query := strings.TrimSpace(k.Text())
		if matches := a.searchSettings(query, nil); query != "" && len(matches) != 0 {
			a.openSettings(matches[0])
			return true
		}
		return false
	})
	if old != state.query {
		state.navScroll = ui.ScrollState{}
	}
	query := strings.TrimSpace(state.query)
	const top = float32(102)
	ui.Scroll(c).Key("settings-navigation").Absolute().Left(12).Top(top).Width(w - 24).Height(h - top - 19).
		Scrollbars(false).TrackScroll(&state.navScroll).Label("设置分类").Children(func() {
		if query == "" {
			ui.Box(c).Width(w - 24).Height(float32(len(settingsCategories)) * sidebarPitch60).Children(func() {
				for i, category := range settingsCategories {
					tab := category.sections[0].tab
					a.settingsNavItem(c, t, "设置分类 "+category.name, category.name, category.icon, w-24, float32(i)*sidebarPitch60, i == active, func() {
						if i != active {
							a.openSettings(tab)
						}
					})
				}
			})
			return
		}
		var buffer [24]uint8
		matches := a.searchSettings(query, buffer[:0])
		if len(matches) == 0 {
			label60(c, "没有匹配的设置", 6, 6, 13, t.secondary, 400, w-36)
			return
		}
		ui.Box(c).Width(w - 24).Height(float32(len(matches)) * sidebarPitch60).Children(func() {
			for i, tab := range matches {
				category, section := settingLocation(tab)
				a.settingsNavItem(c, t, "设置搜索结果 "+section.name, section.name, settingsCategories[category].icon,
					w-24, float32(i)*sidebarPitch60, false, func() { a.openSettings(tab) })
			}
		})
	})
}

func (a *App) settingsNavItem(c *ui.Context, t *tokens60, label, name, icon string, w, y float32, selected bool, action func()) {
	ink, weight := t.text, 500
	e := ui.ButtonBase(c).Key(label).Absolute().Left(0).Top(y).Width(w).Height(sidebarItemH60).Radius(8).
		Label(label).AccessSelected(selected).Cursor(ui.CursorPointer)
	if selected {
		ink, weight = t.blue, 600
		if t.dark {
			e.Background(Col(t.control))
		} else {
			e.Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
		}
	} else if e.Hovered() {
		e.Background(Col(t.hover))
	}
	if e.Clicked() {
		action()
	}
	e.Children(func() {
		icon60(c, icon, 12, (sidebarItemH60-15)/2, 15, ink).IgnoreInput(true)
		label60(c, name, 34, 6, 14, ink, weight, w-42).IgnoreInput(true)
	})
}

func (a *App) settingsSubcategories(c *ui.Context, t *tokens60, sections []settingSection, active uint8, x, y, w float32) float32 {
	left := x
	for _, section := range sections {
		bw := textWidth60(section.name, 13) + 22
		if left > x && left+bw > x+w {
			left, y = x, y+36
		}
		selected := section.tab == active
		e := ui.ButtonBase(c).Key("settings-section-" + strconv.Itoa(int(section.tab))).Absolute().Left(left).Top(y).
			Width(bw).Height(30).Radius(8).Label("设置分组 " + section.name).AccessSelected(selected).
			Cursor(ui.CursorPointer)
		base, ink, weight := t.inset, t.secondary, 500
		if selected {
			base, ink, weight = t.rowActive, t.blue, 600
		} else if e.Hovered() {
			base = t.hover
		}
		e.Background(Col(base))
		if e.Clicked() {
			a.openSettings(section.tab)
		}
		e.Children(func() { centered60(c, section.name, 0, 0, bw, 30, 13, ink, weight).IgnoreInput(true) })
		left += bw + 6
	}
	return y + 30
}

func (a *App) settingsBody(c *ui.Context, p *Palette, tab uint8, x, y, w float32) float32 {
	switch {
	case tab == tabExtensions:
		return a.extensionSettings(c, p, x, y, w)
	case tab == TabLayoutEditor:
		return a.musicLayoutEditor(c, p, x, y, w)
	case tab >= TabIslandFirst && tab <= TabIslandLast:
		return a.islandSettingsBody(c, p, x, y, w, tab-TabIslandFirst)
	default:
		return a.leafSettingsBody(c, p, x, y, w, tab)
	}
}

func settingCard(c *ui.Context, x, y, w, h float32, ink uint32) ui.Element {
	border := AlphaCol(0, .08)
	if c.Theme().Dark {
		border = AlphaCol(0xFFFFFF, .08)
	}
	if c.Preferences().HighContrast {
		border = c.Theme().Border
	}
	return ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(14).
		Background(Col(ink)).Border(1, border)
}

func settingSeparator(c *ui.Context, p *Palette, x, y, w float32) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(1).Background(AlphaCol(p.Scheme.OnSurface, .09)).IgnoreInput(true)
}

const settingToggleH float32 = 58

func settingToggleRow(c *ui.Context, p *Palette, label, title, detail string, x, y, w float32, on bool, toggle func()) {
	if detail == "" {
		Label(c, title, x, y+(settingToggleH-LineHeight(14))/2, 14, p.Scheme.OnSurface, false, w-66)
	} else {
		Label(c, title, x, y+10, 14, p.Scheme.OnSurface, false, w-66)
		Label(c, detail, x, y+31, 12, p.Scheme.OnSurfaceVariant, false, w-66)
	}
	t := theme60(p)
	toggle60(c, &t, x+w-51, y+(settingToggleH-24)/2, on, toggle).Label(label)
}
