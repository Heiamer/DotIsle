package ui

import (
	"fmt"
	"strings"

	"dotisle/settings/themes"

	crychicbtn "github.com/ELY-Open-Source/CrychicUI/button"
	crychicfb "github.com/ELY-Open-Source/CrychicUI/feedback"
	crychicinput "github.com/ELY-Open-Source/CrychicUI/input"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	couiDesktopSideW         float32 = 60  // icon rail
	couiDesktopSideExpandedW float32 = 220 // icons with labels, the default
	couiDesktopTopH          float32 = 58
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

// couiDesktopSidebar20 is the shell's navigation: brand, destinations grouped by
// purpose, then the feature hub, settings and connection state at the foot.
func (a *App) couiDesktopSidebar20(t *tokens60, h float32) {
	sideW, folded := a.desktopSideWidth20(), a.sidebarFolded60()
	sideBg := ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(sideW), s.Height(h), s.Background(Col(t.sidebar))).DragWindow()
	if a.Win != nil {
		st := a.signals()
		sideBg.OnPointerMove(func(lx, ly float32) {
			wx, wy := sideBg.LocalToWindow(lx, ly)
			st.ptrX, st.ptrY, st.ptrInside = wx, wy, true
		})
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	ui.Box().Style(s.Position(s.Absolute), s.Left(16), s.Top(15), s.Width(28), s.Height(28), s.Radius(themes.RadiusControl60), s.Background(Col(t.text))).IgnoreInput(true).Children(func() {
		icon60("island", 4, 4, 20, t.sidebar)
	})
	if !folded {
		heading60("点屿", 54, 19, 15.5, t.text, 96).IgnoreInput(true)
	}

	groups := a.sideNavGroups60()
	count := 0
	for _, group := range groups {
		count += len(group.items)
	}

	footH, sponsorReserve, sepH := float32(58), float32(84), float32(34)
	if folded {
		footH, sponsorReserve, sepH = 92, 82, 12
	}
	const pinnedPitch float32 = 42
	pinned := []navItem60{{PageModules60, "功能中心", "widgets"}, {PageSettings, "通用设置", "settings"}}
	pinnedTop := h - footH - float32(len(pinned))*pinnedPitch - 6
	navTop := couiDesktopTopH + 8
	sponsorTop := pinnedTop - sponsorReserve
	navAvailH := max(float32(100), sponsorTop-10-navTop)
	fixedH := float32(len(groups)-1)*sepH + 4
	// Rows tighten before the list has to scroll.
	pitch := min(float32(42), max(float32(34), (navAvailH-fixedH)/float32(max(count, 1))))
	totalNavH := float32(count)*pitch + fixedH

	navScrollSt := a.namedScroll("side20-nav-scroll")
	navScroller := ui.ScrollView().Key("side20-nav-scroll").Scrollbars(false).TrackScroll(navScrollSt).Style(
		s.Position(s.Absolute), s.Left(0), s.Top(navTop), s.Width(sideW-1), s.Height(navAvailH),
	)
	if a.Win != nil {
		attachSmoothWheel(&navScroller, navScrollSt, 2.2)
	}
	navScroller.Children(func() {
		ui.Box().Style(s.Width(sideW-1), s.Height(max(navAvailH, totalNavH))).Children(func() {
			y := float32(2)
			for _, group := range groups {
				if group.name != "" {
					if folded {
						rule60(t, 16, y+sepH/2-2, sideW-32)
					} else {
						label60(group.name, 20, y+11, 12, t.muted, 600, 100).IgnoreInput(true)
					}
					y += sepH
				}
				y = a.couiSideNavItems20(t, group.items, y, sideW, pitch)
			}
		})
	})

	a.sidebarSponsorCard60(t, sponsorTop, sideW, folded)
	a.couiSideNavItems20(t, pinned, pinnedTop, sideW, pinnedPitch)
	rule60(t, 0, h-footH, sideW-1)
	a.sidebarFoot60(t, h-footH, sideW, folded)
}

type navGroup60 struct {
	name  string
	items []navItem60
}

// sideNavGroups60 lists the enabled destinations by purpose. The feature hub
// and settings are pinned below the list, so they never scroll out of reach.
func (a *App) sideNavGroups60() []navGroup60 {
	all := []struct {
		name  string
		items []struct {
			on   bool
			item navItem60
		}
	}{
		{"", []struct {
			on   bool
			item navItem60
		}{
			{true, navItem60{PageIsland60, "灵动岛", "island"}},
			{a.hubModuleEnabled("widgets"), navItem60{PageWidgets, "桌面组件", "layers"}},
		}},
		{"效率", []struct {
			on   bool
			item navItem60
		}{
			{a.hubModuleEnabled("focus"), navItem60{PageFocus60, "专注与待办", "timer"}},
			{a.hubModuleEnabled("calendar"), navItem60{PageCalendar60, "日程日历", "calendar"}},
			{a.hubModuleEnabled("mail"), navItem60{PageMail60, "智能邮箱", "mail"}},
			{a.hubModuleEnabled("shelf"), navItem60{PageShelf60, "暂存与剪贴板", "clipboard"}},
		}},
		{"提醒与监控", []struct {
			on   bool
			item navItem60
		}{
			{a.hubModuleEnabled("notifications"), navItem60{PageNotifications, "通知与 IM", "bell"}},
			{a.hubModuleEnabled("hydration") || a.hubModuleEnabled("sedentary"), navItem60{PageHydration60, "健康提醒", "water"}},
			{a.hubModuleEnabled("quota"), navItem60{PageQuota60, "AI 额度", "gauge"}},
		}},
	}
	groups := make([]navGroup60, 0, len(all))
	for _, spec := range all {
		group := navGroup60{name: spec.name}
		for _, entry := range spec.items {
			if entry.on {
				group.items = append(group.items, entry.item)
			}
		}
		if len(group.items) > 0 {
			groups = append(groups, group)
		}
	}
	return groups
}

// sidebarSponsorCard60 在左侧导航栏底部以克制双单行入口呈现「意见与反馈」与「赞助支持点屿」。
func (a *App) sidebarSponsorCard60(t *tokens60, y, sideW float32, folded bool) {
	if folded {
		fb := ui.ButtonBase().Key("side20-feedback").Style(
			s.Position(s.Absolute), s.Left(10), s.Top(y+4), s.Width(sideW-21), s.Height(36),
			s.Radius(themes.RadiusControl60), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
			s.Background(s.Transparent), s.Hover(s.Background(hoverFill60(t))),
			s.Pressed(s.Scale(0.95)), poseOnlySnappy,
		).Label("意见与反馈").Tooltip("意见与反馈 · 打开点屿官方反馈问卷")
		fb.OnClick(func() {
			playOpenCue()
			a.openFeedbackPage60()
		})
		fb.Children(func() {
			icon60("mail", (sideW-21-17)/2, (36-17)/2, 17, t.blue).IgnoreInput(true)
		})

		btn := ui.ButtonBase().Key("side20-sponsor").Style(
			s.Position(s.Absolute), s.Left(10), s.Top(y+42), s.Width(sideW-21), s.Height(36),
			s.Radius(themes.RadiusControl60), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
			s.Background(s.Transparent), s.Hover(s.Background(hoverFill60(t))),
			s.Pressed(s.Scale(0.95)), poseOnlySnappy,
		).Label("赞助支持点屿").Tooltip("赞助支持点屿 · 请开发者喝杯咖啡")
		btn.OnClick(func() {
			playOpenCue()
			a.showSponsorDialog = true
			a.Refresh()
		})
		btn.Children(func() {
			icon60("favorite", (sideW-21-17)/2, (36-17)/2, 17, 0xF59E0B).IgnoreInput(true)
		})
		return
	}

	const padX float32 = 12
	itemW, itemH := sideW-padX*2-1, float32(36)
	fbSelected := a.Page == PageSettings && settingLeaf(a.SettingsTab) == tabFeedback60
	fb := ui.ButtonBase().Key("side20-feedback").Style(
		s.Position(s.Absolute), s.Left(padX), s.Top(y+4), s.Width(itemW), s.Height(itemH),
		s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Background(s.Transparent), s.Hover(s.Background(hoverFill60(t))),
		s.Pressed(s.Scale(0.98)), poseOnlySnappy,
	).Label("意见与反馈").Tooltip("直达点屿官方腾讯反馈问卷")
	if fbSelected {
		fb.Style(s.Background(activeFill60(t)))
	}
	fb.OnClick(func() {
		playOpenCue()
		a.openFeedbackPage60()
	})
	fb.Children(func() {
		ink := t.secondary
		weight := 500
		if fbSelected {
			ink, weight = t.blue, 600
		}
		icon60("mail", 11, (itemH-17)/2, 17, t.blue).IgnoreInput(true)
		label60("意见与反馈", 40, (itemH-18)/2, 13, ink, weight, itemW-52).IgnoreInput(true)
	})

	card := ui.ButtonBase().Key("side20-sponsor").Style(
		s.Position(s.Absolute), s.Left(padX), s.Top(y+42), s.Width(itemW), s.Height(itemH),
		s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Background(s.Transparent), s.Hover(s.Background(hoverFill60(t))),
		s.Pressed(s.Scale(0.98)), poseOnlySnappy,
	).Label("赞助支持点屿").Tooltip("点击查看支付宝 / 微信赞赏码与答谢名单")
	card.OnClick(func() {
		playOpenCue()
		a.showSponsorDialog = true
		a.Refresh()
	})
	card.Children(func() {
		icon60("favorite", 11, (itemH-17)/2, 17, 0xF59E0B).IgnoreInput(true)
		label60("赞助支持点屿", 40, (itemH-18)/2, 13, t.secondary, 500, itemW-52).IgnoreInput(true)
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
	tooltip := text + "，点击查看教程"
	if !a.Connected {
		tooltip = text + "，点击打开离线恢复面板"
	}
	status := ui.ButtonBase().Key("side20-status").Style(
		s.Position(s.Absolute), s.Left(8), s.Top(y+8), s.Width(w), s.Height(40), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(hoverFill60(t))), s.Pressed(s.Scale(0.98)), poseOnlySnappy,
	).Label("灵动岛状态与快捷帮助").Tooltip(tooltip)
	status.OnClick(func() {
		playOpenCue()
		a.handleSidebarStatusClick()
	})
	status.Children(func() {
		if folded {
			ui.Box().Style(s.Position(s.Absolute), s.Left(16), s.Top(16), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(dot))).IgnoreInput(true)
			return
		}
		connState := func() crychicfb.Connection {
			if a.Connected {
				return crychicfb.Online
			}
			if t.reducedMotion || ui.Current().Preferences().ReduceMotion {
				return crychicfb.Offline
			}
			return crychicfb.Reconnecting
		}
		crychicfb.ConnectionStatus(connState, crychicfb.ConnectionStatusOptions{
			Online:       "灵动岛运行中",
			Reconnecting: "等待连接",
			Offline:      "等待连接",
		}).Style(s.Position(s.Absolute), s.Left(8), s.Top(3), s.Font(UIFont), s.FontSize(12), s.TextColor(Col(t.text))).IgnoreInput(true)
		if version := stateString(a.State, "", "version"); version != "" {
			label60("版本 "+version, 22, 21, 11.5, t.muted, 400, w-26).IgnoreInput(true)
		}
	})

	themeX, themeY := sideW-46, y+11
	if folded {
		themeX, themeY = 11, y+50
	}
	darkSig := ui.NewSignal(a.Palette.Dark)
	crychicbtn.ThemeToggle(darkSig, crychicbtn.ThemeToggleOptions{Label: "切换深浅主题"}).Key("side20-theme-toggle").Style(
		s.Position(s.Absolute), s.Left(themeX), s.Top(themeY), s.Width(34), s.Height(34),
		s.Radius(themes.RadiusControl60), s.Background(s.Transparent), s.BorderWidth(0),
		s.Hover(s.Background(hoverFill60(t))), poseOnlySnappy,
	).OnChange(func() {
		a.toggleDark()
		a.requestRebuild()
	})
}

func shellIconButton60(t *tokens60, key, label, icon string, x, y, size float32, onClick func()) {
	act := func() {}
	if onClick != nil {
		act = onClick
	}
	crychicbtn.IconButton(label, mapIconToCrychicLucide(icon), act).Key(key).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size),
		s.Padding(0), s.Radius(themes.RadiusControl60), s.Background(s.Transparent), s.BorderWidth(0),
		s.TextColor(Col(t.secondary)), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(hoverFill60(t))), s.Pressed(s.Scale(0.94)), poseOnlySnappy,
	)
}

// couiSideNavItems20 lays out one group of destinations and returns its end.
func (a *App) couiSideNavItems20(t *tokens60, items []navItem60, y, sideW, pitch float32) float32 {
	itemH := pitch - 4
	folded := a.sidebarFolded60()
	padX := float32(12)
	if folded {
		padX = 10
	}
	itemW := sideW - padX*2 - 1
	selectedIdx := -1
	searching := strings.TrimSpace(a.topSearchQuery20) != ""
	for i, item := range items {
		if a.navSelected60(item.page) && !searching {
			selectedIdx = i
			break
		}
	}
	if selectedIdx >= 0 && len(items) > 1 {
		c := ui.Current()
		springKey := fmt.Sprintf("side20-pill-%d", items[0].page)
		// Spring the row, not the position: the group itself moves with the window height.
		rowPos := namedSpringValue(springKey, float32(selectedIdx), motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
		rowPos = clampF32(rowPos, 0, float32(len(items)-1))
		pillY := y + pitch*rowPos
		ui.Box().Key(springKey+"-bg").Style(
			s.Position(s.Absolute), s.Left(padX), s.Top(pillY), s.Width(itemW), s.Height(itemH),
			s.Radius(themes.RadiusControl60), s.Background(activeFill60(t)),
		).IgnoreInput(true)
		if !folded {
			ui.Box().Key(springKey+"-bar").Style(
				s.Position(s.Absolute), s.Left(padX), s.Top(pillY+10), s.Width(3), s.Height(itemH-20),
				s.Radius(1.5), s.Background(Col(t.blue)),
			).IgnoreInput(true)
		}
	}
	for i, item := range items {
		item := item
		selected := i == selectedIdx
		btn := ui.ButtonBase().Key(fmt.Sprintf("side20-nav-%d", item.page)).Style(
			s.Position(s.Absolute), s.Left(padX), s.Top(y+float32(i)*pitch), s.Width(itemW), s.Height(itemH),
			s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer), s.Pressed(s.Scale(0.98)),
			poseOnlySnappy,
		).Label(item.label).AccessSelected(selected)
		ink, weight := t.secondary, 400
		if selected {
			ink, weight = t.blue, 600
			if len(items) == 1 {
				btn.Style(s.Background(activeFill60(t)))
			}
		} else {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		if folded {
			btn.Tooltip(item.label)
		}
		if a.Win != nil {
			st := a.signals()
			btn.OnPointerMove(func(lx, ly float32) {
				wx, wy := btn.LocalToWindow(lx, ly)
				st.ptrX, st.ptrY, st.ptrInside = wx, wy, true
			})
		}
		btn.OnClick(func() {
			playSelectCue()
			a.topSearchQuery20 = ""
			if item.page == PageSettings {
				a.openSettings(TabRoot)
			} else {
				a.navigate(item.page)
			}
		})
		btn.Children(func() {
			if folded {
				icon60(item.icon, (itemW-18)/2, (itemH-18)/2, 18, ink).IgnoreInput(true)
				return
			}
			icon60(item.icon, 11, (itemH-18)/2, 18, ink).IgnoreInput(true)
			label60(item.label, 40, (itemH-18)/2, 13.5, ink, weight, itemW-48).IgnoreInput(true)
		})
	}
	return y + float32(len(items))*pitch
}

// couiDesktopHeader20 is the page bar: sidebar fold, title, page actions,
// search and the window buttons.
func (a *App) couiDesktopHeader20(t *tokens60, w float32) {
	sideW := a.desktopSideWidth20()
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW), s.Top(0), s.Width(w-sideW), s.Height(couiDesktopTopH), s.Background(Col(t.canvas))).DragWindow()
	rule60(t, sideW, couiDesktopTopH-1, w-sideW)

	x := sideW + themes.PageX60
	if w >= sidebarFoldW60 {
		shellIconButton60(t, "side20-brand-toggle", "展开或收起导航栏", "panel_left", sideW+16, 13, 32, func() {
			a.sidebarFolded20 = !a.sidebarFolded20
			a.requestRebuild()
		})
		x = sideW + 58
	}
	searching := strings.TrimSpace(a.topSearchQuery20) != ""

	caption60(t, w-76, 15, "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(t, w-42, 15, "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})

	const barY, barH float32 = 13, 32
	searchW := float32(216)
	if w < sidebarFoldW60 {
		searchW = 156
	}
	searchX := w - 92 - searchW
	actionsRight := searchX - 12
	a.headerSearch60(t, searchX, barY, searchW, barH, searching)

	if searching {
		heading60("全局搜索", x, 19, 16, t.text, 110)
		label60("查找页面、功能与设置", x+78, 21, 12.5, t.muted, 400, max(100, actionsRight-x-150))
		Button60(t, "取消搜索", actionsRight-64, barY, 64, barH, "取消", "", ButtonKindSecondary, true, func() {
			a.topSearchQuery20 = ""
			a.namedStringSignal("top-search-20", "")
			a.requestRebuild()
		})
		return
	}
	title, subtitle := a.title60(a.Page)
	heading60(title, x, 19, 16, t.text, 180)
	tw := textWidth60(title, 16)
	if room := actionsRight - (x + tw + 16) - 230; room > 96 {
		label60(subtitle, x+tw+14, 21, 12.5, t.muted, 400, room)
	}
	a.couiPageActions20(t, a.Page, actionsRight, barY)
}

func (a *App) headerSearch60(t *tokens60, x, y, w, h float32, searching bool) {
	query := a.namedStringSignal("top-search-20", a.topSearchQuery20)
	searchBox := crychicinput.SearchInput(query, crychicinput.SearchInputOptions{
		Placeholder: "搜索功能与设置",
	}).Key("top-search-20").Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(h/2), s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t),
		s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)),
	)
	if searching {
		searchBox.Style(s.BorderColor(Col(t.blue)))
	}
	searchBox.OnChange(func() {
		if v := query.Peek(); v != a.topSearchQuery20 {
			a.topSearchQuery20 = v
			a.requestRebuild()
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
		{"用机时长与日历", "今日用机时长、系统状态与月历", "首页 主页 概览 用机 日历 天气 电量 CPU", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageFocus60)
		}},
		{"功能中心", "启用、停用或配置功能", "扩展模块", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageModules60)
		}},
		{"通用设置", "管理应用偏好", "系统设置", "页面", func() {
			a.topSearchQuery20 = ""
			a.openSettings(TabRoot)
		}},
		{"灵动岛", "实时预览、外观圆角、顶距与上岛模块编排", "灵动岛 预览 形态 圆角 顶距 全屏", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageIsland60)
		}},
		{"灵动岛常驻与停靠", "空闲时的常驻内容、屏幕小条、任务栏嵌入与侧边停靠", "常驻 小条 停靠 贴边 任务栏 空闲 灵动岛", "页面", func() {
			a.topSearchQuery20 = ""
			a.showIslandGroup60(2, 1)
		}},
		{"多显示器与副屏灵动岛", "配置副屏镜像、仅主屏通知或跟随活动屏，支持逐屏全屏自动隐藏", "多显示器 副屏 双屏 路由 全屏 隐藏 灵动岛 交互 手势", "页面", func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(130)
		}},
		{"灵动岛材质、光效与排版", "调整胶囊尺寸、字体、磨砂玻璃/液态玻璃、光效与弹簧曲线", "材质 磨砂 液态 玻璃 莫奈 取色 光效 动效 尺寸 排版 紧凑 紧凑尺寸 恢复尺寸 字体 选择字体 更改字体 字体加载 灵动岛", "页面", func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(128)
		}},
		{"播放进度样式", "在动效预演中设置进度条和滑块", "进度条 滑块 音乐卡片", "页面", func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(tabIslandProgressStyles)
		}},
		{"意见与反馈", "打开官方腾讯问卷反馈问题与建议，并支持一键复制脱敏环境信息", "意见 反馈 问卷 bug 建议 腾讯问卷", "页面", func() {
			a.topSearchQuery20 = ""
			a.openFeedbackPage60()
		}},
		{"配置备份与恢复", "导出脱敏 JSON 备份、SHA-256 校验恢复或带自动回滚点的恢复出厂设置", "备份 导出 导入 恢复 重置 出厂设置 回滚 JSON", "设置", func() {
			a.topSearchQuery20 = ""
			a.openBackupSettings60()
		}},
	}
	if a.hubModuleEnabled("focus") {
		entries = append(entries, quickEntry{"专注与待办", "番茄钟、倒计时、秒表、工作流与待办清单", "专注 番茄钟 计时 待办 统计", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageFocus60)
		}})
	}
	if a.hubModuleEnabled("notifications") {
		entries = append(entries, quickEntry{"通知收件箱", "按未读或验证码回看系统通知", "收件箱 通知 验证码 未读", "页面", func() {
			a.topSearchQuery20 = ""
			a.notifTab60 = 1
			a.navigate(PageNotifications)
		}})
		entries = append(entries, quickEntry{"IM 消息聚合", "聚合微信、QQ、Discord、Telegram、钉钉、飞书与企业微信未读，支持 Windows UIA 正文读取", "IM 消息 聚合 微信 QQ Discord Telegram 钉钉 飞书 企业微信 UIA 正文 通知", "设置", func() {
			a.topSearchQuery20 = ""
			a.openSettings(tabMessages60)
		}})
	}
	if a.hubModuleEnabled("plugins") {
		entries = append(entries, quickEntry{"轻量插件卡片", "自动扫描本地只读沙箱插件目录，查看卡片状态与安全诊断日志", "插件 卡片 扩展 沙箱 manifest state JSON", "设置", func() {
			a.topSearchQuery20 = ""
			a.openSettings(tabExtensions)
		}})
	}
	if a.hubModuleEnabled("shelf") {
		entries = append(entries, quickEntry{"暂存架与剪贴板", "文件暂存拖放中转与剪贴板历史", "效率 暂存架 文件 拖放 剪贴板 历史 隐私", "扩展", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageShelf60)
		}})
	}
	if a.hubModuleEnabled("widgets") {
		entries = append(entries, quickEntry{"桌面组件", "添加与管理桌面小组件，支持流光玻璃、莫奈毛玻璃、色卡与纯色材质", "桌面 组件 小组件 天气 时钟 流光玻璃 莫奈毛玻璃", "页面", func() {
			a.topSearchQuery20 = ""
			a.navigate(PageWidgets)
		}})
	}
	for _, ext := range extensions60 {
		if ext.page == PageWidgets || !a.hubModuleEnabled(ext.id) {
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
				if tTab == 4 {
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
				poseOnlySnappy,
			).Label(res.title)
		if res.action != nil {
			act := res.action
			rowBtn.OnClick(func() {
				playSelectCue()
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

type pageAction60 struct {
	label, text, icon string
	kind              int
	run               func()
}

// buttonW60 is the width a Button60 needs to show its text in full.
func buttonW60(text, icon string) float32 {
	w := textWidth60(text, 13) + 28
	if icon != "" {
		w += 24
	}
	return w
}

// pageActions60 lays actions out right to left; the first one sits rightmost.
func pageActions60(t *tokens60, right, y float32, actions ...pageAction60) {
	for _, action := range actions {
		w := buttonW60(action.text, action.icon)
		Button60(t, action.label, right-w, y, w, 32, action.text, action.icon, action.kind, true, action.run).Label(action.label)
		right -= w + themes.SpaceSM60
	}
}

// couiPageActions20 在单行顶栏右侧放置页面主操作胶囊。
func (a *App) couiPageActions20(t *tokens60, page int, right, y float32) {
	tutorial := pageAction60{"30 秒教程", "30 秒教程", "play_arrow", ButtonKindSecondary, func() {
		a.startGestureTutorial()
		a.Refresh()
	}}
	switch page {
	case PageShelf60:
		pageActions60(t, right, y, pageAction60{"暂存架参数设置", boolText(a.shelfConfigOpen60, "收起设置", "参数设置"), "sliders", ButtonKindSecondary, func() {
			a.shelfConfigOpen60 = !a.shelfConfigOpen60
			a.requestRebuild()
		}})
	case PageIsland60:
		pageActions60(t, right, y, pageAction60{"恢复默认", "恢复默认", "", ButtonKindSecondary, func() {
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
		}}, tutorial)
	case PageModules60:
		if a.hubModuleEnabled("plugins") {
			pageActions60(t, right, y, pageAction60{"管理插件", "管理插件", "puzzle", ButtonKindSecondary, func() {
				a.openSettings(tabExtensions)
			}}, tutorial)
			return
		}
		pageActions60(t, right, y, tutorial)
	case PageSettings:
		pageActions60(t, right, y, pageAction60{"关闭设置", "返回", "", ButtonKindSecondary, a.closeSettings})
	case PageFocus60, PageFocus, PageTodos:
		pageActions60(t, right, y, pageAction60{"新建待办", "新建待办", "add", ButtonKindPrimary, func() {
			a.openTodoDialog("")
		}}, pageAction60{"本周概览", boolText(a.focusView60 == 1, "返回今日", "本周复盘"), "", ButtonKindSecondary, func() {
			if a.focusView60 == 1 {
				a.focusView60 = 0
				a.todoFilter60 = 0
			} else {
				a.focusView60 = 1
			}
			a.requestRebuild()
		}})
	case PageNotifications:
		paused := a.notificationsPaused()
		pageActions60(t, right, y, pageAction60{"通知设置", "通知设置", "settings", ButtonKindSecondary, func() {
			a.openSettings(242)
		}}, pageAction60{boolText(paused, "恢复通知", "暂停通知"), boolText(paused, "恢复通知", "暂停通知"), boolText(paused, "play_arrow", "pause"), ButtonKindSecondary, func() {
			a.pushNative("PauseNotifications", !paused)
		}})
	case PageQuota60:
		state, settings := a.quotaState60()
		if settings["enabled"] == true && len(quotaReadings60(state)) > 0 {
			busy := state["pending"] == true
			w := buttonW60("全部刷新", "restart_alt")
			Button60(t, "立即刷新全部", right-w, y, w, 32, boolText(busy, "正在读取", "全部刷新"), "restart_alt", ButtonKindSecondary, a.Connected && !busy, func() {
				a.command("aiQuotaRefresh", nil)
			}).Label("立即刷新全部")
		}
	case PageMail60:
		if len(a.mail.accounts) == 0 {
			pageActions60(t, right, y, pageAction60{"添加邮箱", "添加邮箱", "plus", ButtonKindPrimary, func() {
				a.mail.clearForm()
				a.mail.adding, a.mail.managing, a.mail.status = true, false, ""
				a.mailOpen = true
				a.Refresh()
			}})
		}
	case PageCalendar60:
		a.calendarHeader60(t, right, y)
	}
}
