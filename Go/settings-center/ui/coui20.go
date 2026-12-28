package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	couiDesktopSideW         float32 = 56  // icon rail
	couiDesktopSideExpandedW float32 = 208 // icons with labels, the default
	couiDesktopTopH          float32 = 52
	couiDesktopPadX          float32 = 0
	// Below this window width the sidebar always folds to the rail.
	sidebarFoldW60 float32 = 1000
)

func (a *App) sidebarFolded60() bool {
	return a.sidebarFolded20 || a.shellW60 < sidebarFoldW60
}

func (a *App) desktopSideWidth20() float32 {
	if a.sidebarFolded60() {
		return couiDesktopSideW
	}
	return couiDesktopSideExpandedW
}

// couiDesktopSidebar20 is the shell's navigation: brand, destinations in two
// groups, then settings and the connection state at the foot.
func (a *App) couiDesktopSidebar20(t *tokens60, h float32) {
	sideW, folded := a.desktopSideWidth20(), a.sidebarFolded60()
	nav := ui.Box().Key("side20-nav-landmark").Role(ui.RoleNavigation).Label("主导航").Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(sideW), s.Height(h))
	nav.Children(func() {
		ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(sideW), s.Height(h), s.Background(Col(t.sidebar))).DragWindow()
		ui.Box().Style(s.Position(s.Absolute), s.Left(sideW-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

		ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(12), s.Width(28), s.Height(28), s.Radius(themes.RadiusInset60), s.Background(Col(t.text))).IgnoreInput(true).Children(func() {
			icon60("island", 4, 4, 20, t.sidebar)
		})
		if !folded {
			label60("点屿", 52, 16, 15, t.text, 600, 80).IgnoreInput(true)
		}

		main := []navItem60{
			{PageOverview60, "概览", "overview"},
			{PageIsland60, "灵动岛", "island"},
		}
		if a.hubModuleEnabled("focus") {
			main = append(main, navItem60{PageFocus60, "专注与待办", "timer"})
		}
		extra := []navItem60{}
		if a.hubModuleEnabled("widgets") {
			extra = append(extra, navItem60{PageWidgets, "桌面组件", "layers"})
		}
		if a.hubModuleEnabled("quota") {
			extra = append(extra, navItem60{PageQuota60, "AI 额度", "gauge"})
		}
		if a.hubModuleEnabled("shelf") {
			extra = append(extra, navItem60{PageShelf60, "暂存与剪贴板", "widgets"})
		}
		if a.hubModuleEnabled("mail") {
			extra = append(extra, navItem60{PageMail60, "智能邮箱", "mail"})
		}
		if a.hubModuleEnabled("calendar") {
			extra = append(extra, navItem60{PageCalendar60, "日程日历", "calendar"})
		}
		if a.hubModuleEnabled("hydration") || a.hubModuleEnabled("sedentary") {
			extra = append(extra, navItem60{PageHydration60, "健康提醒", "water"})
		}
		if a.hubModuleEnabled("notifications") {
			extra = append(extra, navItem60{PageNotifications, "通知与 IM", "volume_up"})
		}
		if a.hubModuleEnabled("plugins") {
			extra = append(extra, navItem60{PagePlugins, "插件与 API", "puzzle"})
		}
		extra = append(extra, navItem60{PageModules60, "功能中心", "widgets"})

		footH := float32(56)
		sponsorReserve := float32(76)
		if folded {
			footH = 92
			sponsorReserve = 44
		}
		navTop := couiDesktopTopH + 10
		sponsorTop := h - footH - 46 - sponsorReserve
		navBottom := sponsorTop - 8
		navAvailH := max(float32(100), navBottom-navTop)
		sepH := float32(36)
		if folded {
			sepH = 20
		}
		totalNavH := float32(len(main)+len(extra))*40 + sepH + 8
		ui.ScrollView().Key("side20-nav-scroll").Scrollbars(false).Style(
			s.Position(s.Absolute), s.Left(0), s.Top(navTop), s.Width(sideW-1), s.Height(navAvailH),
		).Children(func() {
			ui.Box().Style(s.Width(sideW-1), s.Height(max(navAvailH, totalNavH))).Children(func() {
				y := float32(2)
				y = a.couiSideNavItems20(t, main, y, sideW)
				if folded {
					rule60(t, 16, y+8, sideW-32)
					y += 18
				} else {
					label60("扩展", 18, y+12, 12, t.muted, 500, 100).IgnoreInput(true)
					y += 34
				}
				a.couiSideNavItems20(t, extra, y, sideW)
			})
		})

		a.sidebarSponsorCard60(t, sponsorTop, sideW, folded)
		a.couiSideNavItems20(t, []navItem60{{PageSettings, "通用设置", "settings"}}, h-footH-46, sideW)
		rule60(t, 0, h-footH, sideW-1)
		a.sidebarFoot60(t, h-footH, sideW, folded)
	})
}

// sidebarSponsorCard60 在左侧导航栏「通用设置」正上方展示精致的赞助支持卡片，点击唤起原生双码赞助弹窗。
func (a *App) sidebarSponsorCard60(t *tokens60, y, sideW float32, folded bool) {
	if folded {
		btn := ui.ButtonBase().Key("side20-sponsor").Style(
			s.Position(s.Absolute), s.Left(8), s.Top(y+4), s.Width(sideW-17), s.Height(36),
			s.Radius(themes.RadiusControl60), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
			s.Background(AlphaCol(0xF59E0B, 0.14)), s.Hover(s.Background(AlphaCol(0xF59E0B, 0.24))),
			s.Pressed(s.Scale(0.95)), ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		).Label("赞助支持点屿").Tooltip("赞助支持点屿 · 请开发者喝杯咖啡")
		btn.OnClick(func() {
			a.showSponsorDialog = true
			a.Refresh()
		})
		btn.Children(func() {
			icon60("favorite", (sideW-17-17)/2, (36-17)/2, 17, 0xF59E0B).IgnoreInput(true)
		})
		return
	}

	cardW := sideW - 20
	const cardH float32 = 66
	bg := AlphaCol(0xF59E0B, 0.08)
	hoverBg := AlphaCol(0xF59E0B, 0.14)
	borderCol := AlphaCol(0xF59E0B, 0.28)
	if a.Palette.Dark {
		bg = AlphaCol(0xF59E0B, 0.12)
		hoverBg = AlphaCol(0xF59E0B, 0.20)
		borderCol = AlphaCol(0xF59E0B, 0.34)
	}
	card := ui.ButtonBase().Key("side20-sponsor").Style(
		s.Position(s.Absolute), s.Left(10), s.Top(y+4), s.Width(cardW), s.Height(cardH),
		s.Radius(12), s.Cursor(s.CursorPointer),
		s.Background(bg), s.BorderWidth(1), s.BorderColor(borderCol),
		s.Hover(s.Background(hoverBg)), s.Pressed(s.Scale(0.98)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("赞助支持点屿").Tooltip("点击查看支付宝 / 微信赞赏码与答谢名单")
	card.OnClick(func() {
		a.showSponsorDialog = true
		a.Refresh()
	})
	card.Children(func() {
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(12), s.Top(16), s.Width(34), s.Height(34), s.Radius(10),
			s.Background(AlphaCol(0xF59E0B, 0.18)),
		).IgnoreInput(true).Children(func() {
			icon60("favorite", 8.5, 8.5, 17, 0xF59E0B).IgnoreInput(true)
		})
		label60("赞助支持点屿", 56, 13, 13, t.text, 600, cardW-66).IgnoreInput(true)
		label60("请开发者喝杯咖啡 ›", 56, 34, 11.5, t.secondary, 400, cardW-66).IgnoreInput(true)
	})
}

// sidebarFoot60 shows the live connection state and the theme switch.
func (a *App) sidebarFoot60(t *tokens60, y, sideW float32, folded bool) {
	dot, text := t.green, "灵动岛运行中"
	if !a.Connected {
		dot, text = t.orange, "等待连接"
	}
	w := sideW - 60
	if folded {
		w = 40
	}
	status := ui.ButtonBase().Key("side20-status").Style(
		s.Position(s.Absolute), s.Left(8), s.Top(y+8), s.Width(w), s.Height(40), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(hoverFill60(t))), ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("灵动岛状态与快捷帮助").Tooltip(text + "，点击查看教程")
	status.OnClick(func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	status.Children(func() {
		if folded {
			ui.Box().Style(s.Position(s.Absolute), s.Left(16), s.Top(16), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(dot))).IgnoreInput(true)
			return
		}
		ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top(9), s.Width(7), s.Height(7), s.Radius(3.5), s.Background(Col(dot))).IgnoreInput(true)
		label60(text, 26, 4, 12, t.text, 500, w-30).IgnoreInput(true)
		if version := stateString(a.State, "", "version"); version != "" {
			label60("版本 "+version, 26, 20, 12, t.muted, 400, w-30).IgnoreInput(true)
		}
	})

	themeX, themeY := sideW-46, y+11
	if folded {
		themeX, themeY = 11, y+50
	}
	shellIconButton60(t, "side20-theme-toggle", "切换深浅主题", darkModeIcon(a.Palette.Dark), themeX, themeY, 34, func() {
		a.toggleDark()
		a.requestRebuild()
	})
}

func shellIconButton60(t *tokens60, key, label, icon string, x, y, size float32, onClick func()) {
	btn := ui.ButtonBase().Key(key).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size), s.Radius(themes.RadiusControl60),
		s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(hoverFill60(t))), s.Pressed(s.Scale(0.94)), ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label(label).Tooltip(label)
	btn.OnClick(onClick)
	btn.Children(func() {
		ui.Icon(Symbol(icon)).Style(s.FontSize(16), s.TextColor(Col(t.secondary)))
	})
}

// couiSideNavItems20 lays out one group of destinations and returns its end.
func (a *App) couiSideNavItems20(t *tokens60, items []navItem60, y, sideW float32) float32 {
	const itemH, pitch float32 = 36, 40
	folded := a.sidebarFolded60()
	itemW := sideW - 17
	for i, item := range items {
		item := item
		selected := a.navSelected60(item.page) && strings.TrimSpace(a.topSearchQuery20) == ""
		btn := ui.ButtonBase().Key(fmt.Sprintf("side20-nav-%d", item.page)).Style(
			s.Position(s.Absolute), s.Left(8), s.Top(y+float32(i)*pitch), s.Width(itemW), s.Height(itemH),
			s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer), s.Pressed(s.Scale(0.98)),
			ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		).Label(item.label).AccessSelected(selected)
		ink, weight := t.secondary, 400
		if selected {
			ink, weight = t.blue, 500
			btn.Current(ui.CurrentPage)
			btn.Style(s.Background(activeFill60(t)))
		} else {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		if folded {
			btn.Tooltip(item.label)
		}
		btn.OnClick(func() {
			a.topSearchQuery20 = ""
			if item.page == PageSettings {
				a.openSettings(TabRoot)
			} else {
				a.navigate(item.page)
			}
		})
		btn.Children(func() {
			if folded {
				icon60(item.icon, (itemW-18)/2, 9, 18, ink).IgnoreInput(true)
				return
			}
			icon60(item.icon, 11, 9, 18, ink).IgnoreInput(true)
			label60(item.label, 40, 9, 13.5, ink, weight, itemW-48).IgnoreInput(true)
		})
	}
	return y + float32(len(items))*pitch
}

// couiDesktopHeader20 is the page bar: sidebar fold, title, page actions,
// search and the window buttons.
func (a *App) couiDesktopHeader20(t *tokens60, w float32) {
	sideW := a.desktopSideWidth20()
	banner := ui.Box().Key("header20-banner-landmark").Role(ui.RoleBanner).Label("顶部工具栏").Style(s.Position(s.Absolute), s.Left(sideW), s.Top(0), s.Width(w-sideW), s.Height(couiDesktopTopH))
	banner.Children(func() {
		barW := w - sideW
		ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(barW), s.Height(couiDesktopTopH)).DragWindow()
		rule60(t, 0, couiDesktopTopH-1, barW)

		x := float32(20)
		if w >= sidebarFoldW60 {
			shellIconButton60(t, "side20-brand-toggle", "展开或收起导航栏", "panel_left", 12, 10, 32, func() {
				a.sidebarFolded20 = !a.sidebarFolded20
				a.requestRebuild()
			})
			x = 54
		}
		searching := strings.TrimSpace(a.topSearchQuery20) != ""

		caption60(t, barW-74, 12, "minimize", false, func() {
			if a.Win != nil {
				a.Win.Minimize()
			}
		})
		caption60(t, barW-40, 12, "close", true, func() {
			if a.Win != nil {
				a.Win.Hide()
			}
		})

		const barY, barH float32 = 10, 32
		searchW := float32(200)
		if w < sidebarFoldW60 {
			searchW = 148
		}
		searchX := barW - 88 - searchW
		actionsRight := searchX - 10
		a.headerSearch60(t, searchX, barY, searchW, barH, searching)

		if searching {
			headingLevel60("全局搜索", x, 16, 15, t.text, 110, 1)
			label60("查找页面、功能与设置", x+74, 18, 12, t.muted, 400, max(100, actionsRight-x-150))
			Button60(t, "取消搜索", actionsRight-60, barY, 60, barH, "取消", "", ButtonKindSecondary, true, func() {
				a.topSearchQuery20 = ""
			})
			return
		}
		title, subtitle := a.title60(a.Page)
		headingLevel60(title, x, 16, 15, t.text, 160, 1)
		tw := textWidth60(title, 15)
		if room := actionsRight - (x + tw + 14) - 240; room > 88 {
			label60(subtitle, x+tw+10, 18, 12, t.muted, 400, room)
		}
		a.couiPageActions20(t, a.Page, actionsRight, barY)
	})
}

func (a *App) headerSearch60(t *tokens60, x, y, w, h float32, searching bool) {
	box := ui.Box().Role(ui.RoleSearch).Label("全局搜索").Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(themes.RadiusControl60), s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t))
	if searching {
		box.Style(s.BorderColor(Col(t.blue)))
	}
	box.Children(func() {
		icon60("search", 10, 8, 15, t.muted).IgnoreInput(true)
		inputW := w - 42
		if searching {
			inputW -= 20
		}
		query := ui.NewSignal(a.topSearchQuery20)
		ui.Effect(func() {
			if v := query.Get(); v != a.topSearchQuery20 {
				a.topSearchQuery20 = v
				a.requestRebuild()
			}
		})
		ui.TextInputBase(query).
			Placeholder("搜索功能与设置…").Style(s.Position(s.Absolute), s.Left(32), s.Top(6), s.Width(inputW), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label("搜索功能与设置")
		if searching {
			clr := ui.ButtonBase().Key("side-search-clear").Style(s.Position(s.Absolute), s.Left(w-26), s.Top(5), s.Width(20), s.Height(20), s.Radius(themes.RadiusTag60),
				s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer), s.Hover(s.Background(hoverFill60(t)))).Label("清除搜索")
			clr.OnClick(func() {
				a.topSearchQuery20 = ""
				a.requestRebuild()
			})
			clr.Children(func() {
				ui.Icon(Symbol("close")).Style(s.FontSize(12), s.TextColor(Col(t.secondary)))
			})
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
		{"概览", "音乐控制、用机时长、今日待办、专注计时与系统状态一览", "首页 主页 功能概览 音乐 用机 日历 状态", "页面", func() {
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
		{"灵动岛材质、光效与排版", "调整胶囊尺寸、磨砂玻璃/液态玻璃、光效与弹簧曲线", "材质 磨砂 液态 玻璃 莫奈 取色 光效 动效 尺寸 排版 灵动岛", "页面", func() {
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
		{"暂存架与剪贴板", "可视化文件暂存架、剪贴板历史搜索流与通知收件箱工作台", "效率 暂存架 文件 拖放 剪贴板 历史 隐私 收件箱 通知 验证码", "扩展", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageShelf60)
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
			chip60(t, res.badge, w-92, 19, 46, 22, t.secondary, false)
			icon60("chevron_right", w-32, 22, 16, t.muted).IgnoreInput(true)
		})
	}
	return cursor + cardH
}

// couiPageActions20 在单行顶栏右侧放置页面主操作胶囊。
func (a *App) couiPageActions20(t *tokens60, page int, right, y float32) {
	switch page {
	case PageHome, PageOverview60:
		const buttonW = 78
		Button60(t, "编辑布局", right-buttonW, y, buttonW, 32, "编辑布局", "", 1, true, func() {
			a.layoutEdit60 = true
			a.layoutDraft60 = a.visibleCards60()
			a.requestRebuild()
		})
	case PageShelf60:
		cfgLabel := "参数设置"
		if a.shelfConfigOpen60 {
			cfgLabel = "收起设置"
		}
		Button60(t, "暂存架参数设置", right-86, y, 86, 32, cfgLabel, "sliders", 1, true, func() {
			a.shelfConfigOpen60 = !a.shelfConfigOpen60
			a.requestRebuild()
		})
	case PageIsland60:
		Button60(t, "30 秒教程", right-180, y, 90, 32, "30 秒教程", "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		Button60(t, "恢复默认", right-82, y, 82, 32, "恢复默认", "", 1, true, func() {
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
		Button60(t, "30 秒教程", right-92, y, 92, 32, "30 秒教程", "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
	case PageSettings:
		Button60(t, "关闭设置", right-72, y, 72, 32, "返回", "", 1, true, a.closeSettings).Label("关闭设置")
	case PageFocus60, PageFocus, PageTodos:
		weekLabel := "本周复盘"
		if a.focusView60 == 1 {
			weekLabel = "返回今日"
		}
		Button60(t, "本周概览", right-192, y, 88, 32, weekLabel, "", 1, true, func() {
			if a.focusView60 == 1 {
				a.focusView60 = 0
				a.todoFilter60 = 0
			} else {
				a.focusView60 = 1
			}
			a.requestRebuild()
		})
		Button60(t, "新建待办", right-96, y, 96, 32, "新建待办", "add", 0, true, func() {
			a.openTodoDialog("")
		})
	case PageQuota60:
		const addW = 92
		Button60(t, "添加来源", right-addW, y, addW, 32, "添加来源", "add", 0, true, func() {
			a.quotaSources.open = true
			a.Refresh()
		})
	case PageMail60:
		label := "添加邮箱"
		if len(a.mail.accounts) > 0 {
			label = "管理账户"
		}
		Button60(t, "添加邮箱", right-96, y, 96, 32, label, "plus", 0, true, func() {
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
