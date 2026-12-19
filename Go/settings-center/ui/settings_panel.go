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
		{8, "计时、待办与剪贴板", "设置锁屏暂停、到期提醒、待办默认颜色与剪贴板历史。", "专注 番茄钟 颜色 剪贴板 快捷键 隐私 置顶 历史"},
	}},
	{"扩展管理", "puzzle", []settingSection{
		{tabExtensions, "扩展管理", "关闭后隐藏扩展入口并停止后台运行。", "插件 AI 额度 邮箱验证 喝水提醒 久坐提醒"},
	}},
	{"关于与更新", "download", []settingSection{
		{3, "关于与更新", "查看版本、更新说明，管理更新源与渠道，导出诊断包与反馈问题。", "检查更新 OTA 正式版 测试版 Gitee GitCode GitHub 诊断 日志 错误 反馈 问题 文档 数据目录"},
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
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	ts := textScale(c)
	side := min(sidebarWidth60(c, w), max(float32(148), w*.30))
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
			ui.Box(c).Absolute().Left(side).Top(0).Width(max(float32(80), w-side)).Height(48).DragWindow()
			a.settingsSidebar(c, &t, side, h, category)
			x := side + 26
			bodyW := max(float32(200), w-x-26)
			subY := float32(53)
			top := float32(84)
			if ts > 1.01 {
				subY = 23 + LineHeight(17*ts) + 6
				top = subY + LineHeight(12*ts) + 14
			}
			heading60(c, group.name, x, 23, 17, t.text, max(float32(100), bodyW-100*ts))
			label60(c, section.detail, x, subY, 12, t.secondary, 400, bodyW)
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
			closeW := max(float32(80), textWidth60("返回", 13*ts)+36)
			Button60(c, &t, "关闭设置", w-closeW-26, 17, closeW, 30, "返回", "", 3, true, a.closeSettings).Label("关闭设置")
		})
	})
}

func (a *App) settingsSidebar(c *ui.Context, t *tokens60, w, h float32, active int) {
	ts := textScale(c)
	pitch := sidebarPitch60Scaled(c)
	state := &a.settingsPanel
	icon60(c, "settings", 21, 22, 17, t.blue).IgnoreInput(true)
	heading60(c, "系统设置", 48, 23, 13, t.text, max(float32(60), w-62))
	searchH := max(float32(32), LineHeight(13*ts)+12)
	searchY := float32(54)
	if ts > 1.01 {
		searchY = max(searchY, 23+LineHeight(13*ts)+10)
	}
	ui.Box(c).Absolute().Left(13).Top(searchY).Width(w-26).Height(searchH).Radius(8).
		Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).IgnoreInput(true)
	icon60(c, "search", 23, searchY+(searchH-16)/2, 16, t.secondary).IgnoreInput(true)
	old := state.query
	inputH := max(float32(19), LineHeight(13*ts))
	ui.TextInputBase(c, &state.query).Absolute().Left(45).Top(searchY+(searchH-inputH)/2).Width(max(float32(60), w-62)).Height(inputH).FixedLineHeight(inputH).
		Placeholder("搜索设置").Font(textFamily60("搜索设置")).FontSize(13*ts).TextColor(Col(t.text)).Background(ui.Transparent).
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
	top := searchY + searchH + 16
	ui.Scroll(c).Key("settings-navigation").Absolute().Left(12).Top(top).Width(w - 24).Height(max(float32(40), h-top-19)).
		Scrollbars(false).TrackScroll(&state.navScroll).Label("设置分类").Children(func() {
		if query == "" {
			ui.Box(c).Width(w - 24).Height(float32(len(settingsCategories)) * pitch).Children(func() {
				for i, category := range settingsCategories {
					tab := category.sections[0].tab
					a.settingsNavItem(c, t, "设置分类 "+category.name, category.name, category.icon, w-24, float32(i)*pitch, i == active, func() {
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
		ui.Box(c).Width(w - 24).Height(float32(len(matches)) * pitch).Children(func() {
			for i, tab := range matches {
				category, section := settingLocation(tab)
				a.settingsNavItem(c, t, "设置搜索结果 "+section.name, section.name, settingsCategories[category].icon,
					w-24, float32(i)*pitch, false, func() { a.openSettings(tab) })
			}
		})
	})
}

func (a *App) settingsNavItem(c *ui.Context, t *tokens60, label, name, icon string, w, y float32, selected bool, action func()) {
	ts := textScale(c)
	itemH := sidebarItemHeight60(c)
	ink, weight := t.text, 500
	e := ui.ButtonBase(c).Key(label).Absolute().Left(0).Top(y).Width(w).Height(itemH).Radius(8).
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
		icon60(c, icon, 12, (itemH-15)/2, 15, ink).IgnoreInput(true)
		labelY := max(float32(4), (itemH-LineHeight(14*ts))/2)
		label60(c, name, 34, labelY, 14, ink, weight, max(float32(60), w-42)).IgnoreInput(true)
	})
}

func (a *App) settingsSubcategories(c *ui.Context, t *tokens60, sections []settingSection, active uint8, x, y, w float32) float32 {
	ts := textScale(c)
	pillH := max(float32(30), LineHeight(13*ts)+10)
	left := x
	for _, section := range sections {
		bw := min(w, textWidth60(section.name, 13*ts)+22)
		if left > x && left+bw > x+w {
			left, y = x, y+pillH+6
		}
		selected := section.tab == active
		e := ui.ButtonBase(c).Key("settings-section-" + strconv.Itoa(int(section.tab))).Absolute().Left(left).Top(y).
			Width(bw).Height(pillH).Radius(8).Label("设置分组 " + section.name).AccessSelected(selected).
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
		e.Children(func() { centered60(c, section.name, 0, 0, bw, pillH, 13, ink, weight).IgnoreInput(true) })
		left += bw + 6
	}
	return y + pillH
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
	ts := textScale(c)
	rowH := settingToggleH
	if ts > 1.01 {
		rowH = max(settingToggleH, 10+LineHeight(14*ts)+4+LineHeight(12*ts)+10)
	}
	if detail == "" {
		Label(c, title, x, y+(rowH-LineHeight(14*ts))/2, 14, p.Scheme.OnSurface, false, max(80, w-66))
	} else {
		detailY := y + 31
		if ts > 1.01 {
			detailY = y + 10 + LineHeight(14*ts) + 4
		}
		Label(c, title, x, y+10, 14, p.Scheme.OnSurface, false, max(80, w-66))
		Label(c, detail, x, detailY, 12, p.Scheme.OnSurfaceVariant, false, max(80, w-66))
	}
	t := theme60(p)
	toggle60(c, &t, x+w-51, y+(rowH-24)/2, on, toggle).Label(label)
}
