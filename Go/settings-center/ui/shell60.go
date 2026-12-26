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

	"github.com/egoist/mygo/style"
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

func (a *App) view60() {
	c := ui.Current()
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
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	w, h := _sz.Width, _sz.Height

	th := baseTheme(pal.Dark)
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
	a.applyTheme(c, th)
	// TODO(mygo 1.0): .Background(Col(t.canvas)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	c.Root().Style(style.Background(Col(t.canvas)))
	traceFrame(w, h, a.Page)
	a.frameNow = c.Now()

	root := ui.Box().Style(style.Width(style.Fill), style.Height(style.Fill))
	root.Children(func() {
		opaqueOpening := a.prepareOpening()
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if !opaqueOpening {
			// TODO(mygo 1.0): .Width(w) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Height(h) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			page := ui.Box().Key("page-surface-60").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h))
			page.Children(func() {
				// TODO(mygo 1.0): .Background(Col(t.canvas)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Width(style.Fill), style.Height(style.Fill), style.Background(Col(t.canvas))).IgnoreInput(true)
				a.couiDesktopSidebar20(&t, h)
				a.couiDesktopHeader20(&t, w)
				a.content60(&t, w, h)
			})
		}
		if !opaqueOpening {
			a.dialogViews(w, h)
			if a.Page == PageFocus60 || a.Page == PageFocus || a.Page == PageTodos {
				a.focusDialogs()
			}
			a.toastView(pal)
			a.paletteView(w, h)
			if (a.Page == PageOverview60 || a.Page == PageHome) && a.layoutEdit60 {
				a.layoutEditor60(&t, w, h)
			}
		}
		a.opening(w, h)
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

func (a *App) sidebar60(t *tokens60, w, h float32) {
	// TODO(mygo 1.0): .Background(Col(t.sidebar)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(sidebarW60), style.Height(h), style.Background(Col(t.sidebar))).IgnoreInput(true)
	// COUI 17 侧边栏与画布之间的柔和 1px 分隔线
	// TODO(mygo 1.0): .Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(sidebarW60-1), style.Top(0), style.Width(1), style.Height(h), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	// 顶部品牌标识区（支持拖动窗口）
	ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(sidebarW60), style.Height(56)).DragWindow()
	// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(18), style.Top(20), style.Width(24), style.Height(24), style.Radius(8), style.Background(Col(t.blue))).IgnoreInput(true).Children(func() {
		icon60("island", 4, 4, 16, t.onBlue)
	})
	heading60("点屿 DotIsle", 50, 21, 15, t.text, 148)

	searchBg := t.inset
	if t.dark && !t.highContrast {
		searchBg = t.surface
	}
	searchBtn := ui.ButtonBase().Key("sidebar-search-capsule").Style(
		style.Position(style.Absolute), style.Left(14), style.Top(58), style.Width(sidebarW60-28), style.Height(36), style.Radius(18), style.Cursor(style.CursorPointer),
		style.Background(Col(searchBg)),
		style.Hover(style.Background(Col(mix(searchBg, t.text, .05)))),
		style.Pressed(style.Scale(0.98)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("搜索功能与设置")
	searchBtn.OnClick(func() {
		a.paletteOpen = true
		a.paletteQuery = ""
		a.paletteSelected = 0
		a.Refresh()
	})
	searchBtn.Children(func() {
		icon60("search", 13, 10.5, 15, t.secondary)
		label60("搜索功能与设置", 34, 9, 12, t.secondary, 400, 108).IgnoreInput(true)
		rightLabel60("Ctrl+K", sidebarW60-28-56, 9, 44, 12, t.muted, false).IgnoreInput(true)
	})

	// 核心功能分组（已彻底移除「概览」，原概览功能拆分融入灵动岛与专注待办）
	label60("核心功能", 22, 108, 12, t.muted, 500, 120)
	items := []navItem60{
		{PageIsland60, "灵动岛", "island", ""},
		{PageFocus60, "专注与待办", "timer", ""},
	}
	if a.extensionEnabled(PageWidgets) {
		items = append(items, navItem60{PageWidgets, "桌面组件", "folder", ""})
	}
	items = append(items, navItem60{PageSettings, "系统设置", "settings", ""})
	y := float32(130)
	a.navItems60(t, items, y)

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
		rule60(t, 20, y, sidebarW60-40)
		label60("扩展模块", 22, y+10, 12, t.muted, 500, 120)
		a.navItems60(t, ext, y+32)
	}

	// 侧边栏底部：新手实操教程快捷入口（直击 Issue #30）+ 赞助支持 + 运行状态
	dotY := h - 26
	sponsorY := dotY - 46
	guideY := sponsorY - 44

	guideBtn := ui.ButtonBase().Key("sidebar-gesture-guide").Style(
		style.Position(style.Absolute), style.Left(14), style.Top(guideY), style.Width(sidebarW60-28), style.Height(36), style.Radius(18), style.Cursor(style.CursorPointer),
		style.Background(Col(t.rowActive)),
		style.Hover(style.Background(AlphaCol(t.blue, 0.20))),
		style.Pressed(style.Scale(0.98)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label("30 秒交互实操教程")
	guideBtn.OnClick(func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	guideBtn.Children(func() {
		icon60("play_arrow", 14, 10, 16, t.blue)
		label60("30 秒实操教程", 36, 9, 13, t.blue, 600, 118).IgnoreInput(true)
		rightLabel60("›", sidebarW60-28-24, 9, 12, 13, t.blue, true).IgnoreInput(true)
	})

	sponsorBtn := ui.ButtonBase().Key("sidebar-sponsor").Style(style.Position(style.Absolute), style.Left(14), style.Top(sponsorY), style.Width(sidebarW60-28), style.Height(36), style.Radius(18), style.Cursor(style.CursorPointer)).Label("赞助支持点屿")
	sponsorBtn.Style(style.Background(Col(t.surface)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)), style.Hover(style.Background(Col(t.hover))), style.Pressed(style.Scale(0.98)), ui.Animate(&ui.Transition{Animation: ui.Snappy}))
	sponsorBtn.OnClick(func() {
		a.showSponsorDialog = true
		a.Refresh()
	})
	sponsorBtn.Children(func() {
		heartCol := uint32(0xFF4F7B)
		if t.highContrast {
			heartCol = t.red
		}
		ui.Box().Style(style.Position(style.Absolute), style.Left(14), style.Top(0), style.Width(18), style.Height(36), style.Justify(style.Center), style.Align(style.Center)).IgnoreInput(true).Children(func() {
			ui.Text("♥").Style(style.FontSize(13), style.FontWeight(600), style.TextColor(Col(heartCol))).IgnoreInput(true)
		})
		ui.Box().Style(style.Position(style.Absolute), style.Left(36), style.Top(0), style.Width(104), style.Height(36), style.Justify(style.Center), style.Align(style.Start)).IgnoreInput(true).Children(func() {
			ui.Text("赞助支持").Style(style.FontSize(13), style.FontWeight(500), style.TextColor(Col(t.text))).IgnoreInput(true)
		})
		ui.Box().Style(style.Position(style.Absolute), style.Left(sidebarW60-28-26), style.Top(0), style.Width(18), style.Height(36), style.Justify(style.Center), style.Align(style.Center)).IgnoreInput(true).Children(func() {
			ui.Text("›").Style(style.FontSize(13), style.FontWeight(500), style.TextColor(Col(t.muted))).IgnoreInput(true)
		})
	})

	// 底部常驻运行状态指示
	dotColor := t.green
	statusText := "灵动岛运行中"
	if !a.Connected {
		dotColor = t.orange
		statusText = "等待连接灵动岛"
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(22), style.Top(dotY), style.Width(7), style.Height(7), style.Radius(3.5), style.Background(Col(dotColor))).IgnoreInput(true)
	label60(statusText, 36, dotY-5, 12, t.secondary, 400, 160)
}

func (a *App) navItems60(t *tokens60, items []navItem60, y float32) {
	itemW := sidebarW60 - 28
	for i, item := range items {
		item := item
		top := y + float32(i)*sidebarPitch60
		selected := a.navSelected60(item.page)
		// COUI 17 SideNavigationBar 胶囊圆角导航项：选中态采用柔和主色浅底 (containerThemeHalftone) + 主色字标
		attrs := []style.Attr{
			style.Position(style.Absolute), style.Left(14), style.Top(top), style.Width(itemW), style.Height(sidebarItemH60), style.Radius(sidebarItemH60 / 2), style.Cursor(style.CursorPointer),
			style.Pressed(style.Scale(0.98)),
			ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		}
		if selected {
			attrs = append(attrs, style.Background(Col(t.rowActive)))
		} else {
			attrs = append(attrs, style.Background(style.Transparent), style.Hover(style.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
		}
		btn := ui.ButtonBase().Style(attrs...).Label(item.label)
		btn.OnClick(func() {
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
			icon60(item.icon, 14, (sidebarItemH60-16)/2, 16, iconInk)
			titleBox := ui.Box().Style(style.Position(style.Absolute), style.Left(38), style.Top(0), style.Width(itemW-82), style.Height(sidebarItemH60), style.Justify(style.Center), style.Align(style.Start)).IgnoreInput(true)
			titleBox.Children(func() {
				// TODO(mygo 1.0): .Font(textFamily60(item.label)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .TextColor(Col(ink)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Text(item.label).Style(style.Font(textFamily60(item.label)), style.FontSize(14), style.FixedLineHeight(18), style.TextColor(Col(ink)), style.FontWeight(style.Weight(
					weight)), style.SingleLine(true))
			})
			if item.badge != "" {
				tagW := float32(40)
				tagX := itemW - tagW - 8
				tagY := (sidebarItemH60 - 22) / 2
				// TODO(mygo 1.0): .Left(tagX) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(AlphaCol(t.green, t.spec.SemTagBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(tagX), style.Top(tagY), style.Width(tagW), style.Height(22), style.Radius(11), style.Background(AlphaCol(t.green, t.spec.SemTagBgAlpha()))).IgnoreInput(true)
				centered60(item.badge, tagX, tagY, tagW, 22, 12, t.green, 500).IgnoreInput(true)
			}
		})
	}
}

// ---------------------------------------------------------------------------
// Header

func (a *App) header60(t *tokens60, w, h float32) {
	// Drag strip sits under the controls; later children win input.
	dragY := float32(0)
	ui.Box().Style(style.Position(style.Absolute), style.Left(sidebarW60), style.Top(dragY), style.Width(w-sidebarW60), style.Height(68)).DragWindow()
	page := a.Page
	title, subtitle := a.title60(page)
	// COUI 17 TopAppBar 醒目主标题 + 清晰场景副标题
	heading60(title, contentX60, 18, 22, t.text, 360)
	label60(subtitle, contentX60, 46, 12, t.secondary, 400, max(160, w-contentX60-360)).Style(style.Overflow(style.Clip))

	a.headerActions60(t, w)
	a.captionButtons60(t, w)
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

func (a *App) headerActions60(t *tokens60, w float32) {
	right := w - 108
	switch a.Page {
	case PageHome, PageOverview60, PageIsland60:
		a.islandHeader60(t, right)
	case PageQuota60:
		a.quotaHeader60(t, right)
	case PageMail60:
		a.mailHeader60(t, right)
	case PageHydration60:
		a.hydrationHeader60(t, right)
	case PageFocus60, PageFocus, PageTodos:
		a.focusTodosHeader60(t, right)
	}
}

func (a *App) captionButtons60(t *tokens60, w float32) {
	caption60(t, w-69, 18, "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(t, w-45, 18, "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})
}

func caption60(t *tokens60, x, y float32, kind string, close bool, onClick func()) {
	hoverBg := Col(t.hover)
	if close {
		hoverBg = AlphaCol(0xE11D48, .9)
	}
	btn := ui.ButtonBase().Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(22), style.Height(28), style.Radius(7),
		style.Background(style.Transparent),
		style.Hover(style.Background(hoverBg)),
		style.Pressed(style.Scale(0.92)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label(kind)
	if onClick != nil {
		btn.OnClick(onClick)
	}
	ink := t.secondary
	btn.Children(func() {
		ui.Box().Style(style.Position(style.Absolute), style.Left(4), style.Top(7), style.Width(14), style.Height(14)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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

func (a *App) content60(t *tokens60, w, h float32) {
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
	bodyAttrs := []style.Attr{
		style.Position(style.Absolute), style.Left(bodyX), style.Top(clipTop), style.Width(bodyW), style.Height(clipHeight),
		style.Overflow(style.Clip),
	}
	reduced := t.reducedMotion || ui.Current().Preferences().ReduceMotion
	progress := a.routeEntranceProgress(base, reduced)
	if progress < 1 {
		bodyAttrs = append(bodyAttrs,
			style.X(0),
			style.Y(8*(1-progress)),
			style.Scale(.995+.005*progress),
			ui.LiveOpacity(progress),
		)
	}
	body := ui.Box().Key(route).Style(bodyAttrs...)
	a.contentMounted = true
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
		scroller := ui.ScrollView().Scrollbars(true).Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(bodyW), style.Height(scrollH)).TrackScroll(ensureScroll(&a.Scroll[base]))
		scroller.Children(func() {
			page := ui.Box().Style(style.Width(style.Fill), style.Height(a.contentH[base]), style.NoShrink(true))
			page.Children(func() {
				var measured float32
				if strings.TrimSpace(a.topSearchQuery20) != "" {
					measured = a.couiSearchResultsView20(t, 0, 4, bodyW) + 24
				} else {
					measured = a.pageBody60WithTop(bodyW, base, 4) + 24
				}
				if measured != a.contentH[base] {
					a.contentH[base] = measured
					page.Style(style.Height(measured))
					a.requestAnimFrame()
				}
			})
		})
		if showExtFooter {
			a.extensionFooter(t, 0, scrollH, bodyW)
		}
	})
}

func scrollEdges60(t *tokens60, scroll *ui.ScrollState, w, h float32) {
	const depth float32 = 16
	sy, maxY := scroll.Y(), scroll.MaxY()
	for _, edge := range []struct{ y, distance, angle float32 }{{0, sy, 0}, {h - depth, maxY - sy, 180}} {
		if edge.distance <= 0 {
			continue
		}
		alpha := min(float32(1), edge.distance/depth)
		ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(edge.y), style.Width(w), style.Height(depth), ui.GradientFill(ui.LinearGradient{Angle: edge.angle, From: AlphaCol(t.canvas, float64(alpha)), To: style.Transparent})).IgnoreInput(true)
	}
}

func (a *App) pageBody60(w float32, page int) float32 {
	return a.pageBody60WithTop(w, page, 0)
}

func (a *App) pageBody60WithTop(w float32, page int, y float32) float32 {
	x := float32(0)
	switch page {
	case PageHome, PageOverview60:
		return a.overview60Page(x, y, w)
	case PageIsland60:
		return a.island20Page(x, y, w)
	case PageModules60:
		return a.modulesHubPage(x, y, w)
	case PageSettings:
		return a.settingsInlinePage60(x, y, w)
	case PageFocus60, PageFocus, PageTodos:
		return a.focus20Page(x, y, w)
	case PageQuota60:
		return a.quota20Page(x, y, w)
	case PageCalendar60:
		return a.calendar60Page(x, y, w)
	case PageMail60:
		return a.mail20Page(x, y, w)
	case PageHydration60, PageSedentary60:
		return a.health20Page(x, y, w)
	case PageWidgets:
		return a.widgetsPage(4, y+6, w-8)
	case PageNotifications:
		return a.notificationsPage(4, y+6, w-8)
	case PagePlugins:
		return a.pluginsPage(4, y+6, w-8)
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
func couiCategory60(t *tokens60, title string, x, y, w float32) float32 {
	label60(title, x+16, y, 13, t.secondary, 500, max(60, w-32))
	return y + 26
}

func card60(t *tokens60, x, y, w, h, radius float32) *ui.Element {
	// Quiet Desktop Craft 桌面卡片：统一 12dp 利落圆角 + 极细 1px 发丝边框
	if radius <= 0 || radius == 14 || radius == 16 || radius == 24 {
		radius = themes.RadiusCard60
	}
	// TODO(mygo 1.0): .Background(Col(t.surface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	card := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(radius), style.Background(Col(t.surface)))
	if t.highContrast {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		card.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
	} else {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		card.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)))
		if !t.dark && t.spec.HasSurfaceShadow {
			// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
			card.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 4, Spread: 0, Color: AlphaCol(0x000000, 0.03)}))
		}
	}
	return &card
}

func modalMotion60(t *tokens60, backdrop, panel *ui.Element) {
	c := ui.Current()
	if t.reducedMotion || c.Preferences().ReduceMotion {
		return
	}
	exit := ui.CubicBezier(.4, 0, 1, 1)
	backdrop.Style(
		style.Enter(style.Opacity(0)),
		style.Exit(style.Opacity(0)),
		ui.Animate(&ui.Transition{
			Animation:    ui.Animation{Duration: motionSettle, Ease: motionEase},
			ExitDuration: motionQuick,
			ExitEase:     exit,
		}),
	)
	panel.Style(
		style.Enter(style.Opacity(0), style.Y(7), style.Scale(.985)),
		style.Exit(style.Opacity(0), style.Y(4), style.Scale(.985)),
		ui.Animate(&ui.Transition{
			Animation:    ui.Animation{Duration: motionSettle, Ease: motionEase},
			ExitDuration: motionQuick,
			ExitEase:     exit,
		}),
	)
}

func modalSurface60(panel *ui.Element, t *tokens60) {
	attrs := []style.Attr{
		style.Radius(themes.RadiusCard60),
		style.Background(Col(t.surface)),
		style.BorderWidth(1),
		style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
	}
	if !t.highContrast {
		attrs = append(attrs, style.Shadow(style.BoxShadow{X: 0, Y: 12, Blur: 36, Spread: 0, Color: AlphaCol(0, .24)}))
	}
	panel.Style(attrs...)
}

func rightLabel60(text string, x, y, w, size float32, rgb uint32, bold bool) *ui.Element {
	size = clampSize60(size)
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w))
	e.Children(func() {
		// TODO(mygo 1.0): .Font(textFamily60(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		line := ui.Text(text).Style(style.Font(textFamily60(text)), style.FontFeatures("tnum"), style.FontSize(size), style.FixedLineHeight(LineHeight(size)), style.TextColor(Col(rgb)), style.SingleLine(true), style.Width(style.Fill), style.TextAlign(style.End))
		if bold {
			// TODO(mygo 1.0): .FontWeight is an attribute now: put s.FontWeight(…) in the element's Style, given a signal or a function of the state
			line.Style(style.FontWeight(600))
		}
	})
	return &e
}

func label60(text string, x, y, size float32, rgb uint32, weight int, maxw float32) *ui.Element {
	return labelWeight60(text, x, y, size, rgb, weight, maxw)
}

func centered60(text string, x, y, w, h, size float32, rgb uint32, weight int) *ui.Element {
	return centeredWeight60(text, x, y, w, h, size, rgb, weight)
}

// labelWeight60 places 1.0 shell text at an explicit weight (clamped <= 600, min size 12).
func labelWeight60(text string, x, y, size float32, rgb uint32, weight int, maxw float32) *ui.Element {
	size = clampSize60(size)
	weight = clampWeight60(weight)
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(maxw))
	e.Children(func() {
		// TODO(mygo 1.0): .Font(textFamily60(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Text(text).Style(style.Font(textFamily60(text)), style.FontFeatures("tnum"), style.FontSize(size), style.FixedLineHeight(LineHeight(size)), style.TextColor(Col(rgb)), style.SingleLine(true), style.FontWeight(style.Weight(
			weight)))
	})
	return &e
}

func heading60(text string, x, y, size float32, rgb uint32, maxw float32) *ui.Element {
	return labelWeight60(text, x, y, size, rgb, 600, maxw)
}

func centeredWeight60(text string, x, y, w, h, size float32, rgb uint32, weight int) *ui.Element {
	size = clampSize60(size)
	weight = clampWeight60(weight)
	lh := size * 1.16
	if size >= 24 {
		lh = size * 1.08
	}
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Justify(style.Center), style.Align(style.Center))
	e.Children(func() {
		// TODO(mygo 1.0): .Font(textFamily60(text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Font(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Text(text).Style(style.Font(textFamily60(text)), style.FontFeatures("tnum"), style.FontSize(size), style.FixedLineHeight(lh), style.TextColor(Col(rgb)), style.FontWeight(style.Weight(
			weight)), style.SingleLine(true))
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

func icon60(name string, x, y, size float32, rgb uint32) *ui.Element {
	// 全部通用图标（含 overview / plus / mail / water / stand）100% 走 Lucide 官方原版 SVG
	if name == "plus" {
		return Icon("add", x, y, size, rgb)
	}
	if name == "overview" || name == "mail" || name == "water" || name == "stand" {
		return Icon(name, x, y, size, rgb)
	}
	// 仅 island 为 DotIsle 专属灵动岛胶囊，按 Lucide 2/24 圆帽规范绘制
	if name == "island" {
		e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			u := min(r.W, r.H)
			bw := u * 0.86
			bh := u * 0.44
			bx := r.X + (r.W-bw)/2
			by := r.Y + (r.H-bh)/2
			rad := bh / 2
			sw := max(1.4, u*(2.0/24.0))
			pc.Border(ui.Rect{X: bx, Y: by, W: bw, H: bh}, Col(rgb), sw, rad)
			dotR := max(1.4, bh*0.20)
			pc.Fill(ui.Rect{X: r.X + r.W*0.36 - dotR, Y: r.Y + r.H/2 - dotR, W: dotR * 2, H: dotR * 2}, Col(rgb), dotR)
			pillW := bw * 0.24
			pillH := dotR * 1.25
			pc.Fill(ui.Rect{X: r.X + r.W*0.54, Y: r.Y + r.H/2 - pillH/2, W: pillW, H: pillH}, Col(rgb), pillH/2)
		})
		return &e
	}
	return Icon(name, x, y, size, rgb)
}

// Button60 按 COUI 17 COUIButton 规格渲染全胶囊按钮：
// kind 0 = 主按钮 (COUI primary 实心胶囊), kind 1 = 次按钮 (COUI secondaryButton 胶囊),
// kind 2 = 文字按钮 (无底 primary 字), kind 3 = 软嵌槽按钮 (COUI container4 胶囊).
func Button60(t *tokens60, label string, x, y, w, h float32, text, iconName string, kind int, enabled bool, onClick func()) *ui.Element {
	c := ui.Current()
	var bg style.Color = style.Transparent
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
	var hoverBg style.Color = bg
	switch kind {
	case 0:
		hoverBg = Col(mix(t.blue, 0x000000, .12))
	case 1:
		hoverBg = Col(mix(t.control, t.text, .06))
	case 2:
		hoverBg = AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha)
	case 3:
		hoverBg = Col(mix(t.inset, t.text, .06))
	}
	btnAttrs := []style.Attr{
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(radius),
		style.Justify(style.Center), style.Align(style.Center), style.Gap(5), style.Cursor(style.CursorPointer),
		style.Background(bg),
	}
	if t.highContrast && kind != 2 {
		btnAttrs = append(btnAttrs, style.BorderWidth(1), style.BorderColor(Col(t.border)))
	}
	if enabled {
		btnAttrs = append(btnAttrs,
			style.Hover(style.Background(hoverBg)),
			style.Pressed(style.Scale(0.97)),
			ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		)
	}
	btn := ui.ButtonBase().Style(btnAttrs...).Label(text)
	pressMotion(&Palette{ReducedMotion: t.reducedMotion || c.Preferences().ReduceMotion}, &btn, enabled)
	if !enabled {
		btn.Disabled(true).DimDisabled(false)
		ink = t.muted
	}
	if enabled && onClick != nil {
		btn.OnClick(wrapClick(onClick))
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
				ui.Box().Style(style.Width(iconSize), style.Height(iconSize)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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
					ui.Icon(svg).Style(style.FontSize(iconSize), style.TextColor(Col(labelInk)))
				}
			}
		}
		ui.Text(text).Style(style.Font(textFamily60(text)), style.FontFeatures("tnum"), style.FontSize(fontSize), style.FixedLineHeight(17), style.TextColor(Col(labelInk)), style.FontWeight(500), style.SingleLine(true))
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

func toggle60(t *tokens60, x, y float32, on bool, onClick func()) *ui.Element {
	// 严格对齐 ItosEO/COUI-Kit CouiSwitchDefaults: width=44dp, height=24dp, thumbSize=18dp, thumbPadding=3dp
	c := ui.Current()
	track := t.switchOff
	if on {
		track = t.blue
	}
	btnAttrs := []style.Attr{
		style.Position(style.Absolute), style.Left(x - 4), style.Top(y), style.Width(44), style.Height(24), style.Radius(12), style.Cursor(style.CursorPointer),
		style.Background(Col(track)),
		style.Pressed(style.Scale(0.95)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	}
	if t.highContrast {
		btnAttrs = append(btnAttrs, style.BorderWidth(1), style.BorderColor(Col(t.border)))
	}
	btn := ui.ButtonBase().Style(btnAttrs...).Label("开关")
	if onClick != nil {
		btn.OnClick(wrapClick(onClick))
	}
	btn.Children(func() {
		knobX := float32(3)
		if on {
			knobX = 23
		}
		knobX = appSpringValue(btn, "toggle-thumb", knobX, motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
		thumbAttrs := []style.Attr{
			style.Position(style.Absolute), style.Left(knobX), style.Top(3), style.Width(18), style.Height(18), style.Radius(9),
			style.Background(Col(toggleThumbColor60(t, on))),
			ui.Animate(&ui.Transition{Animation: ui.Snappy, Position: true}),
		}
		if !t.highContrast {
			thumbAttrs = append(thumbAttrs, style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, .22)}))
		}
		ui.Box().Style(thumbAttrs...).IgnoreInput(true)
	})
	return &btn
}

func switchRow60(t *tokens60, label string, x, y, w float32, on bool, onClick func()) {
	label60(label, x, y+2, 13, t.text, 400, w-56)
	toggle60(t, x+w-40, y, on, onClick)
}

func segmented60(t *tokens60, labels []string, x, y, w, h float32, selected int, onSelect func(int)) {
	// Quiet Desktop Craft 桌面分段控件：8dp 外轨 + 6dp 选中滑块
	c := ui.Current()
	outerR := themes.RadiusSegment60
	innerR := max(float32(5), outerR-2)
	track := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(outerR), style.Background(Col(t.control))).IgnoreInput(true)
	segW := (w - 4) / float32(len(labels))
	position := appSpringValue(track, "selected-segment", float32(selected), motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
	selAttrs := []style.Attr{
		style.Position(style.Absolute), style.Left(x + 2 + position*segW), style.Top(y + 2), style.Width(segW), style.Height(h - 4), style.Radius(innerR),
		style.Background(Col(t.controlSelected)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy, Position: true}),
	}
	if t.spec.HasSelectedShadow {
		selAttrs = append(selAttrs, style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 2, Spread: 0, Color: AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha)}))
	}
	ui.Box().Style(selAttrs...).IgnoreInput(true)
	for i, label := range labels {
		i, label := i, label
		left := x + 2 + float32(i)*segW
		segAttrs := []style.Attr{
			style.Position(style.Absolute), style.Left(left), style.Top(y + 2), style.Width(segW), style.Height(h - 4), style.Radius(innerR), style.Cursor(style.CursorPointer),
			style.Background(style.Transparent),
			ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		}
		if i != selected {
			segAttrs = append(segAttrs, style.Hover(style.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
		}
		btn := ui.ButtonBase().Style(segAttrs...).Label(label)
		if onSelect != nil {
			btn.OnClick(wrapClick(func() {
				onSelect(i)
			}))
		}
		btn.Children(func() {
			ink := t.secondary
			weight := 400
			if i == selected {
				ink = t.text
				weight = 600
			}
			centered60(label, 0, 0, segW, h-4, 13, ink, weight)
		})
	}
}

func chip60(t *tokens60, text string, x, y, w, h float32, color uint32, fill bool) {
	if h < 22 {
		h = 22
	}
	bg := AlphaCol(color, t.spec.SemTagBgAlpha())
	ink := color
	if fill {
		bg = Col(color)
		ink = t.onBlue
	}
	// TODO(mygo 1.0): .Background(bg) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(themes.RadiusTag60), style.Background(bg)).IgnoreInput(true)
	centered60(text, x, y, w, h, 12, ink, 500).IgnoreInput(true)
}

func rule60(t *tokens60, x, y, w float32) {
	// TODO(mygo 1.0): .Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(1), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
}

func progressBar60(t *tokens60, x, y, w, h float32, fraction float64, color uint32, track uint32) {
	if h < 4 {
		h = 4
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(h/2), style.Background(Col(track))).IgnoreInput(true)
	fraction = clampF64(fraction, 0, 1)
	if fraction <= 0 {
		return
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w*float32(fraction)), style.Height(h), style.Radius(h/2), style.Background(Col(color))).IgnoreInput(true)
}

// ring60 用单段连续三次贝塞尔圆弧路径（圆头）绘制进度环，满足 6.0 连续单段弧约束。
func ring60(x, y, size, stroke float32, fraction float64, fg, track uint32) {
	if stroke <= 0 {
		stroke = size * 0.1
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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
