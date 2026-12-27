package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	couiDesktopSideW         float32 = 48  // 1:1 复刻极简 48px 纯图标左侧导航轨
	couiDesktopSideExpandedW float32 = 176 // 点击顶部按钮可展开为 176px 带文字侧栏
	couiDesktopTopH          float32 = 40  // 40px 全幅精密无边框顶栏
	couiDesktopStatusH       float32 = 24  // 底部常驻 24px 精密遥测状态栏
	couiDesktopPadX          float32 = 0   // 工作区 100% 全幅铺满（Full-Bleed），由各页自有分栏控制内边距
)

func (a *App) desktopSideWidth20() float32 {
	if a.sidebarExpanded20 {
		return couiDesktopSideExpandedW
	}
	return couiDesktopSideW
}

// couiDesktopSidebar20 渲染 48px 极简纯图标深空左侧导航轨（点击顶部折角图标可展开为 176px 文字栏）。
func (a *App) couiDesktopSidebar20(t *tokens60, h float32) {
	sideW := a.desktopSideWidth20()
	railH := max(float32(120), h-couiDesktopStatusH)

	// 侧轨底板 + 1px 发丝右分割线
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(sideW), s.Height(railH), s.Background(Col(t.sidebar))).IgnoreInput(true)
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW-1), s.Top(0), s.Width(1), s.Height(railH), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	// 顶部品牌/展开按钮（与右侧 40px 顶栏严格齐平）
	brandBtn := ui.ButtonBase().Key("side20-brand-toggle").Style(
		s.Position(s.Absolute), s.Left(6), s.Top(5), s.Width(sideW-12), s.Height(30),
		s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Background(s.Transparent),
		s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("展开或收起导航栏")
	brandBtn.OnClick(func() {
		a.sidebarExpanded20 = !a.sidebarExpanded20
		a.requestRebuild()
	})
	brandBtn.Children(func() {
		bx := float32(6)
		if !a.sidebarExpanded20 {
			bx = (sideW - 12 - 22) / 2
		}
		ui.Box().Style(s.Position(s.Absolute), s.Left(bx), s.Top(4), s.Width(22), s.Height(22), s.Radius(5), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(Col(t.blue))).IgnoreInput(true).Children(func() {
			icon60("island", 4, 4, 14, t.blue)
		})
		if a.sidebarExpanded20 {
			heading60("点屿 DotIsle", 36, 6, 13, t.text, sideW-54).IgnoreInput(true)
		}
	})
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(couiDesktopTopH-1), s.Width(sideW), s.Height(1), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	// 主导航轨：核心常驻工作台 + 已启用扩展直达图标（停用扩展自动隐藏，零无效入口）
	baseItems := []navItem60{
		{PageHome, "首页", "home"},
		{PageOverview60, "概览", "overview"},
		{PageIsland60, "灵动岛", "island"},
		{PageFocus60, "专注与待办", "timer"},
	}
	if a.extensionEnabled(PageQuota60) {
		baseItems = append(baseItems, navItem60{PageQuota60, "AI 额度", "bolt"})
	}
	if a.extensionEnabled(PageWidgets) {
		baseItems = append(baseItems, navItem60{PageWidgets, "桌面组件", "folder"})
	}
	baseItems = append(baseItems, navItem60{PageModules60, "功能中心", "widgets"})
	a.couiSideNavItems20(t, baseItems, couiDesktopTopH+8, sideW)

	// 底部工具区：通用设置 + 深浅主题切换（使用 icons.go 标准 light_mode / dark_mode 图标）
	settingsY := railH - 82
	themeY := railH - 42
	rule60(t, 8, settingsY-8, sideW-16)
	a.couiSideNavItems20(t, []navItem60{{PageSettings, "通用设置", "settings"}}, settingsY, sideW)

	themeLabel := "浅色模式"
	themeIcon := "light_mode"
	if !a.Palette.Dark {
		themeLabel = "深空暗色"
		themeIcon = "dark_mode"
	}
	themeBtn := ui.ButtonBase().Key("side20-theme-toggle").Style(
		s.Position(s.Absolute), s.Left(7), s.Top(themeY), s.Width(sideW-14), s.Height(34),
		s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Background(s.Transparent),
		s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("切换深浅主题")
	themeBtn.OnClick(func() {
		a.toggleDark()
		a.requestRebuild()
	})
	themeBtn.Children(func() {
		if a.sidebarExpanded20 {
			icon60(themeIcon, 10, 9, 16, t.secondary).IgnoreInput(true)
			label60(themeLabel, 34, 8, 12.5, t.secondary, 500, sideW-54).IgnoreInput(true)
		} else {
			icon60(themeIcon, (sideW-14-16)/2, 9, 16, t.secondary).IgnoreInput(true)
		}
	})
}

func (a *App) couiSideNavItems20(t *tokens60, items []navItem60, y, sideW float32) {
	const itemH float32 = 34
	const pitch float32 = 40
	itemW := sideW - 14
	for i, item := range items {
		item := item
		top := y + float32(i)*pitch
		selected := a.navSelected60(item.page) && strings.TrimSpace(a.topSearchQuery20) == ""
		attrs := []s.Attr{
			s.Position(s.Absolute), s.Left(7), s.Top(top), s.Width(itemW), s.Height(itemH),
			s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
			s.Pressed(s.Scale(0.96)),
			ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		}
		if selected {
			attrs = append(attrs, s.Background(AlphaCol(t.blue, 0.14)))
		} else {
			attrs = append(attrs, s.Background(s.Transparent), s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
		}
		btn := ui.ButtonBase().Key(fmt.Sprintf("side20-nav-%d", item.page)).Style(attrs...).Label(item.label).AccessSelected(selected)
		btn.OnClick(func() {
			a.topSearchQuery20 = ""
			if item.page == PageSettings {
				a.openSettings(TabRoot)
			} else {
				a.navigate(item.page)
			}
		})
		ink := t.secondary
		iconInk := t.secondary
		weight := 400
		if selected {
			ink = t.text
			iconInk = t.blue
			weight = 600
		}
		btn.Children(func() {
			// 左侧 2px 暖琥珀金垂直指示条
			if selected {
				ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(8), s.Width(2), s.Height(18), s.Radius(1), s.Background(Col(t.blue))).IgnoreInput(true)
			}
			if a.sidebarExpanded20 {
				icon60(item.icon, 10, 8, 18, iconInk).IgnoreInput(true)
				label60(item.label, 35, 8, 13, ink, weight, itemW-42).IgnoreInput(true)
			} else {
				icon60(item.icon, (itemW-18)/2, 8, 18, iconInk).IgnoreInput(true)
			}
		})
	}
}

// couiDesktopHeader20 渲染 40px 全幅精密无边框工具栏（左侧面包屑标题 + 紧凑搜索槽 + 页面操作 + 细线窗口控制钮）。
func (a *App) couiDesktopHeader20(t *tokens60, w float32) {
	sideW := a.desktopSideWidth20()
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW), s.Top(0), s.Width(w-sideW), s.Height(couiDesktopTopH), s.Background(Col(t.sidebar))).IgnoreInput(true)
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW), s.Top(0), s.Width(w-sideW), s.Height(couiDesktopTopH)).DragWindow()
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW), s.Top(couiDesktopTopH-1), s.Width(w-sideW), s.Height(1), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	x := sideW + 16
	searching := strings.TrimSpace(a.topSearchQuery20) != ""

	// 顶栏右侧：窗口最小化与关闭按钮
	caption60(t, w-72, 7, "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(t, w-38, 7, "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})

	// 顶栏内置紧凑命令搜索框
	searchW := float32(188)
	if w < 960 {
		searchW = 148
	}
	searchRight := w - 84
	actionsRight := searchRight - searchW - 10
	searchX := searchRight - searchW
	searchBox := ui.Box().Style(s.Position(s.Absolute), s.Left(searchX), s.Top(6), s.Width(searchW), s.Height(28), s.Radius(themes.RadiusControl60), s.Background(Col(t.canvas)))
	if searching {
		searchBox.Style(s.BorderWidth(1), s.BorderColor(Col(t.blue)))
	} else if t.highContrast {
		searchBox.Style(s.BorderWidth(1), s.BorderColor(Col(t.border)))
	} else {
		searchBox.Style(s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)))
	}
	searchBox.Children(func() {
		icon60("search", 8, 6, 15, t.muted).IgnoreInput(true)
		inputW := searchW - 34
		if searching {
			inputW -= 20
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
			Placeholder("搜索功能与设置…").Style(s.Position(s.Absolute), s.Left(27), s.Top(5), s.Width(inputW), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label("搜索功能与设置")
		if searching {
			clr := ui.ButtonBase().Key("side-search-clear").Style(s.Position(s.Absolute), s.Left(searchW-22), s.Top(4), s.Width(18), s.Height(20), s.Radius(4), s.Cursor(s.CursorPointer), s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))), ui.Animate(&ui.Transition{Animation: ui.Snappy})).Label("清空搜索")
			clr.OnClick(func() {
				a.topSearchQuery20 = ""
				a.requestRebuild()
			})
			clr.Children(func() {
				centered60("×", 0, 0, 18, 20, 13, t.secondary, 600).IgnoreInput(true)
			})
		}
	})

	if searching {
		heading60("全局搜索", x, 9, 15, t.text, 110)
		label60("查找页面、功能与设置", x+72, 12, 12, t.secondary, 400, max(100, actionsRight-x-150)).Style(s.Overflow(s.Clip))
		Button60(t, "取消搜索", actionsRight-60, 6, 60, 28, "取消", "", 1, true, func() {
			a.topSearchQuery20 = ""
		})
	} else {
		title, subtitle := a.title60(a.Page)
		heading60(title, x, 9, 15, t.text, 160)
		tw := textWidth60(title, 15)
		subMaxW := actionsRight - (x + tw + 14) - 240
		if subMaxW > 88 {
			label60("·  "+subtitle, x+tw+10, 12, 12, t.muted, 400, subMaxW).Style(s.Overflow(s.Clip))
		}
		a.couiPageActions20(t, a.Page, actionsRight, 6)
	}
}

// couiDesktopStatusBar20 渲染窗口最底部常驻 24px 精密状态栏（本地隐私状态 + 实时等宽数字遥测）。
func (a *App) couiDesktopStatusBar20(t *tokens60, w, h float32) {
	y := h - couiDesktopStatusH
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(y), s.Width(w), s.Height(couiDesktopStatusH), s.Background(Col(t.sidebar))).IgnoreInput(true)
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(y), s.Width(w), s.Height(1), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	statusBtn := ui.ButtonBase().Key("side20-status").Style(
		s.Position(s.Absolute), s.Left(6), s.Top(y+1), s.Width(280), s.Height(couiDesktopStatusH-2),
		s.Radius(4), s.Cursor(s.CursorPointer), s.Background(s.Transparent),
		s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
	).Label("灵动岛状态与快捷帮助")
	statusBtn.OnClick(func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	statusBtn.Children(func() {
		dotColor := t.green
		statusText := "灵动岛运行中 · 全本地处理"
		if !a.Connected {
			dotColor = t.orange
			statusText = "等待连接灵动岛 · 点击查看教程"
		}
		ui.Box().Style(s.Position(s.Absolute), s.Left(8), s.Top(8), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(dotColor))).IgnoreInput(true)
		label60(statusText, 20, 3, 12, t.secondary, 400, 250).IgnoreInput(true)
	})

	// 右侧等宽数字状态遥测
	agentCount := 0
	if raw, ok := a.State["aiSessions"].(map[string]any); ok {
		if list, ok := raw["sessions"].([]any); ok {
			agentCount = len(list)
		}
	}
	rightText := fmt.Sprintf("活跃 Agent %d  ·  桌面组件 %d  ·  DotIsle v5.6.4", agentCount, a.widgetCount())
	rightLabel60(rightText, w-340, y+4, 324, 12, t.muted, false).IgnoreInput(true)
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
		{"首页", "查看连接状态和常用入口", "首页 主页", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageHome)
		}},
		{"概览", "音乐控制、用机时长、今日待办、专注计时与系统状态一览", "功能概览 音乐 用机 日历 状态", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageOverview60)
		}},
		{"功能中心", "启用、停用或配置功能", "扩展模块", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageModules60)
		}},
		{"通用设置", "管理应用偏好", "系统设置", "页面", func() {
			a.topSearchQuery20 = ""
			a.openSettings(TabRoot)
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
			a.openBackupSettings60()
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
				a.openSettingsSearchMatch(tTab)
				if a.Shell60 && tTab == 4 {
					a.revealGeneralSearch60(q)
				}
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
				s.Position(s.Absolute), s.Left(x), s.Top(ry), s.Width(w), s.Height(rowH), s.Radius(themes.RadiusInset60), s.Cursor(s.CursorPointer),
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
	case PageOverview60:
		const buttonW, segmentW = 78, 144
		segmented60(t, []string{"卡片视图", "滚动视图"}, right-buttonW-8-segmentW, y, segmentW, 28, a.homeView60, func(i int) {
			a.homeView60 = i
			a.layout.OverviewView = [...]string{"cards", "scroll"}[i]
			a.saveCenterLayout60()
			a.requestRebuild()
		})
		Button60(t, "编辑布局", right-buttonW, y, buttonW, 28, "编辑布局", "", 1, true, func() {
			a.layoutEdit60 = true
			a.layoutDraft60 = a.visibleCards60()
			a.requestRebuild()
		})
	case PageIsland60:
		Button60(t, "30 秒教程", right-180, y, 90, 28, "30 秒教程", "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		Button60(t, "恢复默认", right-82, y, 82, 28, "恢复默认", "", 1, true, func() {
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
		Button60(t, "30 秒教程", right-92, y, 92, 28, "30 秒教程", "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
	case PageSettings:
		Button60(t, "关闭设置", right-72, y, 72, 28, "返回", "", 1, true, a.closeSettings).Label("关闭设置")
	case PageFocus60, PageFocus, PageTodos:
		weekLabel := "本周复盘 ›"
		if a.focusView60 == 1 {
			weekLabel = "返回今日 ›"
		}
		Button60(t, "本周概览", right-192, y, 88, 28, weekLabel, "", 1, true, func() {
			if a.focusView60 == 1 {
				a.focusView60 = 0
				a.todoFilter60 = 0
			} else {
				a.focusView60 = 1
			}
			a.requestRebuild()
		})
		Button60(t, "新建待办", right-96, y, 96, 28, "新建待办", "add", 0, true, func() {
			a.openTodoDialog("")
		})
	case PageQuota60:
		const addW = 92
		Button60(t, "添加来源", right-addW, y, addW, 28, "添加来源", "add", 0, true, func() {
			a.quotaSources.open = true
			a.Refresh()
		})
	case PageMail60:
		label := "添加邮箱"
		if len(a.mail.accounts) > 0 {
			label = "管理账户"
		}
		Button60(t, "添加邮箱", right-96, y, 96, 28, label, "plus", 0, true, func() {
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
