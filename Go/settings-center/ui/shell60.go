// DotIsle 1.0 control-center shell (B-E). The 6.0 shell is a persistent
// sidebar plus a compact inline header; every page below it is production UI
// driven by the live island snapshot. The legacy 5.x shell in root.go remains
// selectable for regression tests.
package ui

import (
	"dotisle/settings/themes"
	"fmt"
	"math"
	"strings"
	"sync/atomic"
	"time"

	"github.com/egoist/mygo/ui"
)

const (
	sidebarW60     float32 = 220
	contentX60     float32 = sidebarW60 + 24
	contentTop60   float32 = 72
	contentEnd60   float32 = 24
	sidebarItemH60 float32 = 40
	sidebarPitch60 float32 = 44
)

// tokens60 从 themes.Tokens60 派生 COUI 17 (ColorOS 17) 控制中心所需的全部语义与中性色令牌。
type tokens60 struct {
	canvas, sidebar, surface, inset, control, controlSelected uint32
	text, secondary, muted                                    uint32
	blue, onBlue                                              uint32
	focus, water, green, orange, red, music                   uint32
	border, hover, rowActive, switchOff                       uint32
	dark, reducedMotion, highContrast                         bool
	spec                                                      themes.Palette60
}

func theme60(p *Palette) tokens60 {
	spec := themes.Tokens60(p.Dark)
	border := themes.BlendAlpha60(spec.BorderSurface, spec.BgSurface)
	hover := themes.BlendAlpha60(spec.BgRowHover, spec.BgSidebar)
	rowActive := themes.BlendAlpha60(spec.BgRowActive, spec.BgSidebar)
	if p.HighContrast {
		spec = themes.HighContrastTokens60(p.Dark)
		border = spec.BorderSurface.RGB
		hover = spec.BgRowHover.RGB
		rowActive = spec.BgRowActive.RGB
	} else if p.DynamicColor {
		s := p.Scheme
		spec.BgCanvas, spec.BgSidebar, spec.BgSurface = s.Surface, s.Container, s.Container
		spec.BgInset, spec.BgControl, spec.BgControlSelected = s.High, s.SecondaryContainer, s.PrimaryContainer
		spec.TextPrimary, spec.TextSecondary, spec.TextTertiary = s.OnSurface, s.OnSurfaceVariant, s.OnSurfaceVariant
		spec.Accent, spec.AccentTextOn, spec.SwitchTrackOff = s.Primary, s.OnPrimary, s.Outline
		spec.SemCritical = s.Error
		spec.BorderSurface = themes.AlphaColor60{RGB: s.OutlineVariant, Alpha: 1}
		spec.Divider = spec.BorderSurface
		border, hover, rowActive = s.OutlineVariant, s.High, s.PrimaryContainer
	}
	return tokens60{
		canvas:          spec.BgCanvas,
		sidebar:         spec.BgSidebar,
		surface:         spec.BgSurface,
		inset:           spec.BgInset,
		control:         spec.BgControl,
		controlSelected: spec.BgControlSelected,
		text:            spec.TextPrimary,
		secondary:       spec.TextSecondary,
		muted:           spec.TextTertiary,
		blue:            spec.Accent,
		onBlue:          spec.AccentTextOn,
		focus:           spec.SemFocus,
		water:           spec.SemWater,
		green:           spec.SemHealth,
		orange:          spec.SemWarning,
		red:             spec.SemCritical,
		music:           spec.SemMusic,
		border:          border,
		hover:           hover,
		rowActive:       rowActive,
		switchOff:       spec.SwitchTrackOff,
		dark:            spec.Dark,
		reducedMotion:   p.ReducedMotion,
		highContrast:    p.HighContrast,
		spec:            spec,
	}
}

func syncSchemeFromTokens60(s *themes.Scheme, t *tokens60) {
	s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
	s.OnSurface, s.OnSurfaceVariant, s.Outline, s.OutlineVariant = t.text, t.secondary, t.border, t.border
	s.Primary, s.OnPrimary, s.PrimaryContainer, s.OnPrimaryContainer = t.blue, t.onBlue, t.rowActive, t.text
	s.OnSecondaryContainer, s.TertiaryContainer, s.OnTertiaryContainer, s.Error = t.text, t.inset, t.text, t.red
}

var view60PanicCount atomic.Int64

func (a *App) view60(c *ui.Context) {
	defer func() {
		if r := recover(); r != nil {
			view60PanicCount.Add(1)
			logPanic(r)
		}
	}()
	a.releaseLayoutPreview()
	if a.extensionEnabled(PageWidgets) {
		a.loadOverview()
	}
	a.loadCenterLayout()
	sysPrefs := c.Preferences()
	a.Palette = BuildPaletteWithPreferences(&a.Prefs, a.settings(), a.State, sysPrefs)
	a.syncBackdropTheme()
	pal := &a.Palette
	pal.HighContrast = pal.HighContrast || sysPrefs.HighContrast
	pal.ReducedMotion = pal.ReducedMotion || sysPrefs.ReduceMotion
	t := theme60(pal)
	if !pal.DynamicColor || pal.HighContrast {
		syncSchemeFromTokens60(&pal.Scheme, &t)
		pal.BackgroundProminent = pal.Scheme
	}
	s := &pal.Scheme
	w, h := c.Size()

	th := *c.Theme()
	th.Dark = pal.Dark
	th.Background = Col(t.canvas)
	th.Font = UIFont
	th.Surface, th.SurfaceHover, th.SurfacePressed = Col(t.surface), Col(t.hover), Col(t.inset)
	th.Text, th.TextMuted = Col(t.text), Col(t.secondary)
	th.Accent, th.AccentText = Col(t.blue), Col(t.onBlue)
	th.AccentHover, th.AccentPressed, th.InactiveAccent = Col(mix(t.blue, 0xFFFFFF, .1)), Col(mix(t.blue, 0x000000, .1)), Col(t.blue)
	th.Border, th.Focus = Col(t.border), Col(t.blue)
	th.Radius, th.Spacing = FieldRadius, 4
	th.DisableAutoDimming = true
	th.FontSize = 14
	c.SetTheme(&th)
	c.Root().Background(Col(t.canvas))
	traceFrame(w, h, a.Page)
	a.frameNow = c.Now()

	root := ui.Box(c).Fill()
	root.Children(func() {
		opaqueOpening := a.prepareOpening(c)
		if !opaqueOpening {
			page := ui.Box(c).Key("page-surface-60").Absolute().Left(0).Top(0).Width(w).Height(h)
			page.Children(func() {
				ui.Box(c).Fill().Background(Col(t.canvas)).IgnoreInput(true)
				a.couiDesktopSidebar20(c, &t, h)
				a.couiDesktopHeader20(c, &t, w)
				a.content60(c, &t, w, h)
			})
		}
		if !opaqueOpening {
			a.dialogViews(c, w, h)
			if a.Page == PageFocus60 || a.Page == PageFocus || a.Page == PageTodos {
				a.focusDialogs(c)
			}
			a.toastView(c, pal)
			a.paletteView(c, w, h)
			if (a.Page == PageOverview60 || a.Page == PageHome) && a.layoutEdit60 {
				a.layoutEditor60(c, &t, w, h)
			}
		}
		a.opening(c, w, h)
	})
	_ = s
}

// ---------------------------------------------------------------------------
// Sidebar

type navItem60 struct {
	page  int
	label string
	icon  string
	badge string
}

func (a *App) navSelected60(page int) bool {
	if page == PageSettings {
		return a.Page == PageSettings
	}
	if page == PageOverview60 {
		return a.Page == PageOverview60 || a.Page == PageHome
	}
	if page == PageFocus60 {
		return a.Page == PageFocus60 || a.Page == PageFocus || a.Page == PageTodos
	}
	if page == PageHydration60 {
		return a.Page == PageHydration60 || a.Page == PageSedentary60
	}
	return a.Page == page
}

func (a *App) sidebar60(c *ui.Context, t *tokens60, w, h float32) {
	ui.Box(c).Absolute().Left(0).Top(0).Width(sidebarW60).Height(h).Background(Col(t.sidebar)).IgnoreInput(true)
	// COUI 17 侧边栏与画布之间的柔和 1px 分隔线
	ui.Box(c).Absolute().Left(sidebarW60 - 1).Top(0).Width(1).Height(h).Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)).IgnoreInput(true)

	// 顶部品牌标识区（支持拖动窗口）
	ui.Box(c).Absolute().Left(0).Top(0).Width(sidebarW60).Height(56).DragWindow()
	ui.Box(c).Absolute().Left(18).Top(20).Width(24).Height(24).Radius(8).Background(Col(t.blue)).IgnoreInput(true).Children(func() {
		icon60(c, "island", 4, 4, 16, t.onBlue)
	})
	heading60(c, "点屿 DotIsle", 50, 21, 15, t.text, 148)

	// COUI 17 TopAppBarSearchSlot 风格全局搜索胶囊：随时搜索功能、设置项或教程，解决 Issue #30 找不到入口的痛点
	searchBtn := ui.ButtonBase(c).Key("sidebar-search-capsule").Absolute().Left(14).Top(58).Width(sidebarW60 - 28).Height(36).
		Radius(18).Label("搜索功能与设置").Cursor(ui.CursorPointer)
	searchBg := t.inset
	if t.dark && !t.highContrast {
		searchBg = t.surface
	}
	if searchBtn.Hovered() {
		searchBtn.Background(Col(mix(searchBg, t.text, .05)))
	} else {
		searchBtn.Background(Col(searchBg))
	}
	if searchBtn.Clicked() {
		a.paletteOpen = true
		a.paletteQuery = ""
		a.paletteSelected = 0
		a.Refresh()
	}
	searchBtn.Children(func() {
		icon60(c, "search", 13, 10.5, 15, t.secondary)
		label60(c, "搜索功能与设置", 34, 9, 12, t.secondary, 400, 108).IgnoreInput(true)
		rightLabel60(c, "Ctrl+K", sidebarW60-28-56, 9, 44, 12, t.muted, false).IgnoreInput(true)
	})

	// 核心功能分组（已彻底移除「概览」，原概览功能拆分融入灵动岛与专注待办）
	label60(c, "核心功能", 22, 108, 12, t.muted, 500, 120)
	items := []navItem60{
		{PageIsland60, "灵动岛", "island", ""},
		{PageFocus60, "专注与待办", "timer", ""},
	}
	if a.extensionEnabled(PageWidgets) {
		items = append(items, navItem60{PageWidgets, "桌面组件", "folder", ""})
	}
	items = append(items, navItem60{PageSettings, "系统设置", "settings", ""})
	y := float32(130)
	a.navItems60(c, t, items, y)

	var ext []navItem60
	for _, extension := range extensions60 {
		if extension.page == PageWidgets || !a.extensionEnabled(extension.page) {
			continue
		}
		badge := ""
		if extension.page == PageMail60 && len(a.mail.accounts) > 0 {
			badge = "已连"
		}
		ext = append(ext, navItem60{extension.page, extension.name, extension.icon, badge})
	}
	if len(ext) > 0 {
		y += float32(len(items))*sidebarPitch60 + 10
		rule60(c, t, 20, y, sidebarW60-40)
		label60(c, "扩展模块", 22, y+10, 12, t.muted, 500, 120)
		a.navItems60(c, t, ext, y+32)
	}

	// 侧边栏底部：新手实操教程快捷入口（直击 Issue #30）+ 赞助支持 + 运行状态
	dotY := h - 26
	sponsorY := dotY - 46
	guideY := sponsorY - 44

	guideBtn := ui.ButtonBase(c).Key("sidebar-gesture-guide").Absolute().Left(14).Top(guideY).Width(sidebarW60 - 28).Height(36).
		Radius(18).Label("30 秒交互实操教程").Cursor(ui.CursorPointer)
	if guideBtn.Hovered() {
		guideBtn.Background(AlphaCol(t.blue, 0.20))
	} else {
		guideBtn.Background(Col(t.rowActive))
	}
	if guideBtn.Clicked() {
		a.startGestureTutorial()
		a.Refresh()
	}
	guideBtn.Children(func() {
		icon60(c, "play_arrow", 14, 10, 16, t.blue)
		label60(c, "30 秒实操教程", 36, 9, 13, t.blue, 600, 118).IgnoreInput(true)
		rightLabel60(c, "›", sidebarW60-28-24, 9, 12, 13, t.blue, true).IgnoreInput(true)
	})

	sponsorBtn := ui.ButtonBase(c).Key("sidebar-sponsor").Absolute().Left(14).Top(sponsorY).Width(sidebarW60 - 28).Height(36).
		Radius(18).Label("赞助支持点屿").Cursor(ui.CursorPointer)
	sponsorBtn.Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
	if sponsorBtn.Clicked() {
		a.showSponsorDialog = true
		a.Refresh()
	}
	sponsorBtn.Children(func() {
		heartCol := uint32(0xFF4F7B)
		if t.highContrast {
			heartCol = t.red
		}
		ui.Box(c).Absolute().Left(14).Top(0).Width(18).Height(36).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
			ui.Text(c, "♥").FontSize(13).FontWeight(600).TextColor(Col(heartCol)).IgnoreInput(true)
		})
		ui.Box(c).Absolute().Left(36).Top(0).Width(104).Height(36).Justify(ui.Center).AlignItems(ui.Start).IgnoreInput(true).Children(func() {
			ui.Text(c, "赞助支持").FontSize(13).FontWeight(500).TextColor(Col(t.text)).IgnoreInput(true)
		})
		ui.Box(c).Absolute().Left(sidebarW60 - 28 - 26).Top(0).Width(18).Height(36).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
			ui.Text(c, "›").FontSize(13).FontWeight(500).TextColor(Col(t.muted)).IgnoreInput(true)
		})
	})

	// 底部常驻运行状态指示
	dotColor := t.green
	statusText := "灵动岛运行中"
	if !a.Connected {
		dotColor = t.orange
		statusText = "等待连接灵动岛"
	}
	ui.Box(c).Absolute().Left(22).Top(dotY).Width(7).Height(7).Radius(3.5).Background(Col(dotColor)).IgnoreInput(true)
	label60(c, statusText, 36, dotY-5, 12, t.secondary, 400, 160)
}

func (a *App) navItems60(c *ui.Context, t *tokens60, items []navItem60, y float32) {
	itemW := sidebarW60 - 28
	for i, item := range items {
		top := y + float32(i)*sidebarPitch60
		selected := a.navSelected60(item.page)
		// COUI 17 SideNavigationBar 胶囊圆角导航项：选中态采用柔和主色浅底 (containerThemeHalftone) + 主色字标
		btn := ui.ButtonBase(c).Absolute().Left(14).Top(top).Width(itemW).Height(sidebarItemH60).
			Radius(sidebarItemH60 / 2).Label(item.label).Cursor(ui.CursorPointer)
		if selected {
			btn.Background(Col(t.rowActive))
		} else {
			btn.Background(ui.Transparent)
		}
		if btn.Hovered() && !selected {
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		}
		if btn.Clicked() {
			if item.page == PageSettings {
				a.openSettings(TabRoot)
			} else {
				a.navigate(item.page)
			}
		}
		ink := t.text
		iconInk := t.secondary
		weight := 500
		if selected {
			ink = t.blue
			iconInk = t.blue
			weight = 600
		}
		btn.Children(func() {
			icon60(c, item.icon, 14, (sidebarItemH60-16)/2, 16, iconInk)
			titleBox := ui.Box(c).Absolute().Left(38).Top(0).Width(itemW - 82).Height(sidebarItemH60).
				Justify(ui.Center).AlignItems(ui.Start).IgnoreInput(true)
			titleBox.Children(func() {
				ui.Text(c, item.label).Font(textFamily60(item.label)).FontSize(14).FixedLineHeight(18).
					TextColor(Col(ink)).FontWeight(weight).SingleLine()
			})
			if item.badge != "" {
				tagW := float32(40)
				tagX := itemW - tagW - 8
				tagY := (sidebarItemH60 - 22) / 2
				ui.Box(c).Absolute().Left(tagX).Top(tagY).Width(tagW).Height(22).Radius(11).
					Background(AlphaCol(t.green, t.spec.SemTagBgAlpha())).IgnoreInput(true)
				centered60(c, item.badge, tagX, tagY, tagW, 22, 12, t.green, 500).IgnoreInput(true)
			}
		})
	}
}

// ---------------------------------------------------------------------------
// Header

func (a *App) header60(c *ui.Context, t *tokens60, w, h float32) {
	// Drag strip sits under the controls; later children win input.
	dragY := float32(0)
	ui.Box(c).Absolute().Left(sidebarW60).Top(dragY).Width(w - sidebarW60).Height(68).DragWindow()
	page := a.Page
	title, subtitle := a.title60(page)
	// COUI 17 TopAppBar 醒目主标题 + 清晰场景副标题
	heading60(c, title, contentX60, 18, 22, t.text, 360)
	label60(c, subtitle, contentX60, 46, 12, t.secondary, 400, max(160, w-contentX60-360)).Clip()

	a.headerActions60(c, t, w)
	a.captionButtons60(c, t, w)
}

func (a *App) now60() time.Time {
	now := time.Now()
	if a != nil && a.State != nil {
		if dateStr, ok := a.State["today"].(string); ok && dateStr != "" {
			clockStr, _ := a.State["now"].(string)
			if clockStr == "" {
				clockStr = now.Format("15:04")
			}
			if parsed, err := time.ParseInLocation("2006-01-02 15:04", dateStr+" "+clockStr, time.Local); err == nil {
				return parsed
			}
		}
	}
	return now
}

func (a *App) title60(page int) (string, string) {
	today := a.now60()
	weekdays := [...]string{"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"}
	date := fmt.Sprintf("%d月%d日 %s", int(today.Month()), today.Day(), weekdays[int(today.Weekday())])
	switch page {
	case PageHome, PageOverview60:
		return "概览", fmt.Sprintf("%s · 音乐控制、待办专注、用机时长与系统状态一览", date)
	case PageIsland60:
		return "灵动岛", "实时预览、外观圆角、屏幕常驻与上岛模块编排"
	case PageFocus60, PageFocus, PageTodos:
		total := len(a.todayTodos60())
		return "专注与待办", fmt.Sprintf("今日 %d 项任务待推进 · 番茄钟与待办清单", total)
	case PageQuota60:
		state, settings := a.quotaState60()
		readings := quotaReadings60(state)
		catalog := quotaList60(state, "catalog")
		if settings["enabled"] == true {
			return "AI 额度", fmt.Sprintf("可选扩展模块，已接入 %d / %d 个来源", len(readings), len(catalog))
		}
		return "AI 额度", "可选扩展模块 · 默认关闭"
	case PageCalendar60:
		calState, calCfg := a.calendarState60()
		sources := calendarList60(calState, "sources")
		if calCfg["enabled"] == true {
			return "日历同步", fmt.Sprintf("已接入 %d 个 ICS / CalDAV 日历源，临近日程自动上岛倒计时", len(sources))
		}
		return "日历同步", "支持公网 HTTPS 的 ICS 订阅与 CalDAV 日历同步"
	case PageMail60:
		if len(a.mail.accounts) > 0 {
			return "邮箱验证", fmt.Sprintf("已接入 %d 个 IMAP 账户，自动捕捉收件箱新验证码", len(a.mail.accounts))
		}
		return "邮箱验证", "登录常用 IMAP 邮箱，验证码即时弹窗到灵动岛"
	case PageHydration60, PageSedentary60:
		return "健康提醒", "喝水打卡与久坐起身守护，活跃用机自动计时"
	case PageWidgets:
		return "桌面组件", pageDescription(PageWidgets)
	case PageNotifications:
		return "通知", pageDescription(PageNotifications)
	case PagePlugins:
		return "插件", pageDescription(PagePlugins)
	case PageModules60:
		return "扩展模块", "灵动岛是基座，按需开关你需要的功能模块；关闭即释放后台资源"
	case PageSettings:
		_, sec := settingLocation(settingLeaf(a.SettingsTab))
		return "通用设置", sec.detail
	}
	return Pages[page%len(Pages)], date
}

func (a *App) headerActions60(c *ui.Context, t *tokens60, w float32) {
	right := w - 108
	switch a.Page {
	case PageHome, PageOverview60, PageIsland60:
		a.islandHeader60(c, t, right)
	case PageQuota60:
		a.quotaHeader60(c, t, right)
	case PageMail60:
		a.mailHeader60(c, t, right)
	case PageHydration60:
		a.hydrationHeader60(c, t, right)
	case PageFocus60, PageFocus, PageTodos:
		a.focusTodosHeader60(c, t, right)
	}
}

func (a *App) captionButtons60(c *ui.Context, t *tokens60, w float32) {
	caption60(c, t, w-69, 18, "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(c, t, w-45, 18, "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})
}

func caption60(c *ui.Context, t *tokens60, x, y float32, kind string, close bool, onClick func()) {
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(22).Height(28).Radius(7).Label(kind)
	if close && btn.Hovered() {
		btn.Background(AlphaCol(0xE11D48, .9))
	} else if btn.Hovered() {
		btn.Background(Col(t.hover))
	}
	if onClick != nil && btn.Clicked() {
		onClick()
	}
	ink := t.secondary
	if close && btn.Hovered() {
		ink = 0xFFFFFF
	}
	btn.Children(func() {
		ui.Box(c).Absolute().Left(4).Top(7).Width(14).Height(14).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			switch kind {
			case "minimize":
				var path ui.Path
				path.MoveTo(cx-5, cy)
				path.LineTo(cx+5, cy)
				pc.StrokePath(&path, 1.2, Col(ink))
			case "maximize":
				var path ui.Path
				path.MoveTo(cx-4.5, cy-4)
				path.LineTo(cx+4.5, cy-4)
				path.LineTo(cx+4.5, cy+4)
				path.LineTo(cx-4.5, cy+4)
				path.LineTo(cx-4.5, cy-4)
				pc.StrokePath(&path, 1.1, Col(ink))
			case "close":
				var path ui.Path
				path.MoveTo(cx-4.5, cy-4.5)
				path.LineTo(cx+4.5, cy+4.5)
				path.MoveTo(cx+4.5, cy-4.5)
				path.LineTo(cx-4.5, cy+4.5)
				pc.StrokePath(&path, 1.2, Col(ink))
			}
		})
	})
}

// ---------------------------------------------------------------------------
// Scrolling content

func (a *App) content60(c *ui.Context, t *tokens60, w, h float32) {
	base := a.Page
	if base < 0 || base >= len(a.Scroll) {
		base = a.centerPage()
	}
	// Quiet Desktop Craft 桌面工作台：紧贴 216dp 侧栏与 54dp 单行顶栏，超宽屏居中收敛阅读宽度
	availX := couiDesktopSideW + couiDesktopPadX
	availW := max(float32(520), w-availX-couiDesktopPadX)
	bodyW := availW
	maxW := float32(1040)
	if base == PageWidgets || base == PageFocus60 || base == PageFocus {
		maxW = 1140
	}
	if bodyW > maxW {
		bodyW = maxW
	}
	bodyX := availX + (availW-bodyW)/2
	clipTop := couiDesktopTopH
	clipHeight := max(float32(200), h-clipTop-14)
	clipH = float64(clipHeight)

	route := fmt.Sprintf("content60-%d", base)
	body := ui.Box(c).Key(route).Absolute().Left(bodyX).Top(clipTop).Width(bodyW).Height(clipHeight)
	initial := float32(1)
	if a.contentMounted {
		initial = 0
	}
	entranceMotion(c, &a.Palette, &body, 8, motionStandard, initial)
	a.contentMounted = true
	body.Clip()
	showExtFooter := base == PageSettings && strings.TrimSpace(a.topSearchQuery20) == ""
	if showExtFooter {
		_, sec := settingLocation(a.SettingsTab)
		showExtFooter = sec.tab == tabExtensions
	}
	scrollH := clipHeight
	if showExtFooter {
		scrollH = max(float32(120), clipHeight-extensionFooterHeight)
	}
	body.Children(func() {
		scroller := ui.Scroll(c).Scrollbars(true).Absolute().Left(0).Top(0).Width(bodyW).Height(scrollH).TrackScroll(&a.Scroll[base])
		scroller.Children(func() {
			page := ui.Box(c).FillWidth().Height(a.contentH[base])
			page.Children(func() {
				var measured float32
				if strings.TrimSpace(a.topSearchQuery20) != "" {
					measured = a.couiSearchResultsView20(c, t, 0, 4, bodyW) + 24
				} else {
					measured = a.pageBody60WithTop(c, bodyW, base, 4) + 24
				}
				if measured != a.contentH[base] {
					a.contentH[base] = measured
					c.AnimationFrame()
				}
			})
		})
		if showExtFooter {
			a.extensionFooter(c, t, 0, scrollH, bodyW)
		}
	})
}

func scrollEdges60(c *ui.Context, t *tokens60, scroll *ui.ScrollState, w, h float32) {
	const depth float32 = 16
	for _, edge := range []struct{ y, distance, angle float32 }{{0, scroll.Y, 0}, {h - depth, scroll.MaxY - scroll.Y, 180}} {
		if edge.distance <= 0 {
			continue
		}
		alpha := min(float32(1), edge.distance/depth)
		ui.Box(c).Absolute().Left(0).Top(edge.y).Width(w).Height(depth).IgnoreInput(true).LinearGradient(ui.LinearGradient{Angle: edge.angle, From: AlphaCol(t.canvas, float64(alpha)), To: ui.Transparent})
	}
}

func (a *App) pageBody60(c *ui.Context, w float32, page int) float32 {
	return a.pageBody60WithTop(c, w, page, 0)
}

func (a *App) pageBody60WithTop(c *ui.Context, w float32, page int, y float32) float32 {
	x := float32(0)
	switch page {
	case PageHome, PageOverview60:
		return a.overview60Page(c, x, y, w)
	case PageIsland60:
		return a.island20Page(c, x, y, w)
	case PageModules60:
		return a.modulesHubPage(c, x, y, w)
	case PageSettings:
		return a.settingsInlinePage60(c, x, y, w)
	case PageFocus60, PageFocus, PageTodos:
		return a.focus20Page(c, x, y, w)
	case PageQuota60:
		return a.quota20Page(c, x, y, w)
	case PageCalendar60:
		return a.calendar60Page(c, x, y, w)
	case PageMail60:
		return a.mail20Page(c, x, y, w)
	case PageHydration60, PageSedentary60:
		return a.health20Page(c, x, y, w)
	case PageWidgets:
		return a.widgetsPage(c, 4, y+6, w-8)
	case PageNotifications:
		return a.notificationsPage(c, 4, y+6, w-8)
	case PagePlugins:
		return a.pluginsPage(c, 4, y+6, w-8)
	}
	return y
}

// ---------------------------------------------------------------------------
// Shared 6.0 primitives

func clampSize60(size float32) float32 {
	if size < themes.MinFontSize60 {
		return themes.MinFontSize60
	}
	return size
}

func clampWeight60(weight int) int {
	if weight > themes.CJKMaxWeight60 {
		return themes.CJKMaxWeight60
	}
	if weight <= 0 {
		return 400
	}
	return weight
}

func textFamily60(_ string) string {
	// §2.2：西文优先 Segoe UI Variable（数字支持 tnum），中文自动回退到 Noto Sans SC。
	return UIFont
}

// couiCategory60 绘制 COUI 17 PreferenceCategory 分类标题（左缩进 16dp，labelSecondary，13px Medium）。
func couiCategory60(c *ui.Context, t *tokens60, title string, x, y, w float32) float32 {
	label60(c, title, x+16, y, 13, t.secondary, 500, max(60, w-32))
	return y + 26
}

func card60(c *ui.Context, t *tokens60, x, y, w, h, radius float32) *ui.Element {
	// Quiet Desktop Craft 桌面卡片：统一 12dp 利落圆角 + 极细 1px 发丝边框
	if radius <= 0 || radius == 14 || radius == 16 || radius == 24 {
		radius = themes.RadiusCard60
	}
	card := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).Background(Col(t.surface))
	if t.highContrast {
		card.Border(1, Col(t.border))
	} else {
		card.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
		if !t.dark && t.spec.HasSurfaceShadow {
			card.Shadow(0, 1, 4, 0, AlphaCol(0x000000, 0.03))
		}
	}
	return &card
}

func modalMotion60(c *ui.Context, t *tokens60, backdrop, panel *ui.Element) {
	if t.reducedMotion || c.Preferences().ReduceMotion {
		return
	}
	exit := ui.CubicBezier(.4, 0, 1, 1)
	backdrop.Transition(ui.ElementTransition{Duration: motionSettle, Ease: motionEase, ExitDuration: motionQuick, ExitEase: exit, Enter: &ui.Motion{}, Exit: &ui.Motion{}})
	panel.Transition(ui.ElementTransition{Duration: motionSettle, Ease: motionEase, Enter: &ui.Motion{Y: 7, Scale: .985}})
}

func modalSurface60(panel *ui.Element, t *tokens60) {
	panel.Radius(themes.RadiusCard60).Background(Col(t.surface)).
		Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
	if !t.highContrast {
		panel.Shadow(0, 12, 36, 0, AlphaCol(0, .24))
	}
}

func rightLabel60(c *ui.Context, text string, x, y, w, size float32, rgb uint32, bold bool) *ui.Element {
	size = clampSize60(size)
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w)
	e.Children(func() {
		line := ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(size).FixedLineHeight(LineHeight(size)).
			TextColor(Col(rgb)).SingleLine().FillWidth().TextAlign(ui.End)
		if bold {
			line.FontWeight(600)
		}
	})
	return &e
}

func label60(c *ui.Context, text string, x, y, size float32, rgb uint32, weight int, maxw float32) *ui.Element {
	return labelWeight60(c, text, x, y, size, rgb, weight, maxw)
}

func centered60(c *ui.Context, text string, x, y, w, h, size float32, rgb uint32, weight int) *ui.Element {
	return centeredWeight60(c, text, x, y, w, h, size, rgb, weight)
}

// labelWeight60 places 1.0 shell text at an explicit weight (clamped <= 600, min size 12).
func labelWeight60(c *ui.Context, text string, x, y, size float32, rgb uint32, weight int, maxw float32) *ui.Element {
	size = clampSize60(size)
	weight = clampWeight60(weight)
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(maxw)
	e.Children(func() {
		ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(size).FixedLineHeight(LineHeight(size)).
			TextColor(Col(rgb)).SingleLine().FontWeight(weight)
	})
	return &e
}

func heading60(c *ui.Context, text string, x, y, size float32, rgb uint32, maxw float32) *ui.Element {
	return labelWeight60(c, text, x, y, size, rgb, 600, maxw)
}

func centeredWeight60(c *ui.Context, text string, x, y, w, h, size float32, rgb uint32, weight int) *ui.Element {
	size = clampSize60(size)
	weight = clampWeight60(weight)
	lh := size * 1.16
	if size >= 24 {
		lh = size * 1.08
	}
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Justify(ui.Center).AlignItems(ui.Center)
	e.Children(func() {
		ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(size).FixedLineHeight(lh).
			TextColor(Col(rgb)).FontWeight(weight).SingleLine()
	})
	return &e
}

func textWidth60(text string, size float32) float32 {
	n := 0
	for _, r := range text {
		if r > 0x2E80 {
			n += 2
		} else {
			n++
		}
	}
	return float32(n) * size * .55
}

func icon60(c *ui.Context, name string, x, y, size float32, rgb uint32) *ui.Element {
	// 全部通用图标（含 overview / plus / mail / water / stand）100% 走 Lucide 官方原版 SVG
	if name == "plus" {
		return Icon(c, "add", x, y, size, rgb)
	}
	if name == "overview" || name == "mail" || name == "water" || name == "stand" {
		return Icon(c, name, x, y, size, rgb)
	}
	// 仅 island 为 DotIsle 专属灵动岛胶囊，按 Lucide 2/24 圆帽规范绘制
	if name == "island" {
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			u := min(r.W, r.H)
			bw := u * 0.86
			bh := u * 0.44
			bx := r.X + (r.W-bw)/2
			by := r.Y + (r.H-bh)/2
			rad := bh / 2
			sw := max(1.4, u*(2.0/24.0))
			pc.Stroke(ui.Rect{X: bx, Y: by, W: bw, H: bh}, Col(rgb), rad, sw)
			dotR := max(1.4, bh*0.20)
			pc.Fill(ui.Rect{X: r.X + r.W*0.36 - dotR, Y: r.Y + r.H/2 - dotR, W: dotR * 2, H: dotR * 2}, Col(rgb), dotR)
			pillW := bw * 0.24
			pillH := dotR * 1.25
			pc.Fill(ui.Rect{X: r.X + r.W*0.54, Y: r.Y + r.H/2 - pillH/2, W: pillW, H: pillH}, Col(rgb), pillH/2)
		})
		return &e
	}
	return Icon(c, name, x, y, size, rgb)
}

// Button60 按 COUI 17 COUIButton 规格渲染全胶囊按钮：
// kind 0 = 主按钮 (COUI primary 实心胶囊), kind 1 = 次按钮 (COUI secondaryButton 胶囊),
// kind 2 = 文字按钮 (无底 primary 字), kind 3 = 软嵌槽按钮 (COUI container4 胶囊).
func Button60(c *ui.Context, t *tokens60, label string, x, y, w, h float32, text, iconName string, kind int, enabled bool, onClick func()) *ui.Element {
	var bg ui.Color = ui.Transparent
	ink := t.blue
	radius := themes.RadiusControl60 // 桌面端统一 8dp 利落圆角
	if h/2 < radius {
		radius = h / 2
	}
	switch kind {
	case 0:
		bg = Col(t.blue)
		ink = t.onBlue
	case 1:
		bg = Col(t.control)
		ink = t.text
	case 2:
		ink = t.blue
	case 3:
		bg = Col(t.inset)
		ink = t.text
	}
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).
		Justify(ui.Center).AlignItems(ui.Center).Gap(5).
		Label(text).Cursor(ui.CursorPointer)
	btn.Background(bg)
	if t.highContrast && kind != 2 {
		btn.Border(1, Col(t.border))
	}
	pressMotion(c, &Palette{ReducedMotion: t.reducedMotion || c.Preferences().ReduceMotion}, &btn, enabled)
	if !enabled {
		btn.Disabled(true).DimDisabled(false)
		ink = t.muted
	}
	if enabled && btn.Hovered() {
		switch kind {
		case 0:
			btn.Background(Col(mix(t.blue, 0x000000, .12)))
		case 1:
			btn.Background(Col(mix(t.control, t.text, .06)))
		case 2:
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		case 3:
			btn.Background(Col(mix(t.inset, t.text, .06)))
		}
	}
	if enabled && onClick != nil && btn.Clicked() {
		onClick()
	}
	btn.Children(func() {
		labelInk := ink
		fontSize := float32(13)
		if iconName != "" {
			iconSize := float32(15)
			if h >= 32 && iconName != "plus" && iconName != "add" {
				iconSize = 16
			}
			// 按钮内统一光学居中：plus/add 使用矢量居中十字，其余复用 Icon/icon60
			if iconName == "plus" || iconName == "add" {
				ui.Box(c).Width(iconSize).Height(iconSize).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
					cx, cy := r.X+r.W/2, r.Y+r.H/2
					arm := iconSize * 0.34
					var p ui.Path
					p.MoveTo(cx-arm, cy)
					p.LineTo(cx+arm, cy)
					p.MoveTo(cx, cy-arm)
					p.LineTo(cx, cy+arm)
					pc.StrokePath(&p, 1.65, Col(labelInk))
				})
			} else {
				if svg := Symbol(iconName); svg != nil {
					ui.Icon(c, svg).FontSize(iconSize).TextColor(Col(labelInk))
				}
			}
		}
		ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(fontSize).FixedLineHeight(17).
			TextColor(Col(labelInk)).FontWeight(500).SingleLine()
	})
	return &btn
}

func toggleThumbColor60(t *tokens60, on bool) uint32 {
	if on {
		return t.onBlue
	}
	if t.highContrast && t.dark {
		return t.onBlue
	}
	return 0xFFFFFF
}

func toggle60(c *ui.Context, t *tokens60, x, y float32, on bool, onClick func()) *ui.Element {
	// 严格对齐 ItosEO/COUI-Kit CouiSwitchDefaults: width=44dp, height=24dp, thumbSize=18dp, thumbPadding=3dp
	btn := ui.ButtonBase(c).Absolute().Left(x - 4).Top(y).Width(44).Height(24).Radius(12).Label("开关").Cursor(ui.CursorPointer)
	track := t.switchOff
	if on {
		track = t.blue
	}
	btn.Background(Col(track))
	if t.highContrast {
		btn.Border(1, Col(t.border))
	}
	if btn.Clicked() && onClick != nil {
		onClick()
	}
	btn.Children(func() {
		knobX := float32(3)
		if on {
			knobX = 23
		}
		knobX = appSpringValue(c, btn, "toggle-thumb", knobX, motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
		thumb := ui.Box(c).Absolute().Left(knobX).Top(3).Width(18).Height(18).Radius(9).
			Background(Col(toggleThumbColor60(t, on))).IgnoreInput(true)
		if !t.highContrast {
			thumb.Shadow(0, 1, 3, 0, AlphaCol(0x000000, .22))
		}
	})
	return &btn
}

func switchRow60(c *ui.Context, t *tokens60, label string, x, y, w float32, on bool, onClick func()) {
	label60(c, label, x, y+2, 13, t.text, 400, w-56)
	toggle60(c, t, x+w-40, y, on, onClick)
}

func segmented60(c *ui.Context, t *tokens60, labels []string, x, y, w, h float32, selected int, onSelect func(int)) {
	// Quiet Desktop Craft 桌面分段控件：8dp 外轨 + 6dp 选中滑块
	outerR := themes.RadiusSegment60
	innerR := max(float32(5), outerR-2)
	track := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(outerR).Background(Col(t.control)).IgnoreInput(true)
	segW := (w - 4) / float32(len(labels))
	position := appSpringValue(c, track, "selected-segment", float32(selected), motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
	selectedBack := ui.Box(c).Absolute().Left(x + 2 + position*segW).Top(y + 2).Width(segW).Height(h - 4).Radius(innerR).Background(Col(t.controlSelected)).IgnoreInput(true)
	if t.spec.HasSelectedShadow {
		selectedBack.Shadow(0, 1, 2, 0, AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha))
	}
	for i, label := range labels {
		left := x + 2 + float32(i)*segW
		btn := ui.ButtonBase(c).Absolute().Left(left).Top(y + 2).Width(segW).Height(h - 4).Radius(innerR).Label(label).Cursor(ui.CursorPointer)
		if i != selected && btn.Hovered() {
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		}
		if btn.Clicked() && onSelect != nil {
			onSelect(i)
		}
		btn.Children(func() {
			ink := t.secondary
			weight := 400
			if i == selected {
				ink = t.text
				weight = 600
			}
			centered60(c, label, 0, 0, segW, h-4, 13, ink, weight)
		})
	}
}

func chip60(c *ui.Context, t *tokens60, text string, x, y, w, h float32, color uint32, fill bool) {
	if h < 22 {
		h = 22
	}
	bg := AlphaCol(color, t.spec.SemTagBgAlpha())
	ink := color
	if fill {
		bg = Col(color)
		ink = t.onBlue
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(themes.RadiusTag60).Background(bg).IgnoreInput(true)
	centered60(c, text, x, y, w, h, 12, ink, 500).IgnoreInput(true)
}

func rule60(c *ui.Context, t *tokens60, x, y, w float32) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(1).Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)).IgnoreInput(true)
}

func progressBar60(c *ui.Context, t *tokens60, x, y, w, h float32, fraction float64, color uint32, track uint32) {
	if h < 4 {
		h = 4
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(h / 2).Background(Col(track)).IgnoreInput(true)
	fraction = clampF64(fraction, 0, 1)
	if fraction <= 0 {
		return
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w * float32(fraction)).Height(h).Radius(h / 2).Background(Col(color)).IgnoreInput(true)
}

// ring60 用单段连续三次贝塞尔圆弧路径（圆头）绘制进度环，满足 6.0 连续单段弧约束。
func ring60(c *ui.Context, x, y, size, stroke float32, fraction float64, fg, track uint32) {
	if stroke <= 0 {
		stroke = size * 0.1
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
		cx, cy := r.X+r.W/2, r.Y+r.H/2
		radius := (min(r.W, r.H) - stroke) / 2
		if radius <= 0 {
			return
		}
		strokeArc := func(amount float64, color uint32) {
			if amount <= 0 {
				return
			}
			if amount >= 0.999 {
				amount = 0.9999
			}
			var path ui.Path
			total := 2 * math.Pi * amount
			segs := int(math.Ceil(total / (math.Pi / 2)))
			if segs < 1 {
				segs = 1
			}
			start := -math.Pi / 2
			path.MoveTo(cx+float32(math.Cos(start))*radius, cy+float32(math.Sin(start))*radius)
			for i := 0; i < segs; i++ {
				a0 := start + total*float64(i)/float64(segs)
				a1 := start + total*float64(i+1)/float64(segs)
				delta := a1 - a0
				k := float64(radius) * (4.0 / 3.0) * math.Tan(delta/4.0)
				c0, s0 := math.Cos(a0), math.Sin(a0)
				c1, s1 := math.Cos(a1), math.Sin(a1)
				p1x := cx + float32(float64(radius)*c0-k*s0)
				p1y := cy + float32(float64(radius)*s0+k*c0)
				p2x := cx + float32(float64(radius)*c1+k*s1)
				p2y := cy + float32(float64(radius)*s1-k*c1)
				px := cx + float32(float64(radius)*c1)
				py := cy + float32(float64(radius)*s1)
				path.CubeTo(p1x, p1y, p2x, p2y, px, py)
			}
			pc.StrokePath(&path, stroke, Col(color))
		}
		strokeArc(1.0, track)
		strokeArc(clampF64(fraction, 0, 1), fg)
	})
}
