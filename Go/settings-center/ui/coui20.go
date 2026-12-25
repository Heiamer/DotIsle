// DotIsle 2.0 × COUI 17 桌面端高屏效外壳。
// 专为 Windows 桌面宽屏（1200×800+）设计：
// - 左侧 208dp COUI 17 SideNavigationBar（顶部品牌 + 内置实时搜索胶囊 + 胶囊导航分组 + 底部 30 秒教程/赞助/运行状态）
// - 右侧 60dp 单行紧凑顶栏（20px 主标题 + 同行副标题 + 右侧胶囊操作按钮 + 窗口三键），把 92% 屏幕高度留给核心工作台
// - 侧栏搜索框输入时，右侧主区实时切换为 COUI 17 CardListGroup 搜索结果列表，一键直达任何功能与设置。
package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	couiDesktopSideW float32 = 216 // Quiet Desktop Craft 桌面侧边栏宽度
	couiDesktopTopH  float32 = 54  // 紧凑单行顶栏高度
	couiDesktopPadX  float32 = 24  // 右侧工作台左右边距
)

// couiDesktopSidebar20 渲染 v3.0「灵动岛基座 + 全扩展」单层固定桌面侧边栏。
func (a *App) couiDesktopSidebar20(t *tokens60, h float32) {
	// TODO(mygo 1.0): .Background(Col(t.sidebar)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(couiDesktopSideW), s.Height(h), s.Background(Col(t.sidebar))).IgnoreInput(true)
	// TODO(mygo 1.0): .Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(couiDesktopSideW-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	// 顶部拖拽区 + 点屿品牌徽标
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(couiDesktopSideW), s.Height(52)).DragWindow()
	// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(16), s.Top(15), s.Width(24), s.Height(24), s.Radius(7), s.Background(Col(t.blue))).IgnoreInput(true).Children(func() {
		icon60("island", 4, 4, 16, t.onBlue)
	})
	heading60("点屿 DotIsle", 48, 16, 15, t.text, 150)

	// 顶部全局搜索框（8dp 桌面圆角）
	searching := strings.TrimSpace(a.topSearchQuery20) != ""
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	searchBox := ui.Box().Style(s.Position(s.Absolute), s.Left(12), s.Top(52), s.Width(couiDesktopSideW-24), s.Height(32), s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)))
	if t.highContrast {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		searchBox.Style(s.BorderWidth(1), s.BorderColor(Col(t.border)))
	} else {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		searchBox.Style(s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)))
	}
	searchBox.Children(func() {
		icon60("search", 10, 8.5, 15, t.secondary).IgnoreInput(true)
		inputW := couiDesktopSideW - 24 - 40
		if searching {
			inputW -= 24
		}
		searchSig := ui.NewSignal(a.topSearchQuery20)
		ui.Effect(func() {
			v := searchSig.Get()
			if v != a.topSearchQuery20 {
				a.topSearchQuery20 = v
				a.requestRebuild()
			}
		})
		ui.TextInputBase(searchSig).
			Placeholder("搜索功能与设置…").Style(s.Position(s.Absolute), s.Left(30), s.Top(6), s.Width(inputW), s.Height(20), s.FixedLineHeight(20), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label("搜索功能与设置")
		if searching {
			clr := ui.ButtonBase().Key("side-search-clear").Style(s.Position(s.Absolute), s.Left(couiDesktopSideW-24-24), s.Top(4), s.Width(20), s.Height(24), s.Radius(6), s.Cursor(s.CursorPointer), s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))), ui.Animate(&ui.Transition{Animation: ui.Snappy})).Label("清空搜索")
			clr.OnClick(func() {
				a.topSearchQuery20 = ""
				a.requestRebuild()
			})
			clr.Children(func() {
				centered60("×", 0, 0, 20, 24, 14, t.secondary, 600).IgnoreInput(true)
			})
		}
	})

	// 统计当前已启用的扩展模块数
	enabledCount := 0
	for _, ext := range extensions60 {
		if a.extensionEnabled(ext.page) {
			enabledCount++
		}
	}
	modBadge := fmt.Sprintf("%d/%d", enabledCount, len(extensions60))

	// 基座导航（固定 3 项：灵动岛 / 扩展模块 / 通用设置）
	label60("基座", 18, 96, 12, t.muted, 500, 120)
	baseItems := []navItem60{
		{PageIsland60, "灵动岛", "island", ""},
		{PageModules60, "扩展模块", "widgets", modBadge},
		{PageSettings, "通用设置", "settings", ""},
	}
	y := float32(116)
	a.couiSideNavItems20(t, baseItems, y)

	// 动态「已启用扩展」快捷区（开关即显隐，零噪音）
	ext := []navItem60{
		{PageFocus60, "专注与待办", "timer", ""},
	}
	if a.extensionEnabled(PageWidgets) {
		ext = append(ext, navItem60{PageWidgets, "桌面组件", "folder", ""})
	}
	healthAdded := false
	for _, extension := range extensions60 {
		if extension.page == PageWidgets || !a.extensionEnabled(extension.page) {
			continue
		}
		if extension.page == PageHydration60 || extension.page == PageSedentary60 {
			if !healthAdded {
				ext = append(ext, navItem60{PageHydration60, "健康提醒", "water", ""})
				healthAdded = true
			}
			continue
		}
		badge := ""
		if extension.page == PageMail60 && len(a.mail.accounts) > 0 {
			if unread := a.mail.totalUnread(); unread > 0 {
				badge = fmt.Sprintf("%d", unread)
			} else {
				badge = "已连"
			}
		} else if extension.page == PageCalendar60 {
			calState, _ := a.calendarState60()
			if upcoming := calendarList60(calState, "upcomingEvents"); len(upcoming) > 0 {
				badge = fmt.Sprintf("%d", len(upcoming))
			}
		}
		ext = append(ext, navItem60{extension.page, extension.name, extension.icon, badge})
	}

	y += float32(len(baseItems))*38 + 10
	rule60(t, 16, y, couiDesktopSideW-32)
	label60("已启用扩展", 18, y+10, 12, t.muted, 500, 100)
	addExtBtn := ui.ButtonBase().Key("side20-add-ext").Style(
		s.Position(s.Absolute), s.Left(couiDesktopSideW-64), s.Top(y+7), s.Width(50), s.Height(22), s.Radius(6), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
		s.Pressed(s.Scale(0.96)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("添加扩展")
	addExtBtn.OnClick(func() {
		a.topSearchQuery20 = ""
		a.navigate(PageModules60)
	})
	addExtBtn.Children(func() {
		centered60("+ 管理", 0, 0, 50, 22, 12, t.blue, 500).IgnoreInput(true)
	})
	a.couiSideNavItems20(t, ext, y+32)

	// 底部精简状态区：运行状态胶囊（点击可触发 30 秒新手教程/排查）
	statusH := float32(34)
	statusY := h - statusH - 12
	rule60(t, 16, statusY-8, couiDesktopSideW-32)
	statusBtn := ui.ButtonBase().Key("side20-status").Style(
		s.Position(s.Absolute), s.Left(12), s.Top(statusY), s.Width(couiDesktopSideW-24), s.Height(statusH),
		s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Background(Col(t.inset)),
		s.Hover(s.Background(Col(t.control))),
		s.Pressed(s.Scale(0.98)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("灵动岛状态与快捷帮助")
	statusBtn.OnClick(func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	statusBtn.Children(func() {
		dotColor := t.green
		statusText := "灵动岛运行中"
		if !a.Connected {
			dotColor = t.orange
			statusText = "等待连接灵动岛"
		}
		ui.Box().Style(s.Position(s.Absolute), s.Left(12), s.Top((statusH-7)/2), s.Width(7), s.Height(7), s.Radius(3.5), s.Background(Col(dotColor))).IgnoreInput(true)
		label60(statusText, 26, (statusH-17)/2, 12, t.secondary, 500, couiDesktopSideW-64).IgnoreInput(true)
		rightLabel60("?", couiDesktopSideW-24-22, (statusH-17)/2, 14, 12, t.muted, true).IgnoreInput(true)
	})
}

type navActiveIndicatorMatchID struct{}

func (a *App) couiSideNavItems20(t *tokens60, items []navItem60, y float32) {
	const itemH float32 = 34
	const pitch float32 = 38
	itemW := couiDesktopSideW - 24
	for i, item := range items {
		item := item
		top := y + float32(i)*pitch
		selected := a.navSelected60(item.page) && strings.TrimSpace(a.topSearchQuery20) == ""
		attrs := []s.Attr{
			s.Position(s.Absolute), s.Left(12), s.Top(top), s.Width(itemW), s.Height(itemH),
			s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
			s.Pressed(s.Scale(0.98)),
			ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		}
		if selected {
			attrs = append(attrs, s.Background(Col(t.rowActive)))
		} else {
			attrs = append(attrs, s.Background(s.Transparent), s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
		}
		btn := ui.ButtonBase().Key(fmt.Sprintf("side20-nav-%d", item.page)).Style(attrs...).Label(item.label)
		btn.OnClick(func() {
			a.topSearchQuery20 = ""
			if item.page == PageSettings {
				a.openSettings(TabRoot)
			} else {
				a.navigate(item.page)
			}
		})
		ink := t.text
		iconInk := t.secondary
		weight := 500
		if selected {
			ink = t.blue
			iconInk = t.blue
			weight = 600
		}
		btn.Children(func() {
			if selected {
				// Route A: MyGo v1.0 Match spring geometry indicator glides smoothly across nav items
				ui.Box().Style(
					s.Position(s.Absolute), s.Left(0), s.Top(7), s.Width(3), s.Height(itemH-14),
					s.Radius(1.5), s.Background(Col(t.blue)),
					ui.Animate(&ui.Transition{Animation: ui.Snappy, Match: navActiveIndicatorMatchID{}}),
				).IgnoreInput(true)
			}
			icon60(item.icon, 12, (itemH-16)/2, 16, iconInk)
			label60(item.label, 35, (itemH-18)/2, 13, ink, weight, itemW-78).IgnoreInput(true)
			if item.badge != "" {
				tagW := float32(36)
				ui.Box().Style(s.Position(s.Absolute), s.Left(itemW-tagW-8), s.Top((itemH-20)/2), s.Width(tagW), s.Height(20), s.Radius(themes.RadiusTag60), s.Background(Col(t.inset))).IgnoreInput(true)
				centered60(item.badge, itemW-tagW-8, (itemH-20)/2, tagW, 20, 12, t.secondary, 500).IgnoreInput(true)
			}
		})
	}
}

// couiDesktopHeader20 渲染 54dp 桌面紧凑单行顶栏（主标题 + 副标题 + 页面主操作 + 窗口按钮）。
func (a *App) couiDesktopHeader20(t *tokens60, w float32) {
	ui.Box().Style(s.Position(s.Absolute), s.Left(couiDesktopSideW), s.Top(0), s.Width(w-couiDesktopSideW), s.Height(couiDesktopTopH)).DragWindow()
	// TODO(mygo 1.0): .Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(couiDesktopSideW), s.Top(couiDesktopTopH-1), s.Width(w-couiDesktopSideW), s.Height(1), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	x := couiDesktopSideW + couiDesktopPadX
	if strings.TrimSpace(a.topSearchQuery20) != "" {
		heading60("全局搜索", x, 14, 18, t.text, 160)
		label60("实时匹配灵动岛基座、扩展模块与系统设置", x+88, 19, 12, t.secondary, 400, max(120, w-x-314)).Style(s.Overflow(s.Clip))
		Button60(t, "取消搜索", w-158, 12, 72, 30, "取消", "", 1, true, func() {
			a.topSearchQuery20 = ""
		})
	} else {
		title, subtitle := a.title60(a.Page)
		heading60(title, x, 14, 18, t.text, 220)
		tw := textWidth60(title, 18)
		label60(subtitle, x+tw+12, 19, 12, t.secondary, 400, max(100, w-x-tw-394)).Style(s.Overflow(s.Clip))
		a.couiPageActions20(t, a.Page, w-82, 11)
	}

	// 固定尺寸窗口仅保留最小化与关闭，不渲染无效最大化按钮
	caption60(t, w-68, 13, "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(t, w-42, 13, "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})
}

// couiSearchResult20 表示实时搜索命中的一条结果。
type couiSearchResult20 struct {
	title, detail, badge string
	action               func()
}

// couiSearchResultsView20 在搜索激活时渲染 COUI 17 PreferenceCategory + Card + CardListGroup 结果列表。
func (a *App) couiSearchResultsView20(t *tokens60, x, y, w float32) float32 {
	q := strings.TrimSpace(a.topSearchQuery20)
	results := make([]couiSearchResult20, 0, 16)

	type quickEntry struct {
		title, detail, tags, badge string
		action                     func()
	}
	entries := []quickEntry{
		{"30 秒交互实操教程", "在屏幕顶部的真实灵动岛上演练点击、滚轮、拖边与隐藏", "教程 上手 不会 懵 指南 怎么用 手势 帮助", "教程", func() {
			a.topSearchQuery20 = ""
			a.startGestureTutorial()
			a.Refresh()
		}},
		{"概览", "音乐控制、用机时长、今日待办、专注计时与系统状态一览", "概览 首页 音乐 用机 日历 状态", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageOverview60)
		}},
		{"灵动岛", "实时预览、外观圆角、顶距与上岛模块编排", "灵动岛 预览 形态 迷你 圆角 顶距 全屏", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageIsland60)
		}},
		{"专注与待办", "番茄钟、倒计时、秒表、工作流与待办清单", "专注 番茄钟 计时 待办 统计", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageFocus60)
		}},
		{"IM 消息聚合", "聚合微信、QQ、Discord、Telegram、钉钉、飞书与企业微信未读，支持 Windows UIA 正文读取", "IM 消息 聚合 微信 QQ Discord Telegram 钉钉 飞书 企业微信 UIA 正文 通知", "设置", func() {
			a.topSearchQuery20 = ""
			a.openSettings(2)
		}},
		{"多显示器与副屏灵动岛", "配置副屏镜像、仅主屏通知或跟随活动屏，支持逐屏全屏自动隐藏", "多显示器 副屏 双屏 路由 全屏 隐藏 灵动岛 交互 手势", "页面", func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(130)
		}},
		{"灵动岛材质、光效与排版", "调整胶囊尺寸、耀光玻璃/莫奈取色、光效与弹簧曲线", "材质 亚克力 莫奈 取色 光效 动效 尺寸 排版 灵动岛", "页面", func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(129)
		}},
		{"灵动岛布局编辑器", "自定义音乐卡片元素排布并实时预览到灵动岛", "布局 编辑器 音乐卡片 控件 按钮 进度条 灵动岛", "页面", func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(135)
		}},
		{"轻量插件卡片", "自动扫描本地只读沙箱插件目录，查看卡片状态与安全诊断日志", "插件 卡片 扩展 沙箱 manifest state JSON", "设置", func() {
			a.topSearchQuery20 = ""
			a.openSettings(tabExtensions)
		}},
		{"配置备份与恢复", "导出脱敏 JSON 备份、SHA-256 校验恢复或带自动回滚点的恢复出厂设置", "备份 导出 导入 恢复 重置 出厂设置 回滚 JSON", "设置", func() {
			a.topSearchQuery20 = ""
			a.openSettings(4)
		}},
		{"效率工具（暂存架 / 剪贴板 / 收件箱）", "配置文件暂存架、隐私保护剪贴板历史与通知收件箱", "效率 暂存架 文件 拖放 剪贴板 历史 隐私 收件箱 通知 验证码", "设置", func() {
			a.topSearchQuery20 = ""
			a.openSettings(tabShelfClipboardInbox)
		}},
	}
	if a.extensionEnabled(PageWidgets) {
		entries = append(entries, quickEntry{"桌面组件", "添加与管理桌面小组件，选择纯黑/纯白材质", "桌面 组件 小组件 天气 时钟", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageWidgets)
		}})
	}
	for _, ext := range extensions60 {
		if ext.page == PageWidgets || !a.extensionEnabled(ext.page) {
			continue
		}
		ext := ext
		entries = append(entries, quickEntry{ext.name, ext.detail, ext.name + " " + ext.detail + " 扩展", "扩展", func() {
			a.topSearchQuery20 = ""
			a.navigate(ext.page)
		}})
	}
	for _, entry := range entries {
		if containsFold(entry.title+" "+entry.detail+" "+entry.tags, q) {
			results = append(results, couiSearchResult20{
				title: entry.title, detail: entry.detail, badge: entry.badge, action: entry.action,
			})
		}
	}

	for _, tab := range a.searchSettings(q, nil) {
		catIdx, sec := settingLocation(tab)
		catName := settingsCategories[catIdx].name
		tTab := tab
		results = append(results, couiSearchResult20{
			title:  sec.name,
			detail: catName + " · " + sec.detail,
			badge:  "设置",
			action: func() {
				a.topSearchQuery20 = ""
				a.openSettings(tTab)
			},
		})
	}

	cursor := couiCategory60(t, fmt.Sprintf("搜索结果（%d 项）", len(results)), x, y, w)
	if len(results) == 0 {
		card60(t, x, cursor, w, 124, themes.RadiusCard60)
		centered60("没有找到与「"+q+"」相关的功能或设置", x, cursor+26, w, 24, 15, t.text, 500)
		centered60("试试搜索：教程、歌词、圆角、全屏隐藏、开机、番茄钟、AI 额度", x, cursor+58, w, 22, 13, t.secondary, 400)
		return cursor + 124
	}

	const rowH float32 = 60
	cardH := float32(len(results)) * rowH
	card60(t, x, cursor, w, cardH, themes.RadiusCard60)
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, res := range results {
		ry := cursor + float32(i)*rowH
		if i > 0 {
			rule60(t, x+20, ry, w-40)
		}
		rowBtn := ui.ButtonBase().Key(fmt.Sprintf("search-res-%d", i)).
			Style(
				s.Position(s.Absolute), s.Left(x), s.Top(ry), s.Width(w), s.Height(rowH), s.Radius(16), s.Cursor(s.CursorPointer),
				s.Background(s.Transparent),
				s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
				s.Pressed(s.Scale(0.99)),
				ui.Animate(&ui.Transition{Animation: ui.Snappy}),
			).Label(res.title)
		if res.action != nil {
			act := res.action
			rowBtn.OnClick(func() {
				act()
				a.requestRebuild()
			})
		}
		rowBtn.Children(func() {
			label60(res.title, 20, 10, 14, t.text, 500, w-120).IgnoreInput(true)
			label60(res.detail, 20, 32, 12, t.secondary, 400, w-120).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			chip60(t, res.badge, w-86, 19, 44, 22, t.blue, false)
			rightLabel60("›", w-34, 18, 16, 16, t.muted, false).IgnoreInput(true)
		})
	}
	return cursor + cardH
}

// couiPageActions20 在单行顶栏右侧放置页面主操作胶囊。
func (a *App) couiPageActions20(t *tokens60, page int, right, y float32) {
	switch page {
	case PageHome, PageOverview60:
		const buttonW, segmentW = 88, 152
		segmented60(t, []string{"卡片视图", "滚动视图"}, right-buttonW-10-segmentW, y, segmentW, 32, a.homeView60, func(i int) {
			a.homeView60 = i
			a.layout.OverviewView = [...]string{"cards", "scroll"}[i]
			a.saveCenterLayout60()
			a.requestRebuild()
		})
		Button60(t, "编辑布局", right-buttonW, y, buttonW, 32, "编辑布局", "", 1, true, func() {
			a.layoutEdit60 = true
			a.layoutDraft60 = a.visibleCards60()
			a.requestRebuild()
		})
	case PageIsland60:
		Button60(t, "30 秒教程", right-202, y, 100, 32, "30 秒教程", "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		Button60(t, "恢复默认", right-94, y, 94, 32, "恢复默认", "", 1, true, func() {
			d := a.islandDraft
			d.sizeMode = "classic"
			d.topGap = 3
			d.cornerRadius = 38
			d.dualSatellite = true
			d.hideFullscreen = true
			d.modules = map[string]bool{"music": true, "devices": true, "verification": true, "focus": true, "quota": false}
			d.order = []string{"music", "devices", "verification", "focus", "quota"}
			d.dirty = true
			a.islandDraft = d
			a.applyIsland60()
			a.pushToast("已恢复灵动岛默认外观与模块配置")
		})
	case PageModules60:
		Button60(t, "30 秒教程", right-102, y, 102, 32, "30 秒教程", "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
	case PageSettings:
		Button60(t, "关闭设置", right-84, y, 84, 32, "返回", "", 1, true, a.closeSettings).Label("关闭设置")
	case PageFocus60, PageFocus, PageTodos:
		weekLabel := "本周复盘 ›"
		if a.focusView60 == 1 {
			weekLabel = "返回今日 ›"
		}
		Button60(t, "本周概览", right-216, y, 96, 32, weekLabel, "", 1, true, func() {
			if a.focusView60 == 1 {
				a.focusView60 = 0
				a.todoFilter60 = 0
			} else {
				a.focusView60 = 1
			}
			a.requestRebuild()
		})
		Button60(t, "新建待办", right-110, y, 110, 32, "新建待办", "add", 0, true, func() {
			a.openTodoDialog("")
		})
	case PageQuota60:
		state, _ := a.quotaState60()
		const addW, searchW = 100, 200
		sx := right - addW - 10 - searchW
		ui.Box().Style(s.Position(s.Absolute), s.Left(sx), s.Top(y), s.Width(searchW), s.Height(32), s.Radius(16), s.Background(Col(t.surface))).
			Children(func() {
				icon60("search", 12, 8.5, 15, t.muted)
				placeholder := fmt.Sprintf("搜索 %d 个来源…", len(quotaList60(state, "catalog")))
				qSig := ui.NewSignal(a.quotaSearch60)
				ui.Effect(func() {
					v := qSig.Get()
					if v != a.quotaSearch60 {
						a.quotaSearch60 = v
						a.requestRebuild()
					}
				})
				ui.TextInputBase(qSig).
					Placeholder(placeholder).Style(s.Position(s.Absolute), s.Left(32), s.Top(7), s.Width(searchW-42), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
					Label("搜索 AI 额度来源")
			})
		Button60(t, "添加来源", right-addW, y, addW, 32, "添加来源", "add", 0, true, func() {
			a.quotaSources.open = true
			a.Refresh()
		})
	case PageMail60:
		label := "添加邮箱"
		if len(a.mail.accounts) > 0 {
			label = "管理账户"
		}
		Button60(t, "添加邮箱", right-110, y, 110, 32, label, "plus", 0, true, func() {
			if len(a.mail.accounts) == 0 {
				a.mail.clearForm()
				a.mail.adding, a.mail.managing, a.mail.status = true, false, ""
			} else {
				a.mail.adding, a.mail.managing = false, true
			}
			a.mailOpen = true
			a.Refresh()
		})
	case PageCalendar60:
		a.calendarHeader60(t, right, y)
	case PageHydration60, PageSedentary60:
		a.hydrationHeader60(t, right)
	}
}
