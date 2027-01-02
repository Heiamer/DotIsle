package ui

import (
	"dotisle/settings/themes"
	"slices"
	"strconv"

	s "github.com/egoist/mygo/style"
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
	tabExtensions = 10
	tabHotkeys60  = 12
	tabMessages60 = 13
)

var settingsCategories = []settingCategory{
	{"通用与窗口", "settings", []settingSection{
		{4, "启动与窗口", "启动、天气与备份。", "开机 开机启动 所在城市 城市 天气 降水 开场动画 托盘 关闭 隐藏 启动页 用机时长 快速提醒 降雪"},
		{0, "外观与主题", "选择明暗主题、动态取色、对比度与动效。", "颜色 深色 壁纸 背景 莫奈 减少动态效果 增强颜色对比 取色来源 自定义"},
		{tabHotkeys60, "快捷键", "录制、清空或恢复全局快捷键。", "全局快捷键 热键 录制 剪贴板 暂存架 专注计时 快速入会 AI 会话"},
	}},
	{"灵动岛", "island", []settingSection{
		{128, "尺寸与排版", "调整胶囊大小、歌词字号和音乐卡片排版。", "宽度 歌词 胶囊 紧凑 紧凑尺寸 恢复尺寸 字体 选择字体 更改字体 字体加载"},
		{129, "材质与取色", "设置胶囊和展开卡片的材质与颜色。", "耀光玻璃 亚克力 莫奈 动态取色 透明度"},
		{130, "多屏与交互", "调整常驻、悬停、拖动、手势、多屏和系统状态提示。", "交互 提示 托盘 位置 教程 cpu 时间 电量 滑动 全屏 自动隐藏 游戏 多屏 副屏"},
		{131, "光效与动效", "调整光效、形变曲线和圆角。", "动画 高光 过渡"},
		{tabIslandProgressStyles, "播放进度样式", "自定义音乐进度条及滑块。", "进度条样式 滑块样式"},
	}},
	{"音乐与歌词", "music_note", []settingSection{
		{132, "播放器与同步", "选择媒体来源，调整同步偏移。", "浏览器 媒体源 播放器 歌词延时"},
		{1, "歌词与本地文件", "设置翻译、高亮和本地歌词匹配。", "翻译 逐字 歌词路径 LRC"},
	}},
	{"通知与提醒", "bell", []settingSection{
		{2, "应用通知", "配置通知的接收、筛选与历史保留。", "屏蔽 暂停 允许列表 清理 收件箱 验证码"},
		{tabMessages60, "消息聚合", "选择要聚合未读消息的聊天应用。", "IM 微信 QQ Discord Telegram 钉钉 飞书 企业微信"},
		{5, "设备连接", "设置耳机、手柄等设备的连接提醒。", "蓝牙 电量 键盘 鼠标"},
		{6, "提醒音效", "为通知、计时和设备连接选择提示音。", "声音 音量 铃声"},
		{7, "按应用提醒", "管理进入应用和使用时长规则。", "提醒规则 应用规则 限时"},
	}},
	{"计时与待办", "timer", []settingSection{
		{8, "计时与待办偏好", "设置锁屏暂停、到期提醒和待办默认颜色。", "专注 番茄钟 颜色"},
	}},
	{"插件管理", "puzzle", []settingSection{
		{tabExtensions, "插件管理", "导入、启停和移除本地插件。", "插件 AI 额度 邮箱验证 喝水提醒 久坐提醒"},
	}},
	{"效率工具", "clipboard", []settingSection{
		{tabShelfClipboardInbox, "暂存架、剪贴板与收件箱", "配置文件暂存架、剪贴板历史与通知收件箱。", "暂存架 文件 拖放 剪贴板 历史 隐私 收件箱 通知 验证码"},
	}},
	{"关于与更新", "info", []settingSection{
		{3, "关于与更新", "查看版本、更新说明，管理更新源与渠道。", "检查更新 OTA 正式版 测试版 Gitee GitCode GitHub"},
	}},
	{"意见与反馈", "mail", []settingSection{
		{tabFeedback60, "意见与反馈", "填写官方腾讯问卷，向开发者反馈问题与建议。", "意见 反馈 问卷 bug 建议 腾讯问卷"},
	}},
}

// settingCategoryHidden60 reports categories whose options live on a page of their own.
func (a *App) settingCategoryHidden60(name string) bool {
	return (name == "灵动岛" || name == "效率工具")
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
	if !a.hubModuleEnabled("shelf") {
		filtered := matches[:0]
		for _, tab := range matches {
			if tab == tabShelfClipboardInbox {
				continue
			}
			filtered = append(filtered, tab)
		}
		matches = filtered
	}
	if a.extensionEnabled(PageWidgets) && containsFold("小组件系统 桌面组件 概览组件 widgets", query) && !slices.Contains(matches, tabExtensions) {
		matches = append(matches, tabExtensions)
	}
	return matches
}

// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
type settingsPanelState struct {
	returnPage    int
	generalTarget generalTarget60
}

func (a *App) centerPage() int {
	if a.Page == PageSettings {
		return a.settingsPanel.returnPage
	}
	return a.Page
}

// isUnifiedIslandSettingTab reports whether a settings tab belongs to the
// unified Island hub in Shell60 (128..131, 135), explicitly excluding 132
// (Players & Sync under "音乐与歌词").
func isUnifiedIslandSettingTab(tab uint8) bool {
	switch tab {
	case 128, 129, 130, 131, tabIslandProgressStyles:
		return true
	default:
		return false
	}
}

func (a *App) openSettingsSearchMatch(tab uint8) {
	if isUnifiedIslandSettingTab(tab) {
		a.openUnifiedIslandSetting(tab)
		return
	}
	if tab == tabShelfClipboardInbox {
		if a.hubModuleEnabled("shelf") {
			a.shelfConfigOpen60 = true
			a.navigate(PageShelf60)
		} else {
			a.navigate(PageModules60)
		}
		return
	}
	a.openSettings(tab)
}

func (a *App) closeSettings() {
	if a.Page == PageSettings {
		a.navigate(a.settingsPanel.returnPage)
	}
}

const settingsNavW60 float32 = 184

// settingsNav60 lists every category in one fixed column, so none is hidden
// behind a "more" tab.
func (a *App) settingsNav60(t *tokens60, w, h float32) {
	active, _ := settingLocation(settingLeaf(a.SettingsTab))
	ui.Box().Style(s.Position(s.Absolute), s.Left(w-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	const itemH, pitch float32 = 36, 40
	rowIdx := 0
	for i, category := range settingsCategories {
		// Shell60 下灵动岛全部二级设置已统一整合到主页一级导航「灵动岛」，通用设置中不再重复展示
		if a.settingCategoryHidden60(category.name) {
			continue
		}
		selected := i == active
		btn := ui.ButtonBase().Key("settings-cat-"+category.name).Style(
			s.Position(s.Absolute), s.Left(10), s.Top(16+float32(rowIdx)*pitch), s.Width(w-21), s.Height(itemH), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
			ui.Animate(&ui.Transition{Animation: ui.Snappy})).Label("设置分类 " + category.name).AccessSelected(selected)
		ink, weight := t.secondary, 400
		if selected {
			ink, weight = t.text, 500
			btn.Style(s.Background(Col(t.control)))
		} else {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		catTab := category.sections[0].tab
		btn.OnClick(func() {
			if catTab == tabFeedback60 {
				a.openFeedbackPage60()
			} else if !selected {
				a.openSettings(catTab)
			}
		})
		btn.Children(func() {
			icon60(category.icon, 11, 10, 16, ink).IgnoreInput(true)
			label60(category.name, 37, 9, 13, ink, weight, w-66).IgnoreInput(true)
		})
		rowIdx++
	}
}

func (a *App) settingsInlinePage60(x, y, w float32) float32 {
	p := a.Palette
	t := theme60(&p)
	if !p.DynamicColor || p.HighContrast {
		syncSchemeFromTokens60(&p.Scheme, &t)
	}
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	if section.tab != 4 {
		a.settingsPanel.generalTarget = 0
	}
	if len(group.sections) > 1 {
		y = a.settingsSubcategories(&t, group.sections, section.tab, x, y, w) + themes.SpaceLG60
	}
	return a.settingsBody(&p, section.tab, x, y, w) + 12
}

func (a *App) settingsSubcategories(t *tokens60, sections []settingSection, active uint8, x, y, w float32) float32 {
	const h float32 = 40
	left := x
	rule60(t, x, y+h, w)
	for _, section := range sections {
		tabW := textWidth60(section.name, 13) + 24
		if left > x && left+tabW > x+w {
			left, y = x, y+h+4
			rule60(t, x, y+h, w)
		}
		tabItem60(t, "settings-section-"+strconv.Itoa(int(section.tab)), "设置分组 "+section.name, section.name, left, y, tabW, h, section.tab == active, func() {
			a.openSettings(section.tab)
		})
		left += tabW + 4
	}
	return y + h
}

func (a *App) settingsBody(p *Palette, tab uint8, x, y, w float32) float32 {
	switch {
	case tab == tabExtensions:
		return a.extensionSettings(p, x, y, w)
	case tab == tabIslandProgressStyles:
		t := theme60(p)
		return a.stageProgressStyles60(&t, x, y, w)
	case tab >= TabIslandFirst && tab <= TabIslandLast:
		return a.islandSettingsBody(p, x, y, w, tab-TabIslandFirst)
	default:
		return a.leafSettingsBody(p, x, y, w, tab)
	}
}

func settingCard(x, y, w, h float32, ink uint32) ui.Element {
	card := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h))
	p := &Palette{Dark: ui.Current().Theme().Dark}
	flatSurface60(&card, p, ink, CardRadius)
	elevationStyle(&card, p, elevationCard)
	if ui.Current().Preferences().HighContrast {
		card.Style(s.BorderColor(s.Palette.Border))
	}
	return card
}

func settingSeparator(p *Palette, x, y, w float32) {
	// TODO(mygo 1.0): .Background(AlphaCol(p.Scheme.OnSurface, .09)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(1), s.Background(AlphaCol(p.Scheme.OnSurface, .09))).IgnoreInput(true)
}

const settingToggleH float32 = 58

func settingToggleRow(p *Palette, label, title, detail string, x, y, w float32, on bool, toggle func()) {
	if detail == "" {
		Label(title, x, y+(settingToggleH-LineHeight(14))/2, 14, p.Scheme.OnSurface, false, w-66)
	} else {
		Label(title, x, y+10, 14, p.Scheme.OnSurface, false, w-66)
		Label(detail, x, y+31, 12, p.Scheme.OnSurfaceVariant, false, w-66)
	}
	t := theme60(p)
	toggle60(&t, x+w-36, y+(settingToggleH-24)/2, on, toggle).Label(label)
}
