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

const tabExtensions = 10

var settingsCategories = []settingCategory{
	{"通用与窗口", "settings", []settingSection{
		{4, "启动与窗口", "启动行为、所在城市、快捷键和字体加载。", "开机 开机启动 所在城市 城市 天气 降水 问候 开场动画 托盘 关闭 隐藏 启动页 用机时长 紧凑 字体 选择字体"},
	}},
	{"控制中心外观", "light_mode", []settingSection{
		{0, "主题与背景", "选择明暗主题、动态取色与窗口背景。", "颜色 深色 壁纸 背景 莫奈"},
	}},
	{"灵动岛", "dialpad", []settingSection{
		{128, "尺寸与排版", "调整胶囊大小、歌词字号和音乐卡片排版。", "宽度 歌词 迷你 mini 胶囊"},
		{129, "材质与取色", "设置胶囊和展开卡片的材质与颜色。", "耀光玻璃 亚克力 莫奈 动态取色 透明度"},
		{130, "交互与提示", "调整常驻、悬停、拖动、手势和系统状态提示。", "托盘 位置 教程 cpu 时间 电量 滑动 全屏 自动隐藏 游戏"},
		{131, "光效与动效", "调整光效、形变曲线和圆角。", "动画 高光 过渡"},
		{135, "布局编辑器", "编辑音乐卡片元素，并预览应用到灵动岛的效果。", "播放按钮 自定义 控件 进度条 滑块"},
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
		{8, "计时与待办偏好", "设置锁屏暂停、到期提醒和待办默认颜色。", "专注 番茄钟 颜色"},
	}},
	{"扩展管理", "puzzle", []settingSection{
		{tabExtensions, "扩展管理", "关闭后隐藏扩展入口并停止后台运行。", "插件 AI 额度 邮箱验证 喝水提醒 久坐提醒"},
	}},
	{"效率工具", "widgets", []settingSection{
		{tabShelfClipboardInbox, "暂存架、剪贴板与收件箱", "配置文件暂存架、剪贴板历史与通知收件箱。", "暂存架 文件 拖放 剪贴板 历史 隐私 收件箱 通知 验证码"},
	}},
	{"关于与更新", "download", []settingSection{
		{3, "关于与更新", "查看版本、更新说明，管理更新源与渠道。", "检查更新 OTA 正式版 测试版 Gitee GitCode GitHub"},
	}},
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
	case 246:
		return 9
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
		return a.settingsPanel.returnPage
	}
	return a.Page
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
	if !p.DynamicColor || p.HighContrast {
		syncSchemeFromTokens60(&p.Scheme, &t)
	}
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	// COUI 17 桌面双栏设置页：左侧 208dp 设置分类侧栏（与主界面侧栏等宽对齐），右侧 60dp 单行顶栏 + 24dp 卡片流
	side := couiDesktopSideW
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
			ui.Box(c).Absolute().Left(side).Top(0).Width(w - side).Height(couiDesktopTopH).DragWindow()
			a.settingsSidebar20(c, &t, 0, 0, side, h, category)

			x := side + couiDesktopPadX
			bodyW := max(float32(360), w-x-couiDesktopPadX)
			top := couiDesktopTopH + 6
			heading60(c, group.name, x, 17, 20, t.text, 220)
			gw := textWidth60(group.name, 20)
			label60(c, section.detail, x+gw+14, 22, 12, t.secondary, 400, max(120, bodyW-gw-140)).Clip()
			if len(group.sections) > 1 {
				top = a.settingsSubcategories(c, &t, group.sections, section.tab, x, couiDesktopTopH+2, bodyW) + 12
			}
			bodyBottom := h - 16
			if section.tab == tabExtensions {
				bodyBottom = h - extensionFooterHeight
			}
			ui.Scroll(c).Key("settings-body-" + strconv.Itoa(int(section.tab))).Absolute().Left(x - 3).Top(top).
				Width(bodyW + 14).Height(max(0, bodyBottom-top)).Scrollbars(false).TrackScroll(&state.scroll).
				Label("设置选项").Children(func() {
				ui.Box(c).Width(bodyW + 9).Height(state.bodyHeight).Children(func() {
					height := a.settingsBody(c, &p, section.tab, 3, 5, bodyW) + 16
					if state.bodyHeight != height {
						state.bodyHeight = height
						c.AnimationFrame()
					}
				})
			})
			if section.tab == tabExtensions {
				a.extensionFooter(c, &t, x, bodyBottom, bodyW)
			}
			Button60(c, &t, "关闭设置", w-158, 14, 76, 32, "返回", "", 1, true, a.closeSettings).Label("关闭设置")
			caption60(c, &t, w-68, 16, "minimize", false, func() {
				if a.Win != nil {
					a.Win.Minimize()
				}
			})
			caption60(c, &t, w-42, 16, "close", true, func() {
				if a.Win != nil {
					a.Win.Hide()
				}
			})
		})
	})
}

func (a *App) settingsSidebar20(c *ui.Context, t *tokens60, ox, oy, w, h float32, active int) {
	state := &a.settingsPanel
	heading60(c, "系统设置", ox+18, oy+16, 16, t.text, w-36)
	searchBox := ui.Box(c).Absolute().Left(ox + 14).Top(oy + 48).Width(w - 28).Height(36).Radius(18).
		Background(Col(t.inset)).IgnoreInput(true)
	if t.highContrast {
		searchBox.Border(1, Col(t.border))
	}
	icon60(c, "search", ox+26, oy+58, 15, t.secondary).IgnoreInput(true)
	old := state.query
	ui.TextInputBase(c, &state.query).Absolute().Left(ox+47).Top(oy+57).Width(w-68).Height(19).FixedLineHeight(19).
		Placeholder("搜索设置…").Font(textFamily60("搜索设置")).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).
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
	top := oy + 96
	ui.Scroll(c).Key("settings-navigation").Absolute().Left(ox + 12).Top(top).Width(w - 24).Height(max(60, oy+h-top-14)).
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
	ink, iconInk, weight := t.text, t.secondary, 500
	e := ui.ButtonBase(c).Key(label).Absolute().Left(0).Top(y).Width(w).Height(sidebarItemH60).Radius(sidebarItemH60 / 2).
		Label(label).AccessSelected(selected).Cursor(ui.CursorPointer)
	if selected {
		ink, iconInk, weight = t.blue, t.blue, 600
		e.Background(Col(t.rowActive))
	} else if e.Hovered() {
		e.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	if e.Clicked() {
		action()
	}
	e.Children(func() {
		icon60(c, icon, 14, (sidebarItemH60-16)/2, 16, iconInk).IgnoreInput(true)
		label60(c, name, 38, (sidebarItemH60-18)/2, 14, ink, weight, w-46).IgnoreInput(true)
	})
}

// settingsInlinePage60 将系统设置以非模态方式直接渲染在主内容区，主侧边栏始终保持可见。
func (a *App) settingsInlinePage60(c *ui.Context, x, y, w float32) float32 {
	p := a.Palette
	t := theme60(&p)
	if !p.DynamicColor || p.HighContrast {
		syncSchemeFromTokens60(&p.Scheme, &t)
	}
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]

	// 顶部一级分类标签栏（自动换行，8dp 桌面圆角）
	left := x
	curY := y + 2
	for i, cat := range settingsCategories {
		bw := textWidth60(cat.name, 13) + 24
		if left > x && left+bw > x+w {
			left, curY = x, curY+36
		}
		selected := i == category
		tab := cat.sections[0].tab
		btn := ui.ButtonBase(c).Key("settings-inline-cat-" + strconv.Itoa(i)).Absolute().Left(left).Top(curY).
			Width(bw).Height(30).Radius(8).Label("设置分类 " + cat.name).AccessSelected(selected).Cursor(ui.CursorPointer)
		if selected {
			btn.Background(Col(t.rowActive))
		} else if btn.Hovered() {
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		} else {
			btn.Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
		}
		if btn.Clicked() && !selected {
			a.openSettings(tab)
		}
		ink, weight := t.secondary, 500
		if selected {
			ink, weight = t.blue, 600
		}
		btn.Children(func() {
			centered60(c, cat.name, 0, 0, bw, 30, 13, ink, weight).IgnoreInput(true)
		})
		left += bw + 8
	}
	curY += 42

	if len(group.sections) > 1 {
		curY = a.settingsSubcategories(c, &t, group.sections, section.tab, x, curY, w) + 12
	}
	endY := a.settingsBody(c, &p, section.tab, x, curY, w)
	if section.tab == tabExtensions {
		a.extensionFooter(c, &t, x, endY+12, w)
		endY += extensionFooterHeight + 12
	}
	return endY + 12
}

func (a *App) settingsSubcategories(c *ui.Context, t *tokens60, sections []settingSection, active uint8, x, y, w float32) float32 {
	left := x
	for _, section := range sections {
		bw := textWidth60(section.name, 13) + 24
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
		left += bw + 8
	}
	return y + 30
}

func (a *App) settingsBody(c *ui.Context, p *Palette, tab uint8, x, y, w float32) float32 {
	switch {
	case tab == tabExtensions:
		return a.extensionSettings(c, p, x, y, w)
	case tab == tabShelfClipboardInbox:
		return a.shelfClipboardInboxSettings(c, p, x, y, w)
	case tab == TabLayoutEditor:
		return a.musicLayoutEditor(c, p, x, y, w)
	case tab >= TabIslandFirst && tab <= TabIslandLast:
		return a.islandSettingsBody(c, p, x, y, w, tab-TabIslandFirst)
	default:
		return a.leafSettingsBody(c, p, x, y, w, tab)
	}
}

func settingCard(c *ui.Context, x, y, w, h float32, ink uint32) ui.Element {
	// Quiet Desktop Craft 桌面设置卡片：12dp 圆角 + 极细轮廓线
	card := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(12).
		Background(Col(ink))
	if c.Preferences().HighContrast {
		card.Border(1, c.Theme().Border)
	} else {
		if c.Theme().Dark {
			card.Border(1, AlphaCol(0xFFFFFF, 0.08))
		} else {
			card.Border(1, AlphaCol(0x000000, 0.07))
			card.Shadow(0, 1, 4, 0, AlphaCol(0x000000, 0.03))
		}
	}
	return card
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
