// 控制中心主界面、语义令牌与通用控件，由灵动岛实时快照驱动。
package ui

import (
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"time"

	crychicbtn "github.com/ELY-Open-Source/CrychicUI/button"
	crychicchoice "github.com/ELY-Open-Source/CrychicUI/choice"
	crychicket "github.com/ELY-Open-Source/CrychicUI/kit"
	crychicmotion "github.com/ELY-Open-Source/CrychicUI/motion"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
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

func (a *App) loadCenterLayout() {
	if a.layoutLoaded {
		return
	}
	a.layoutLoaded = true
	layout, err := prefs.LoadCenterLayout(filepath.Join(a.Data, "center-layout.json"))
	if err == nil && layout.OverviewCards == nil && a.Data != "" {
		legacyPath := filepath.Join(a.Data, "center-overview.json")
		if _, statErr := os.Stat(legacyPath); statErr == nil {
			if previous, loadErr := prefs.LoadOverview(legacyPath); loadErr == nil {
				layout.OverviewCards = make([]string, 0, len(previous.Cards))
				for _, key := range previous.Cards {
					switch key {
					case "widget:calendar":
						key = "calendar"
					case "widget:screenTime":
						key = "usage"
					}
					layout.OverviewCards = append(layout.OverviewCards, key)
				}
			}
		}
	}
	a.layout = layout
	if err != nil {
		a.pushToast("布局读取失败：" + err.Error())
	}
}

func (a *App) view60() {
	c := ui.Current()
	defer func() {
		if r := recover(); r != nil {
			view60PanicCount.Add(1)
			logPanic(r)
		}
	}()
	a.loadCenterLayout()
	// 真实桌面窗口遵循点屿自身的动画设置（突破 Windows「最佳性能」关闭系统动画时 MyGo 默认降级为 MotionReduced 的限制）；
	// 单元测试（a.Win == nil）保持由 ui.Tester 显式注入的 Preferences 控制。
	if a.Win != nil {
		if a.reducedMotion() {
			c.SetMotion(ui.MotionReduced)
		} else {
			c.SetMotion(ui.MotionFull)
		}
	}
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
	_sz := c.Size().Get()
	w, h := _sz.Width, _sz.Height
	a.shellW60 = w

	th := baseTheme(pal.Dark)
	th.Dark = pal.Dark
	th.Background = Col(t.canvas)
	th.Font = UIFont
	th.Surface, th.SurfaceHover, th.SurfacePressed = Col(t.surface), Col(t.hover), Col(t.inset)
	th.Text, th.TextMuted = Col(t.text), Col(t.secondary)
	th.Accent, th.AccentText = Col(t.blue), Col(t.onBlue)
	th.AccentHover, th.AccentPressed, th.InactiveAccent = Col(mix(t.blue, 0xFFFFFF, .1)), Col(mix(t.blue, 0x000000, .1)), Col(t.blue)
	th.Success, th.Warning, th.Danger = Col(t.green), Col(t.orange), Col(t.red)
	th.Border, th.BorderStrong, th.Focus = Col(t.border), Col(t.border), Col(t.blue)
	th.Radius, th.Spacing = themes.RadiusControl60, 4
	th.DisableAutoDimming = true
	th.FontSize = 14
	initCrychicSound()
	a.applyTheme(c, th)
	c.Root().Style(style.Background(Col(t.canvas)))
	traceFrame(w, h, a.Page)
	a.frameNow = c.Now()

	root := ui.Box().Style(style.Width(style.Fill), style.Height(style.Fill))
	if a.Win != nil {
		st := a.signals()
		root.OnPointerMove(func(px, py float32) {
			st.ptrX, st.ptrY, st.ptrInside = px, py, true
		}).OnHover(func(in bool) {
			if !in {
				st.ptrInside = false
				if a.Win != nil {
					a.Win.Invalidate()
				}
			}
		})
	}
	root.Children(func() {
		opaqueOpening := a.prepareOpening()
		if !opaqueOpening {
			page := ui.Box().Key("page-surface-60").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h))
			page.Children(func() {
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
}

func (a *App) navSelected60(page int) bool {
	if page == PageSettings {
		return a.Page == PageSettings && settingLeaf(a.SettingsTab) != tabFeedback60
	}
	if page == PageFocus60 {
		return a.Page == PageFocus60 || a.Page == PageFocus || a.Page == PageTodos
	}
	if page == PageHydration60 {
		return a.Page == PageHydration60 || a.Page == PageSedentary60
	}
	if page == PageModules60 {
		return a.Page == PageModules60 || a.Page == PagePlugins
	}
	return a.Page == page
}

// ---------------------------------------------------------------------------
// Header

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
	case PageIsland60:
		return "灵动岛", "实时预览、外观圆角、屏幕常驻与上岛模块编排"
	case PageFocus60, PageFocus, PageTodos:
		total := len(a.todayTodos60())
		return "专注与待办", fmt.Sprintf("今日 %d 项任务待推进 · 番茄钟与待办清单", total)
	case PageQuota60:
		state, settings := a.quotaState60()
		readings := quotaReadings60(state)
		if settings["enabled"] == true {
			return "AI 额度", fmt.Sprintf("已接入 %d 个来源", len(readings))
		}
		return "AI 额度", "查看各个 AI 工具还剩多少额度"
	case PageCalendar60:
		calState, calCfg := a.calendarState60()
		sources := calendarList60(calState, "sources")
		if calCfg["enabled"] == true {
			return "日程日历", fmt.Sprintf("已添加 %d 个日历", len(sources))
		}
		return "日程日历", "在灵动岛查看日程并提前提醒"
	case PageMail60:
		if entry := a.mail.active(); entry != nil {
			return "智能邮箱", entry.account.Address + " · " + entry.status
		}
		return "智能邮箱", "新邮件正文摘要上岛、验证码直达与桌面级收发工作台"
	case PageHydration60, PageSedentary60:
		return "健康提醒", "喝水打卡与久坐起身守护，活跃用机自动计时"
	case PageWidgets:
		return "桌面组件", pageDescription(PageWidgets)
	case PageNotifications:
		return "通知与 IM", pageDescription(PageNotifications)
	case PagePlugins:
		return "插件", pageDescription(PagePlugins)
	case PageModules60:
		return "功能中心", "启用的功能会自动出现在左侧导航栏"
	case PageShelf60:
		return "暂存与剪贴板", "文件暂存拖放中转与剪贴板历史"
	case PageSettings:
		idx, sec := settingLocation(settingLeaf(a.SettingsTab))
		return settingsCategories[idx].name, sec.detail
	}
	return Pages[page%len(Pages)], date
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
	hoverBg := hoverFill60(t)
	if close {
		hoverBg = AlphaCol(t.red, t.spec.SemIconBgAlpha()*1.6)
	}
	btn := ui.ButtonBase().Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(30), style.Height(28), style.Radius(themes.RadiusControl60),
		style.Justify(style.Center), style.Align(style.Center),
		style.Background(style.Transparent),
		style.Hover(style.Background(hoverBg)),
		style.Pressed(style.Scale(0.94)),
		poseOnlySnappy,
	).Label(kind)
	if onClick != nil {
		btn.OnClick(onClick)
	}
	btn.Children(func() {
		ui.Icon(Symbol(kind)).Style(style.FontSize(15), style.TextColor(Col(t.secondary)))
	})
}

// ---------------------------------------------------------------------------
// Scrolling content

func (a *App) content60(t *tokens60, w, h float32) {
	base := a.Page
	if base < 0 || base >= len(a.Scroll) {
		base = a.centerPage()
	}
	sideW := a.desktopSideWidth20()
	bodyX := sideW
	bodyW := max(float32(520), w-sideW)
	clipTop := couiDesktopTopH
	clipHeight := max(float32(200), h-clipTop)
	clipH = float64(clipHeight)

	route := fmt.Sprintf("content60-%d", base)
	body := ui.Box().Key(route).Style(style.Position(style.Absolute), style.Left(bodyX), style.Top(clipTop), style.Width(bodyW), style.Height(clipHeight), style.Overflow(style.Clip))
	entranceMotionForRoute(&a.Palette, &body, route, 8, motionStandard, a.contentMounted)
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
	searching := strings.TrimSpace(a.topSearchQuery20) != ""
	navW, asideW := float32(0), float32(0)
	if !searching && base == PageSettings {
		navW = settingsNavW60
	}
	if !searching && base == PageIsland60 {
		asideW = a.islandAsideW60(bodyW)
	}
	if !searching && base == PageWidgets {
		asideW = a.widgetAsideW60(bodyW)
	}
	if !searching && base == PageMail60 && len(a.mail.accounts) > 0 {
		body.Children(func() { a.mailClient60(t, bodyW, clipHeight) })
		return
	}
	pageW := bodyW - navW - asideW
	a.islandAsideShown = asideW > 0 && base == PageIsland60
	a.widgetAsideShown = asideW > 0 && base == PageWidgets
	a.widgetSplit60 = base == PageWidgets && bodyW >= widgetSplitMin60
	body.Children(func() {
		scrollSt := ensureScroll(&a.Scroll[base])
		scroller := ui.ScrollView().Scrollbars(true).Style(style.Position(style.Absolute), style.Left(navW), style.Top(0), style.Width(pageW), style.Height(scrollH)).TrackScroll(scrollSt)
		if a.Win != nil {
			gain := float32(2.4)
			if base == PageWidgets || a.contentH[base] > scrollH*2.2 {
				gain = 2.8
			}
			attachSmoothWheel(&scroller, scrollSt, gain)
		}
		scroller.Children(func() {
			page := ui.Box().Style(style.Width(style.Fill), style.Height(max(scrollH, a.contentH[base])))
			page.Children(func() {
				var measured float32
				if searching {
					measured = a.couiSearchResultsView20(t, themes.PageX60, themes.PageTop60, pageW-themes.PageX60*2) + themes.PageBottom60
				} else {
					measured = a.pageBody60WithTop(pageW, base, 0) + themes.PageBottom60
				}
				if measured != a.contentH[base] {
					a.contentH[base] = measured
					a.requestAnimFrame()
				}
			})
		})
		// CrychicUI motion.ScrollProgress：所有 16 个页面内容区顶部阅读进度光条
		if !t.reducedMotion && !t.highContrast && a.contentH[base] > scrollH+24 {
			crychicmotion.ScrollProgress("页面滚动进度", scrollSt).Style(
				style.Position(style.Absolute), style.Left(navW), style.Top(0), style.Width(pageW), style.Height(2.5),
			).IgnoreInput(true)
		}
		if navW > 0 {
			a.settingsNav60(t, navW, clipHeight)
		}
		if a.widgetAsideShown {
			a.widgetAside60(t, pageW, asideW, clipHeight)
		}
		if a.islandAsideShown {
			a.islandAside60(t, pageW, themes.PageTop60, asideW-themes.PageX60)
		}
		if showExtFooter {
			a.extensionFooter(t, navW+themes.PageX60, scrollH, pageW-themes.PageX60*2)
		}
	})
}

// pageMaxW60 caps pages made of forms and lists, whose rows get hard to follow
// when stretched. Boards and galleries (0) use the whole width.
func pageMaxW60(page int) float32 {
	switch page {
	case PageSettings:
		return 920
	case PageModules60, PageShelf60, PageCalendar60, PageMail60, PageHydration60, PageSedentary60, PageNotifications, PagePlugins:
		return 1200
	}
	return 0
}

func (a *App) pageBody60WithTop(w float32, page int, y float32) float32 {
	x := float32(0)
	if limit := pageMaxW60(page); limit > 0 && w > limit {
		x, w = (w-limit)/2, limit
	}
	const padX, padTop = themes.PageX60, themes.PageTop60
	switch page {
	case PageIsland60:
		return a.island20Page(x, y, w)
	case PageModules60:
		return a.modulesHubPage(x+padX, y+padTop, w-padX*2)
	case PageShelf60:
		return a.shelfWorkbench60Page(x+padX, y+padTop, w-padX*2)
	case PageSettings:
		return a.settingsInlinePage60(x+padX, y+padTop, w-padX*2)
	case PageFocus60, PageFocus, PageTodos:
		return a.focus20Page(x, y, w)
	case PageQuota60:
		return a.quota20Page(x+padX, y+padTop, w-padX*2)
	case PageCalendar60:
		return a.calendar60Page(x+padX, y+padTop, w-padX*2)
	case PageMail60:
		return a.mail20Page(x+padX, y+padTop, w-padX*2)
	case PageHydration60, PageSedentary60:
		return a.health20Page(x+padX, y+padTop, w-padX*2)
	case PageWidgets:
		return a.widgetsPage(x, y, w)
	case PageNotifications:
		return a.notificationsPage60(x+padX, y+padTop, w-padX*2)
	case PagePlugins:
		return a.pluginsPage(x+padX, y+padTop, w-padX*2)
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

func couiCategory60(t *tokens60, title string, x, y, w float32) float32 {
	heading60(title, x, y, 14, t.text, w)
	return y + 30
}

func card60(t *tokens60, x, y, w, h, radius float32) *ui.Element {
	if radius <= 0 || radius > themes.RadiusCard60+2 {
		radius = themes.RadiusCard60
	}
	// 全站卡片基于 CrychicUI kit.Card 并在非减动效/非高对比度下叠加跨重建持久化的指针跟随柔光，
	// 彻底避免概览页播放进度刷新重建树时 fx.MagicCard 局部光标动画归零导致鼠标光团凭空消失。
	card := crychicket.Card()
	card.Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Padding(0), surface60(t, radius), poseOnlySnappy)
	if !t.highContrast && !t.reducedMotion && currentBuildApp != nil && currentBuildApp.Win != nil {
		app := currentBuildApp
		st := app.signals()
		card.OnPointerMove(func(lx, ly float32) {
			wx, wy := card.LocalToWindow(lx, ly)
			st.ptrX, st.ptrY, st.ptrInside = wx, wy, true
			card.Repaint()
		}).OnHover(func(_ bool) {
			card.Repaint()
		}).Draw(func(p *ui.Painter, r ui.Rect) {
			if p.ReduceMotion() || !st.ptrInside || app.hasActiveModalDialog() {
				return
			}
			// 使用 MyGo 原生 LocalToWindow / WindowToLocal 严格互逆映射，
			// 自动计入侧边栏偏移、顶栏偏移与 ScrollView 滚动偏移，彻底根治滚动错位与侧边栏隔空乱亮。
			lx, ly, ok := card.WindowToLocal(st.ptrX, st.ptrY)
			if !ok || lx < 0 || lx > r.W || ly < 0 || ly > r.H {
				return
			}
			px, py := r.X+lx, r.Y+ly
			p.Clip(r, radius, func() {
				accent := p.Theme().Accent
				reach := p.Theme().Space(26)
				peak := float32(0.055)
				if t.dark {
					peak = 0.085
				}
				p.FillRadialGradient(
					ui.Rect{X: px - reach, Y: py - reach, W: reach * 2, H: reach * 2},
					ui.RadialGradient{Stops: []ui.GradientStop{
						{At: 0, Color: accent.Alpha(peak)},
						{At: 0.52, Color: accent.Alpha(peak * 0.32)},
						{At: 1, Color: style.Transparent},
					}},
					0,
				)
			})
		})
	}
	return &card
}

// surface60 is the one card look: solid fill, hairline border, soft layered elevation.
func surface60(t *tokens60, radius float32) style.Attr {
	attrs := []style.Attr{style.Radius(radius), style.Background(Col(t.surface)), style.BorderWidth(1)}
	if t.highContrast {
		attrs = append(attrs, style.BorderColor(Col(t.border)))
		return style.Of(attrs...)
	}
	attrs = append(attrs, hairline60(t))
	if t.spec.HasSurfaceShadow {
		attrs = append(attrs, style.Shadow(
			style.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSurface.RGB, t.spec.ShadowSurface.Alpha)},
			style.BoxShadow{Y: 4, Blur: 12, Spread: -3, Color: AlphaCol(t.spec.ShadowSurface.RGB, t.spec.ShadowSurface.Alpha*0.85)},
		))
	}
	return style.Of(attrs...)
}

func hairline60(t *tokens60) style.Attr {
	if t.highContrast {
		return style.BorderColor(Col(t.border))
	}
	return style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
}

func hoverFill60(t *tokens60) style.Color {
	return AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha)
}

func activeFill60(t *tokens60) style.Color {
	return AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha)
}

// iconTile60 is the tinted square that carries a section's or module's icon.
func iconTile60(t *tokens60, icon string, x, y, size float32, color uint32) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size),
		style.Radius(themes.RadiusInset60), style.Background(AlphaCol(color, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		glyph := float32(math.Round(float64(size * .5)))
		icon60(icon, (size-glyph)/2, (size-glyph)/2, glyph, color)
	})
}

// cardHead60 draws a card's icon, title and hairline, and returns the content top.
func cardHead60(t *tokens60, icon, title string, x, y, w float32) float32 {
	icon60(icon, x+16, y+15, 16, t.secondary).IgnoreInput(true)
	heading60(title, x+40, y+13, 14, t.text, max(60, w-140))
	rule60(t, x, y+45, w)
	return y + 46
}

func modalMotion60(t *tokens60, backdrop, panel *ui.Element) {
	// MyGo 1.0 保留模式下任何弹窗内交互触发重建时，Enter(Opacity(0)) 会让整张面板瞬间退回半透明并透出底层页面；
	// 此处不施加 Enter(Opacity(0))，确保模态面板始终 100% 实色清晰且零闪烁。
	_ = t
	_ = backdrop
	_ = panel
}

func modalSurface60(panel *ui.Element, t *tokens60) {
	attrs := []style.Attr{
		style.Radius(themes.RadiusCard60 + 2),
		style.Background(Col(t.surface)),
		style.BorderWidth(1),
		hairline60(t),
	}
	if !t.highContrast {
		attrs = append(attrs, style.Shadow(style.BoxShadow{Y: 2, Blur: 6, Color: AlphaCol(0, .08)}, style.BoxShadow{Y: 18, Blur: 48, Spread: -8, Color: AlphaCol(0, .26)}))
	}
	panel.Style(attrs...)
}

func rightLabel60(text string, x, y, w, size float32, rgb uint32, bold bool) *ui.Element {
	size = clampSize60(size)
	e := ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w))
	e.Children(func() {
		line := ui.Text(text).Style(style.Font(textFamily60(text)), style.FontFeatures("tnum"), style.FontSize(size), style.FixedLineHeight(LineHeight(size)), style.TextColor(Col(rgb)), style.SingleLine(true), style.Width(style.Fill), style.TextAlign(style.End))
		if bold {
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

// Button60 draws every text button of the shell via CrychicUI button components
// (button.Solid / button.Outline / button.Ghost / button.IconLabel), preserving
// exact layout slots, accessibility labels, high-contrast tokens and zero-flicker pose motion.
func Button60(t *tokens60, label string, x, y, w, h float32, text, iconName string, kind int, enabled bool, onClick func()) *ui.Element {
	c := ui.Current()
	radius := min(themes.RadiusControl60, h/2)
	var bg, hoverBg style.Color
	ink, bordered := t.text, true
	switch kind {
	case ButtonKindPrimary:
		bg, hoverBg, ink, bordered = Col(t.blue), Col(mix(t.blue, t.onBlue, .12)), t.onBlue, false
	case ButtonKindText:
		bg, hoverBg, ink, bordered = style.Transparent, activeFill60(t), t.blue, false
	case ButtonKindInset:
		bg, hoverBg, ink = style.Transparent, hoverFill60(t), t.secondary
	case ButtonKindChipOn:
		bg, hoverBg, ink = activeFill60(t), activeFill60(t), t.blue
	default:
		fill := t.surface
		if t.dark {
			fill = t.control
		}
		bg, hoverBg = Col(fill), Col(mix(fill, t.text, .05))
	}

	act := func() {}
	if enabled && onClick != nil {
		act = wrapClick(onClick)
	}
	displayText := text
	if displayText == "" {
		displayText = label
	}
	if displayText == "" {
		displayText = " "
	}

	var btn ui.Element
	if iconName != "" && text == "" {
		btn = crychicbtn.IconButton(displayText, mapIconToCrychicLucide(iconName), act)
	} else if iconName != "" {
		btn = crychicbtn.IconLabel(displayText, mapIconToCrychicLucide(iconName), act)
	} else {
		switch kind {
		case ButtonKindPrimary:
			btn = crychicbtn.Solid(displayText, act)
		case ButtonKindText, ButtonKindInset:
			btn = crychicbtn.Ghost(displayText, act)
		default:
			btn = crychicbtn.Outline(displayText, act)
		}
	}

	size := float32(13)
	if h >= 40 {
		size = 14
	}
	attrs := []style.Attr{
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h),
		style.Padding(0, 8), style.Radius(radius),
		style.Justify(style.Center), style.Align(style.Center), style.Gap(6),
		style.Font(textFamily60(displayText)), style.FontFeatures("tnum"), style.FontSize(size), style.FontWeight(500),
		style.Background(bg), style.TextColor(Col(ink)),
	}
	if bordered || (t.highContrast && kind != ButtonKindText) {
		attrs = append(attrs, style.BorderWidth(1), hairline60(t))
		if kind == ButtonKindChipOn {
			attrs = append(attrs, style.BorderColor(Col(t.blue)))
		}
	} else {
		attrs = append(attrs, style.BorderWidth(0), style.BorderColor(style.Transparent))
	}
	if (kind == ButtonKindSecondary || kind == ButtonKindPrimary) && enabled && !t.highContrast {
		attrs = append(attrs, style.Shadow(style.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSurface.RGB, t.spec.ShadowSurface.Alpha)}))
	}
	if enabled {
		attrs = append(attrs, style.Cursor(style.CursorPointer), style.Hover(style.Background(hoverBg)), style.Pressed(style.Scale(0.97)), poseOnlySnappy)
	}
	btn.Key("btn60-" + label).Label(text).Style(attrs...)
	pressMotion(&Palette{ReducedMotion: t.reducedMotion || c.Preferences().ReduceMotion}, &btn, enabled)
	if !enabled {
		btn.Disabled(true).DimDisabled(false)
		btn.Style(style.Cursor(style.CursorDefault), style.TextColor(Col(t.muted)))
		if kind == ButtonKindPrimary {
			btn.Style(style.Background(Col(t.inset)))
		}
	}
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

// routeTag60 返回当前页面与子页签的完整路由签名，供分段控件与开关隔离状态，避免跨页签键碰撞。
func (a *App) routeTag60() string {
	if a == nil {
		return "0"
	}
	searching := 0
	if strings.TrimSpace(a.topSearchQuery20) != "" {
		searching = 1
	}
	return fmt.Sprintf("%d:%d:%d:%d:%d:%d:%d:%d",
		a.Page, a.SettingsTab, a.islandBaseTab, a.islandAdvSubTab,
		a.quotaSubPage60, a.shelfTab60, a.widgetModeTab, searching)
}

// toggle60 使用 CrychicUI choice.Toggle 原生开关（36×20 物理弹簧轨道 + 16×16 拇指），
// 同时保留跨重建稳定键值、高对比度边框与完整无障碍语义。
func toggle60(t *tokens60, x, y float32, on bool, onClick func()) *ui.Element {
	sig := ui.NewSignal(on)
	btn := crychicchoice.Toggle(" ", sig).Role(ui.RoleButton).Label("开关").Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y+2), style.Width(36), style.Height(20),
		style.Radius(10), style.Overflow(style.Clip), style.Gap(0), style.Cursor(style.CursorPointer),
		style.Pressed(style.Scale(0.95)), poseOnlySnappy,
	)
	if currentBuildApp != nil {
		st := currentBuildApp.signals()
		route := currentBuildApp.routeTag60()
		seq := st.nextBuildSeq("tgl:" + route)
		btn.Key(fmt.Sprintf("tgl60-%s-%d", route, seq))
	}
	if t.highContrast {
		btn.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
	}
	if onClick != nil {
		cb := wrapClick(onClick)
		btn.OnChange(func() {
			cb()
		})
	}
	return &btn
}

// segmented60 is a grey track with one raised thumb that slides to the choice.
func segmented60(t *tokens60, labels []string, x, y, w, h float32, selected int, onSelect func(int)) {
	segmentedKeyed60(t, "", labels, x, y, w, h, selected, onSelect)
}

// segmentedKeyed60 为分段滑块分配按完整页面路由与出现序号隔离的稳定键，
// 不再依赖随时变动的 y 坐标，且将滑块位置严格钳制在轨道范围内，根治跨页/碰撞导致的选择滑块乱飞。
func segmentedKeyed60(t *tokens60, explicitKey string, labels []string, x, y, w, h float32, selected int, onSelect func(int)) {
	if len(labels) == 0 {
		return
	}
	c := ui.Current()
	outerR := themes.RadiusSegment60 + 1
	innerR := outerR - 2
	trackFill := t.inset
	if t.dark && !t.highContrast {
		trackFill = t.canvas
	}
	route := "0"
	var segKey string
	if currentBuildApp != nil {
		route = currentBuildApp.routeTag60()
		st := currentBuildApp.signals()
		if explicitKey != "" {
			seq := st.nextBuildSeq("seg-id:" + route + ":" + explicitKey)
			if seq == 0 {
				segKey = fmt.Sprintf("seg60-%s-id-%s", route, explicitKey)
			} else {
				segKey = fmt.Sprintf("seg60-%s-id-%s-%d", route, explicitKey, seq)
			}
		} else {
			joined := strings.Join(labels, "|")
			seq := st.nextBuildSeq("seg-lbl:" + route + ":" + joined)
			segKey = fmt.Sprintf("seg60-%s-%s-%d", route, joined, seq)
		}
	} else if explicitKey != "" {
		segKey = "seg60-id-" + explicitKey
	} else {
		segKey = fmt.Sprintf("seg60-%s-%d-%d", strings.Join(labels, "|"), int(math.Round(float64(x))), int(math.Round(float64(y))))
	}
	ui.Box().Key(segKey+"-track").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(outerR), style.Background(Col(trackFill)), style.BorderWidth(1), hairline60(t)).IgnoreInput(true)
	pitch := (w - 4) / float32(len(labels))
	if selected >= 0 && selected < len(labels) {
		position := namedSpringValue(segKey, float32(selected), motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
		position = clampF32(position, 0, float32(len(labels)-1))
		thumb := ui.Box().Key(segKey+"-thumb").Style(style.Position(style.Absolute), style.Left(x+2), style.Top(y+2), style.X(position*pitch), style.Width(pitch), style.Height(h-4), style.Radius(innerR),
			style.Background(Col(t.controlSelected))).IgnoreInput(true)
		if t.highContrast {
			thumb.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
		} else {
			thumb.Style(style.Shadow(style.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha)}))
		}
	}
	for i, label := range labels {
		i, label := i, label
		btn := ui.ButtonBase().Key(fmt.Sprintf("%s-opt-%d", segKey, i)).Style(style.Position(style.Absolute), style.Left(x+2+float32(i)*pitch), style.Top(y+2), style.Width(pitch), style.Height(h-4),
			style.Radius(innerR), style.Cursor(style.CursorPointer)).Label(label).AccessSelected(i == selected)
		if onSelect != nil {
			btn.OnClick(wrapClick(func() {
				playSelectCue()
				onSelect(i)
			}))
		}
		btn.Children(func() {
			ink, weight := t.secondary, 400
			if i == selected {
				ink, weight = t.text, 500
			}
			centered60(label, 0, 0, pitch, h-4, 13, ink, weight)
		})
	}
}

func chip60(t *tokens60, text string, x, y, w, h float32, color uint32, fill bool) {
	if text == "" {
		return
	}
	h = max(h, 20)
	bg, ink := AlphaCol(color, t.spec.SemTagBgAlpha()), color
	if fill {
		bg, ink = Col(color), t.onBlue
	}
	// 使用 CrychicUI kit.Card 渲染标签胶囊，避免 display.Badge 内置 kit.Arrive 在页面状态重建时反复淡入闪烁。
	pill := crychicket.Card().Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h),
		style.Padding(0, 6), style.Justify(style.Center), style.Align(style.Center),
		style.Radius(h/2), style.Background(bg), style.BorderWidth(0), style.BorderColor(style.Transparent),
		style.Shadow(style.BoxShadow{}),
	).IgnoreInput(true)
	if t.highContrast {
		pill.Style(style.BorderWidth(1), style.BorderColor(Col(color)))
	}
	pill.Children(func() {
		ui.Text(text).Style(style.Font(textFamily60(text)), style.FontSize(12), style.FontWeight(500), style.TextColor(Col(ink)), style.SingleLine(true))
	})
}

func rule60(t *tokens60, x, y, w float32) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(1), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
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

// attachSmoothWheel 为任意 ScrollView 挂载平滑鼠标滚轮步长加速（仅作用于普通鼠标滚轮，
// 精确触控板完全走原生 1:1 手势），彻底消除 MyGo 默认滚轮过慢问题。
func attachSmoothWheel(scroller *ui.Element, scrollSt *ui.ScrollState, gain float32) {
	if scroller == nil || scrollSt == nil || gain <= 1 {
		return
	}
	scroller.OnScroll(func(ev ui.ScrollEvent) bool {
		if ev.Precise || ev.DY == 0 {
			return false
		}
		maxY := scrollSt.MaxY()
		if maxY <= 0 {
			return false
		}
		curY := scrollSt.Y()
		if _, ty, ok := scrollSt.Target(); ok {
			curY = ty
		}
		step := ev.DY * gain
		targetY := min(max(curY+step, 0), maxY)
		scrollSt.ScrollTo(scrollSt.X(), targetY, ui.Animation{Duration: 120 * time.Millisecond, Ease: ui.EaseOut})
		return true
	})
}
