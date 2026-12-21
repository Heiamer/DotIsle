// DotIsle 1.0 control-center shell (B-E). The 6.0 shell is a persistent
// sidebar plus a compact inline header; every page below it is production UI
// driven by the live island snapshot.
package ui

import (
	"dotisle/settings/couimotion"
	"dotisle/settings/desktop"
	"dotisle/settings/i18n"
	"dotisle/settings/themes"
	"fmt"
	"math"
	"time"

	"github.com/egoist/mygo/ui"
)

const (
	sidebarW60     float32 = 204
	contentX60     float32 = sidebarW60 + 26
	contentTop60   float32 = 66
	contentEnd60   float32 = 27
	sidebarItemH60 float32 = 36
	sidebarPitch60 float32 = 40
)

func sidebarWidth60(c *ui.Context, w float32) float32 {
	ts := textScale(c)
	side := sidebarW60
	if ts > 1.01 {
		side = sidebarW60 * (1 + (ts-1)*0.42)
	}
	if w > 0 {
		maxSide := max(float32(148), w*0.34)
		if w < 640 {
			side = min(side, max(float32(148), w*0.30))
		} else {
			side = min(side, maxSide)
		}
	}
	return side
}

func sidebarItemHeight60(c *ui.Context) float32 {
	ts := textScale(c)
	if ts <= 1.01 {
		return sidebarItemH60
	}
	return max(sidebarItemH60, LineHeight(13*ts)+12)
}

func sidebarPitch60Scaled(c *ui.Context) float32 {
	ts := textScale(c)
	if ts <= 1.01 {
		return sidebarPitch60
	}
	return sidebarItemHeight60(c) + 4*ts
}

func contentTop60Scaled(c *ui.Context) float32 {
	ts := textScale(c)
	if ts <= 1.01 {
		return contentTop60
	}
	return max(contentTop60, 20+LineHeight(21*ts)+18)
}

// tokens60 从 themes.Tokens60 派生控制中心 B-E 与公共外壳所需的全部语义与中性色令牌。
type tokens60 struct {
	canvas, sidebar, surface, inset, control, controlSelected uint32
	text, secondary, muted                                    uint32
	blue, onBlue                                              uint32
	focus, water, green, orange, red, music, sponsorRose      uint32
	border, hover, rowActive, switchOff                       uint32
	dark, reducedMotion                                       bool
	spec                                                      themes.Palette60
}

func theme60(p *Palette) tokens60 {
	spec := themes.Tokens60(p.Dark)
	border := mix(spec.BgSurface, spec.BorderSurface.RGB, spec.BorderSurface.Alpha)
	hover := mix(spec.BgSurface, spec.BgRowHover.RGB, spec.BgRowHover.Alpha)
	rowActive := mix(spec.BgSurface, spec.BgRowActive.RGB, spec.BgRowActive.Alpha)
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
		sponsorRose:     spec.SponsorRose,
		border:          border,
		hover:           hover,
		rowActive:       rowActive,
		switchOff:       spec.SwitchTrackOff,
		dark:            spec.Dark,
		reducedMotion:   p.ReducedMotion,
		spec:            spec,
	}
}

func (a *App) view60(c *ui.Context) {
	defer func() {
		if r := recover(); r != nil {
			logPanic(r)
		}
	}()
	a.releaseLayoutPreview()
	if a.extensionEnabled(PageWidgets) {
		a.loadOverview()
	}
	a.loadCenterLayout()
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State, c.Preferences().HighContrast)
	a.syncBackdropTheme()
	pal := &a.Palette
	pal.ReducedMotion = pal.ReducedMotion || c.Preferences().ReduceMotion
	t := theme60(pal)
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
	th.Radius, th.Spacing = FieldRadius, scaledMetric(c, 4)
	th.DisableAutoDimming = true
	th.FontSize = scaledSize(c, 14)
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
				sideW := sidebarWidth60(c, w)
				contentLeft := sideW + 26
				contentTop := contentTop60Scaled(c)
				a.sidebar60(c, &t, sideW, h)
				a.header60(c, &t, sideW, contentLeft, w, h)
				bannerOffset := float32(0)
				if st, showBanner := a.healthBannerVisible60(); showBanner {
					bannerW := max(float32(120), w-contentLeft-contentEnd60)
					bannerH := healthBannerHeight60For(st)
					a.healthBanner60(c, &t, contentLeft, contentTop, bannerW, bannerH, st)
					bannerOffset = bannerH + healthBannerGap60
				}
				a.content60(c, &t, contentLeft, contentTop, w, h, bannerOffset)
			})
		}
		if !opaqueOpening {
			a.dialogViews(c, w, h)
			if a.Page == PageFocus60 || a.Page == PageFocus || a.Page == PageTodos {
				a.focusDialogs(c)
			}
			a.errorDrawerView(c, w, h)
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
	return a.Page == page
}

func (a *App) sidebar60(c *ui.Context, t *tokens60, sideW, h float32) {
	ts := textScale(c)
	itemH := sidebarItemHeight60(c)
	pitch := sidebarPitch60Scaled(c)
	itemW := max(float32(110), sideW-27)
	ui.Box(c).Absolute().Left(0).Top(0).Width(sideW).Height(h).Background(Col(t.sidebar)).IgnoreInput(true)
	// 侧边栏与画布之间的极细 1px 分割线（ColorOS 17 克制分层）
	sideDivider := AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)
	if !a.Palette.HighContrast && t.spec.Divider.Alpha < 0.99 {
		if t.dark {
			sideDivider = AlphaCol(0xFFFFFF, 0.08)
		} else {
			sideDivider = AlphaCol(0x000000, 0.05)
		}
	}
	ui.Box(c).Absolute().Left(sideW - 1).Top(0).Width(1).Height(h).Background(sideDivider).IgnoreInput(true)

	items := []navItem60{
		{PageOverview60, "概览", "overview", ""},
		{PageIsland60, "灵动岛", "island", ""},
		{PageFocus60, "专注与待办", "timer", ""},
	}
	if a.extensionEnabled(PageWidgets) {
		items = append(items, navItem60{PageWidgets, "桌面组件", "folder", ""})
	}
	items = append(items, navItem60{PageSettings, "系统设置", "settings", ""})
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

	statusH := max(float32(28), LineHeight(12*ts)+10)
	sponsorH := max(float32(34), LineHeight(13*ts)+14)
	guideH := max(float32(32), LineHeight(13*ts)+12)
	footerBottomPad := float32(12)
	statusY := h - footerBottomPad - statusH
	sponsorY := statusY - 10 - sponsorH
	guideY := sponsorY - 8 - guideH
	navClipH := max(float32(60), guideY-16-8)

	navContentH := float32(len(items)) * pitch
	if len(ext) > 0 {
		navContentH += 10 + LineHeight(12*ts) + 18 + float32(len(ext))*pitch
	}
	ui.Scroll(c.Key("sidebar60-nav-scroll")).Absolute().Left(0).Top(16).Width(sideW - 1).Height(navClipH).
		Scrollbars(false).Children(func() {
		navBox := ui.Box(c.Key("sidebar60-nav-container")).Width(sideW - 1).Height(navContentH).Role(ui.RoleNavigation).Label("侧边导航")
		navBox.Children(func() {
			// ColorOS 17 floating active capsule indicator driven by CouiNavPillMotion spring.
			extTop := float32(len(items))*pitch + 10 + 10 + LineHeight(12*ts) + 8
			if pillY, ok := a.selectedNavY60(items, 0, ext, extTop, pitch); ok {
				rect := couiNavPillSample(c, navBox, "coui-nav-pill", couimotion.Rect{
					X: 13, Y: float64(pillY), W: float64(itemW), H: float64(itemH),
				}, t.reducedMotion)
				pill := ui.Box(c).Absolute().Left(float32(rect.X)).Top(float32(rect.Y)).
					Width(float32(rect.W)).Height(float32(rect.H)).Radius(14).IgnoreInput(true)
				if a.Palette.HighContrast {
					pill.Background(Col(t.controlSelected)).Border(1, Col(t.border))
				} else if t.dark {
					pill.Background(Col(t.surface)).Border(1, AlphaCol(0xFFFFFF, 0.12))
				} else {
					pill.Background(Col(t.surface)).Border(1, AlphaCol(0x000000, 0.04))
				}
				// Subtle ColorOS 17 left accent indicator bar inside active pill.
				barH := min(float32(16), float32(rect.H)*0.48)
				ui.Box(c).Absolute().Left(float32(rect.X) + 3).Top(float32(rect.Y) + (float32(rect.H)-barH)/2).
					Width(3).Height(barH).Radius(1.5).Background(Col(t.blue)).IgnoreInput(true)
			}
			a.navItems60(c, t, items, 0, itemW, itemH, pitch)
			if len(ext) > 0 {
				y := float32(len(items))*pitch + 10
				rule60(c, t, 24, y, max(float32(80), sideW-53))
				label60(c, "扩展模块", 24, y+10, 12, t.muted, 500, max(float32(80), sideW-48))
				a.navItems60(c, t, ext, extTop, itemW, itemH, pitch)
			}
		})
	})

	// 侧边栏底部上手引导入口 + 赞助支持按钮（ColorOS 17 零阴影卡片 + 弹簧按压反馈）
	guideIconSz := 16 * (1 + (ts-1)*0.35)
	guideBtn := ui.ButtonBase(c.Key("sidebar-quick-start")).Absolute().Left(13).Top(guideY).Width(itemW).Height(guideH).
		Radius(12).Label("上手引导").Cursor(ui.CursorPointer)
	couiPressMotion(c, t.reducedMotion, &guideBtn, true, true, itemW*guideH)
	if guideBtn.Hovered() {
		guideBtn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	if guideBtn.Clicked() {
		a.startGestureTutorial()
	}
	guideBtn.Children(func() {
		icon60(c, "play_arrow", 12, (guideH-guideIconSz)/2, guideIconSz, t.blue).IgnoreInput(true)
		ui.Box(c).Absolute().Left(12 + guideIconSz + 8).Top(0).Width(max(float32(60), itemW-(12+guideIconSz+16))).Height(guideH).Justify(ui.Center).AlignItems(ui.Start).IgnoreInput(true).Children(func() {
			ui.Text(c, "上手引导").FontSize(13 * ts).FontWeight(500).TextColor(Col(t.secondary)).IgnoreInput(true)
		})
	})

	sponsorBtn := ui.ButtonBase(c.Key("sidebar-sponsor")).Absolute().Left(13).Top(sponsorY).Width(itemW).Height(sponsorH).
		Radius(12).Label(i18n.Tr("打开赞助支持弹窗")).Cursor(ui.CursorPointer)
	couiPressMotion(c, t.reducedMotion, &sponsorBtn, true, true, itemW*sponsorH)
	if a.Palette.HighContrast {
		sponsorBtn.Background(Col(t.surface)).Border(1, Col(t.border))
	} else if t.dark {
		sponsorBtn.Background(Col(t.surface)).Border(1, AlphaCol(0xFFFFFF, 0.13))
	} else {
		sponsorBtn.Background(Col(t.surface)).Border(1, AlphaCol(0x000000, 0.04))
	}
	if sponsorBtn.Clicked() {
		a.openSponsorDialog()
	}
	sponsorBtn.Children(func() {
		ui.Box(c).Absolute().Left(14).Top(0).Width(18).Height(sponsorH).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
			ui.Text(c, "♥").FontSize(13 * ts).FontWeight(600).TextColor(Col(0xFF4F7B)).IgnoreInput(true)
		})
		ui.Box(c).Absolute().Left(36).Top(0).Width(max(float32(60), itemW-64)).Height(sponsorH).Justify(ui.Center).AlignItems(ui.Start).IgnoreInput(true).Children(func() {
			ui.Text(c, i18n.Tr("赞助支持")).FontSize(13 * ts).FontWeight(500).TextColor(Col(t.text)).IgnoreInput(true)
		})
		ui.Box(c).Absolute().Left(itemW - 28).Top(0).Width(18).Height(sponsorH).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
			ui.Text(c, "›").FontSize(14 * ts).FontWeight(500).TextColor(Col(t.muted)).IgnoreInput(true)
		})
	})

	// Resident island status, bottom-left (live health badge, opens error drawer).
	st := a.healthStatus60()
	dotColor := st.semanticColor(t)
	statusBtn := ui.ButtonBase(c.Key("sidebar-health-status")).Absolute().Left(13).Top(statusY).Width(itemW).Height(statusH).
		Radius(8).Label(st.label).Cursor(ui.CursorPointer)
	if statusBtn.Hovered() {
		statusBtn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	} else if st.level != healthHealthy {
		statusBtn.Background(AlphaCol(dotColor, 0.10))
	}
	if statusBtn.Clicked() {
		a.openErrorDrawer()
	}
	statusBtn.Children(func() {
		ui.Box(c).Absolute().Left(9).Top((statusH - 7) / 2).Width(7).Height(7).Radius(3.5).Background(Col(dotColor)).IgnoreInput(true)
		labelInk := t.secondary
		if st.level == healthDisconnected {
			labelInk = t.red
		} else if st.level != healthHealthy {
			labelInk = t.text
		}
		labelY := max(float32(2), (statusH-LineHeight(12*ts))/2)
		label60(c, st.label, 23, labelY, 12, labelInk, 400, max(float32(60), itemW-60)).IgnoreInput(true)
		if count := len(a.errorHistory); count > 0 {
			badgeText := fmt.Sprintf("%d", count)
			badgeBg := t.inset
			badgeInk := t.secondary
			if st.level != healthHealthy {
				badgeBg = dotColor
				badgeInk = 0xFFFFFF
			}
			badgeH := max(float32(18), LineHeight(12*ts)+2)
			badgeW := max(float32(26), textWidth60(badgeText, 12*ts)+12)
			badgeX := itemW - badgeW - 8
			badgeY := (statusH - badgeH) / 2
			ui.Box(c).Absolute().Left(badgeX).Top(badgeY).Width(badgeW).Height(badgeH).Radius(badgeH / 2).Background(Col(badgeBg)).IgnoreInput(true)
			centered60(c, badgeText, badgeX, badgeY, badgeW, badgeH, 12, badgeInk, 600).IgnoreInput(true)
		}
	})
}

func (a *App) selectedNavY60(primary []navItem60, primaryY float32, ext []navItem60, extY, pitch float32) (float32, bool) {
	for i, item := range primary {
		if a.navSelected60(item.page) {
			return primaryY + float32(i)*pitch, true
		}
	}
	for i, item := range ext {
		if a.navSelected60(item.page) {
			return extY + float32(i)*pitch, true
		}
	}
	return 0, false
}

func (a *App) navItems60(c *ui.Context, t *tokens60, items []navItem60, y, itemW, itemH, pitch float32) {
	ts := textScale(c)
	fontSz := 13 * ts
	iconSz := 15 * (1 + (ts-1)*0.35)
	for i, item := range items {
		top := y + float32(i)*pitch
		selected := a.navSelected60(item.page)
		btn := ui.ButtonBase(c).Absolute().Left(13).Top(top).Width(itemW).Height(itemH).
			Radius(14).Role(ui.RoleTab).AccessSelected(selected).Label(item.label).Cursor(ui.CursorPointer)
		if selected {
			btn.Current(ui.CurrentPage)
		}
		// Active fill is rendered by the floating spring-gliding capsule underneath.
		btn.Background(ui.Transparent)
		if btn.Hovered() && !selected {
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		}
		couiPressMotion(c, t.reducedMotion, &btn, true, true, itemW*itemH)
		if btn.Clicked() {
			if item.page == PageSettings {
				a.openSettings(TabRoot)
			} else {
				a.navigate(item.page)
			}
		}
		ink := t.secondary
		iconInk := t.muted
		weight := 500
		if selected {
			ink = t.blue
			iconInk = t.blue
			weight = 600
		}
		btn.Children(func() {
			icon60(c, item.icon, 13, (itemH-iconSz)/2, iconSz, iconInk)
			tagW := float32(0)
			if item.badge != "" {
				tagW = max(float32(38), textWidth60(item.badge, 12*ts)+14)
			}
			textX := 13 + iconSz + 8
			titleW := max(float32(60), itemW-textX-tagW-10)
			titleBox := ui.Box(c).Absolute().Left(textX).Top(0).Width(titleW).Height(itemH).
				Justify(ui.Center).AlignItems(ui.Start).IgnoreInput(true)
			titleBox.Children(func() {
				line := ui.Text(c, item.label).Font(textFamily60(item.label)).FontSize(fontSz).FixedLineHeight(LineHeight(fontSz)).
					TextColor(Col(ink)).FontWeight(weight)
				if ts <= 1.01 {
					line.SingleLine()
				}
			})
			if item.badge != "" {
				tagH := max(float32(22), LineHeight(12*ts)+4)
				tagX := itemW - tagW - 6
				tagY := (itemH - tagH) / 2
				ui.Box(c).Absolute().Left(tagX).Top(tagY).Width(tagW).Height(tagH).Radius(themes.RadiusTag60).
					Background(Col(t.inset)).IgnoreInput(true)
				centered60(c, item.badge, tagX, tagY, tagW, tagH, 12, t.secondary, 500).IgnoreInput(true)
			}
		})
	}
}

// ---------------------------------------------------------------------------
// Header

func (a *App) pageHeaderActionsWidth60(page int) float32 {
	switch page {
	case PageHome, PageOverview60:
		return 86 + 12 + 152
	case PageIsland60:
		return 196
	case PageSettings:
		if settingLeaf(a.SettingsTab) == tabIslandOverview {
			return 196
		}
	case PageQuota60:
		return 95 + 12 + 210
	case PageMail60:
		return 112
	case PageHydration60:
		return 118
	case PageFocus60, PageFocus, PageTodos:
		return 112 + 12 + 96
	}
	return 0
}

func (a *App) header60(c *ui.Context, t *tokens60, sideW, contentLeft, w, h float32) {
	ts := textScale(c)
	// Drag strip sits under the controls; later children win input.
	ui.Box(c).Absolute().Left(sideW).Top(0).Width(max(float32(80), w-sideW)).Height(contentTop60Scaled(c) - 4).DragWindow()
	page := a.Page
	title, subtitle := a.title60(page)
	titleW := textWidth60(title, 21*ts)

	searchW := float32(156)
	if ts > 1.01 {
		searchW = min(float32(248), max(float32(156), textWidth60("搜索", 13*ts)+textWidth60("Ctrl+K", 12*ts)+60))
	}
	right := w - 110
	searchLeft := right - searchW
	actionsRight := searchLeft - 10
	pageActW := a.pageHeaderActionsWidth60(page)

	showSearch := w-contentLeft >= 480 && searchLeft >= contentLeft+titleW+12
	showPageActions := showSearch && pageActW > 0 && actionsRight-pageActW >= contentLeft+titleW+12

	maxHeadingRight := w - 110
	if showPageActions {
		maxHeadingRight = actionsRight - pageActW - 12
	} else if showSearch {
		maxHeadingRight = searchLeft - 12
	}
	availW := max(float32(60), maxHeadingRight-contentLeft)
	headingW := min(max(float32(60), titleW+8), min(float32(360)*ts, availW))
	heading60(c, title, contentLeft, 20, 21, t.text, headingW)
	subW := maxHeadingRight - (contentLeft + headingW + 12)
	if subW >= 80 && ts <= 1.35 {
		label60(c, subtitle, contentLeft+headingW+12, 27, 12.5, t.muted, 400, subW).Clip()
	}

	if showSearch {
		a.headerActions60(c, t, w, showPageActions)
	}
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
		return "概览", date
	case PageIsland60:
		return "灵动岛", "所有更改即时生效"
	case PageFocus60, PageFocus, PageTodos:
		total := len(a.todayTodos60())
		return "专注与待办", fmt.Sprintf("今日 %d 项任务待推进", total)
	case PageQuota60:
		state, settings := a.quotaState60()
		readings := quotaReadings60(state)
		catalog := quotaList60(state, "catalog")
		if settings["enabled"] == true {
			return "AI 额度", fmt.Sprintf("可选扩展模块，已接入 %d / %d 个来源", len(readings), len(catalog))
		}
		return "AI 额度", "可选扩展模块 · 默认关闭"
	case PageMail60:
		if len(a.mail.accounts) > 0 {
			return "邮箱验证", fmt.Sprintf("已接入 %d 个 IMAP 账户，自动捕捉收件箱新验证码", len(a.mail.accounts))
		}
		return "邮箱验证", "登录常用 IMAP 邮箱，验证码即时弹窗到灵动岛"
	case PageHydration60:
		return "喝水提醒", "累计电脑前活跃用机时长，规律补水"
	case PageSedentary60:
		return "久坐提醒", "连续用机定时提醒起身放松，离席自动重计"
	case PageWidgets:
		return "桌面组件", pageDescription(PageWidgets)
	case PageNotifications:
		return "通知", pageDescription(PageNotifications)
	case PagePlugins:
		return "插件", pageDescription(PagePlugins)
	case PageSettings:
		catIdx, section := settingLocation(settingLeaf(a.SettingsTab))
		return "系统设置", settingsCategories[catIdx].name + " · " + section.name
	}
	return Pages[page%len(Pages)], date
}

func (a *App) headerActions60(c *ui.Context, t *tokens60, w float32, showPageActions bool) {
	ts := textScale(c)
	right := w - 110
	searchW := float32(156)
	searchH := themes.SearchCapsuleH60
	if ts > 1.01 {
		searchW = min(float32(248), max(float32(156), textWidth60("搜索", 13*ts)+textWidth60("Ctrl+K", 12*ts)+60))
		searchH = max(themes.SearchCapsuleH60, LineHeight(13*ts)+14)
	}
	a.headerSearchButton60(c, t, right-searchW, 13, searchW, searchH)
	if !showPageActions {
		return
	}
	actionsRight := right - searchW - 10
	switch a.Page {
	case PageHome, PageOverview60:
		a.overviewHeader60(c, t, actionsRight)
	case PageIsland60:
		a.islandHeader60(c, t, actionsRight)
	case PageSettings:
		if settingLeaf(a.SettingsTab) == tabIslandOverview {
			a.islandHeader60(c, t, actionsRight)
		}
	case PageQuota60:
		a.quotaHeader60(c, t, actionsRight)
	case PageMail60:
		a.mailHeader60(c, t, actionsRight)
	case PageHydration60:
		a.hydrationHeader60(c, t, actionsRight)
	case PageFocus60, PageFocus, PageTodos:
		a.focusTodosHeader60(c, t, actionsRight)
	}
}

func (a *App) headerSearchButton60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	ts := textScale(c)
	btn := ui.ButtonBase(c.Key("header-search-60")).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(h / 2).Label("搜索与跳转").Cursor(ui.CursorPointer)
	bg := Col(t.surface)
	if t.dark {
		bg = Col(t.inset)
	}
	if btn.Hovered() {
		bg = Col(t.hover)
	}
	btn.Background(bg)
	if a.Palette.HighContrast {
		btn.Border(1, Col(t.border))
	} else if t.dark {
		btn.Border(1, AlphaCol(0xFFFFFF, 0.12))
	} else {
		btn.Border(1, AlphaCol(0x000000, 0.05))
	}
	couiPressMotion(c, t.reducedMotion, &btn, true, true, w*h)
	if btn.Clicked() {
		a.togglePalette()
	}
	btn.Children(func() {
		icon60(c, "search", 12, (h-14)/2, 14, t.secondary).IgnoreInput(true)
		label60(c, "搜索", 30, (h-LineHeight(12*ts))/2, 12, t.secondary, 500, max(float32(44), textWidth60("搜索", 12*ts)+4)).IgnoreInput(true)
		badgeW := float32(48)
		badgeH := float32(20)
		if ts > 1.01 {
			badgeW = max(float32(48), textWidth60("Ctrl+K", 12*ts)+12)
			badgeH = min(h-4, max(float32(20), LineHeight(12*ts)+2))
		}
		badgeX := w - badgeW - 6
		badgeY := (h - badgeH) / 2
		ui.Box(c).Absolute().Left(badgeX).Top(badgeY).Width(badgeW).Height(badgeH).Radius(badgeH / 2).
			Background(Col(t.inset)).IgnoreInput(true)
		centered60(c, "Ctrl+K", badgeX, badgeY, badgeW, badgeH, 12, t.muted, 500).IgnoreInput(true)
	})
}

func (a *App) captionButtons60(c *ui.Context, t *tokens60, w float32) {
	caption60(c, t, w-100, 18, "minimize", "最小化", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(c, t, w-68, 18, "maximize", "最大化", false, func() {
		if a.Win != nil {
			a.Win.ToggleMaximize()
		}
	})
	caption60(c, t, w-36, 18, "close", "关闭", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})
}

func captionLabel60(kind string) string {
	switch kind {
	case "minimize":
		return "最小化"
	case "maximize":
		return "最大化"
	case "close":
		return "关闭"
	default:
		return kind
	}
}

func caption60(c *ui.Context, t *tokens60, x, y float32, kind, label string, close bool, onClick func()) {
	if label == "" {
		label = captionLabel60(kind)
	}
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(28).Height(28).Radius(14).Label(label).Cursor(ui.CursorPointer)
	couiPressMotion(c, t.reducedMotion, &btn, true, true, 28*28)
	if close && btn.Hovered() {
		btn.Background(AlphaCol(0xE11D48, .92))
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
		ui.Box(c).Absolute().Left(7).Top(7).Width(14).Height(14).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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

func (a *App) content60(c *ui.Context, t *tokens60, contentLeft, contentTop, w, h, bannerOffset float32) {
	if a.Page == PageSettings {
		clipTop, clipBottom := contentTop+bannerOffset, h-20
		clipH = float64(max(float32(0), clipBottom-clipTop))
		bodyW := max(float32(200), w-contentLeft-contentEnd60)
		body := ui.Box(c).Key("content60-settings").Absolute().Left(contentLeft).Top(clipTop).Width(bodyW).Height(max(float32(0), clipBottom-clipTop))
		body.Children(func() {
			a.settingsInShellView(c, t, bodyW, max(float32(0), clipBottom-clipTop))
		})
		return
	}
	base := a.centerPage()
	clipTop := contentTop + bannerOffset
	if (base == PageIsland60 || base == PageQuota60) && bannerOffset == 0 && textScale(c) <= 1.01 {
		clipTop = 63
	}
	frame := desktop.Grid{Width: w, Height: h, Left: contentLeft, Right: contentEnd60, Top: clipTop, Bottom: 22}.Resolve()
	clipH = float64(frame.Height)
	bodyW := max(float32(200), frame.Width)
	route := fmt.Sprintf("content60-%d", base)
	if base == PageHome || base == PageOverview60 {
		route += fmt.Sprintf("-%d", a.homeView60)
	}
	body := ui.Box(c.Key("content60-stage")).Absolute().Left(frame.X).Top(frame.Y).Width(bodyW).Height(frame.Height)
	couiPageTransitionApply(c, &a.Palette, &body, base, a.contentMounted)
	a.contentMounted = true
	body.Clip()
	body.Children(func() {
		if base == PageIsland60 {
			a.island60Workspace(c, t, bodyW, frame.Height)
			return
		}
		scroller := ui.Scroll(c.Key(route)).Scrollbars(true).Fill().TrackScroll(&a.Scroll[base])
		overscrollY := couiOverscrollSample(c, scroller, "coui-overscroll", &a.Scroll[base], frame.Height, t.reducedMotion)
		scroller.Children(func() {
			page := ui.Box(c).FillWidth().Height(a.contentH[base])
			if overscrollY != 0 {
				page.Translate(0, overscrollY)
			}
			page.Children(func() {
				measured := a.pageBody60(c, bodyW, base) + 20
				if measured != a.contentH[base] {
					a.contentH[base] = measured
					c.AnimationFrame()
				}
			})
		})
		scrollEdges60(c, t, &a.Scroll[base], bodyW, frame.Height)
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
	x, y := float32(0), float32(0)
	switch page {
	case PageHome, PageOverview60:
		return a.overview60Page(c, x, y, w)
	case PageIsland60:
		return a.island60Page(c, x, y, w)
	case PageFocus60, PageFocus, PageTodos:
		return a.focusTodos60Page(c, x, y, w)
	case PageQuota60:
		return a.quota60Page(c, x, y, w)
	case PageMail60:
		return a.mail60Page(c, x, y, w)
	case PageHydration60:
		return a.hydration60Page(c, x, y, w)
	case PageSedentary60:
		return a.sedentary60Page(c, x, y, w)
	case PageWidgets:
		return a.widgetsPage(c, 4, 9, w-8)
	case PageNotifications:
		return a.notificationsPage(c, 4, 9, w-8)
	case PagePlugins:
		return a.pluginsPage(c, 4, 9, w-8)
	}
	return 0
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

func card60(c *ui.Context, t *tokens60, x, y, w, h, radius float32) *ui.Element {
	// ColorOS 17 (suqi8/coui) grouped card: 24dp super-rounded corners, zero shadow.
	if radius <= 0 || radius <= 20 {
		radius = themes.RadiusCard60
	}
	card := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).Background(Col(t.surface)).NoShadow()
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 {
		card.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
	} else if t.dark {
		// AMOLED Dark matte card (#1A1A1A over #000000): 1px subtle inner stroke.
		card.Border(1, AlphaCol(0xFFFFFF, 0.13))
	} else {
		// Light pure white card on #F0F1F2 canvas: ultra-clean subtle hairline, zero shadow.
		card.Border(1, AlphaCol(0x000000, 0.04))
	}
	return &card
}

// preferenceCategory60 renders a ColorOS 17 (suqi8/coui) PreferenceCategory header
// with 13sp secondary label and 8dp bottom rhythm before the grouped card.
func preferenceCategory60(c *ui.Context, t *tokens60, title string, x, y, w float32) float32 {
	ts := textScale(c)
	label60(c, title, x+themes.CardMarginH60, y, themes.FontBodyS, t.secondary, 500, max(float32(80), w-themes.CardMarginH60*2))
	return y + LineHeight(themes.FontBodyS*ts) + themes.PrefCategoryBottom60
}

// preferenceNavRow60 renders a ColorOS 17 single-row preference item with right-aligned
// 13sp labelSecondary assignment value and optional chevron '›' (for sub-page rows only).
func preferenceNavRow60(c *ui.Context, t *tokens60, key, title, assignment string, x, y, w, h float32, showChevron bool, onClick func()) {
	ts := textScale(c)
	btn := ui.ButtonBase(c.Key(key)).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(14).
		Label(title).Cursor(ui.CursorPointer)
	if btn.Pressed() {
		if t.dark {
			btn.Background(AlphaCol(0xFFFFFF, 0.20))
		} else {
			btn.Background(AlphaCol(0x000000, 0.12))
		}
	} else if btn.Hovered() {
		btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	couiPressMotion(c, t.reducedMotion, &btn, true, false, w*h)
	if btn.Clicked() && onClick != nil {
		onClick()
	}
	btn.Children(func() {
		rightPad := float32(16)
		if showChevron {
			ui.Box(c).Absolute().Left(w - 28).Top(0).Width(16).Height(h).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
				ui.Text(c, "›").FontSize(16 * ts).FontWeight(500).TextColor(Col(t.muted)).IgnoreInput(true)
			})
			rightPad = 32
		}
		assignW := float32(0)
		if assignment != "" {
			assignW = min(w*0.42, textWidth60(assignment, themes.FontBodyS*ts)+12)
			assignY := max(float32(2), (h-LineHeight(themes.FontBodyS*ts))/2)
			rightLabel60(c, assignment, w-rightPad-assignW, assignY, assignW, themes.FontBodyS, t.secondary, false).IgnoreInput(true)
		}
		titleW := max(float32(60), w-16-rightPad-assignW-8)
		titleY := max(float32(2), (h-LineHeight(themes.FontBodyM*ts))/2)
		label60(c, title, 16, titleY, themes.FontBodyM, t.text, 500, titleW).IgnoreInput(true)
	})
}

func modalMotion60(c *ui.Context, t *tokens60, backdrop, panel *ui.Element) {
	if c == nil || (t != nil && t.reducedMotion) || c.Preferences().ReduceMotion {
		return
	}
	exit := ui.CubicBezier(.4, 0, 1, 1)
	if backdrop != nil {
		backdrop.Transition(ui.ElementTransition{Duration: motionSettle, Ease: motionEase, ExitDuration: motionQuick, ExitEase: exit, Enter: &ui.Motion{}, Exit: &ui.Motion{}})
	}
	couiModalMotion(c, &Palette{ReducedMotion: t != nil && t.reducedMotion}, panel)
}

// dialog60 wraps ui.DialogBase with consistent backdrop fill, optional panel
// key, and modalMotion60 spring entrance (bypassed under Reduced Motion).
func dialog60(c *ui.Context, p *Palette, open *bool, panelKey string, backdropAlpha float64, build func(backdrop, panel ui.Element)) {
	ui.DialogBase(c, open, func(backdrop, panel ui.Element) {
		if panelKey != "" {
			panel.Key(panelKey)
		}
		backdrop.Background(AlphaCol(0, backdropAlpha))
		t := theme60(p)
		modalMotion60(c, &t, &backdrop, &panel)
		build(backdrop, panel)
	})
}

// interactiveControl applies pointer cursor affordance and theme-aware hover/pressed
// state layering to custom ButtonBase rows, cards, and draggable handles.
func interactiveControl(e *ui.Element, base ui.Color, fg uint32, enabled bool) {
	if e == nil {
		return
	}
	if enabled {
		e.Cursor(ui.CursorPointer)
	} else {
		e.Cursor(ui.CursorDefault)
	}
	hoverLayer(e, base, fg, enabled)
}

func modalSurface60(panel *ui.Element, t *tokens60) {
	surface := t.surface
	if t.dark && t.spec.BorderSurface.Alpha < 0.99 {
		surface = 0x1E1E1E
	}
	panel.Radius(themes.RadiusCard60).Background(Col(surface))
	if t.spec.BorderSurface.Alpha >= 0.99 {
		panel.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).NoShadow()
		return
	}
	if t.dark {
		panel.Border(1, AlphaCol(0xFFFFFF, 0.14)).Shadow(0, 12, 32, 0, AlphaCol(0, .36))
	} else {
		panel.Border(1, AlphaCol(0x000000, 0.06)).Shadow(0, 10, 28, 0, AlphaCol(0, .14))
	}
}

func rightLabel60(c *ui.Context, text string, x, y, w, size float32, rgb uint32, bold bool) *ui.Element {
	ts := textScale(c)
	size = clampSize60(size) * ts
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w)
	e.Children(func() {
		line := ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(size).FixedLineHeight(LineHeight(size)).
			TextColor(Col(rgb)).FillWidth().TextAlign(ui.End)
		if ts <= 1.01 {
			line.SingleLine()
		}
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
	text = i18n.Tr(text)
	ts := textScale(c)
	size = clampSize60(size) * ts
	weight = clampWeight60(weight)
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(maxw)
	e.Children(func() {
		line := ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(size).FixedLineHeight(LineHeight(size)).
			TextColor(Col(rgb)).FontWeight(weight)
		if ts <= 1.01 {
			line.SingleLine()
		}
	})
	return &e
}

func heading60(c *ui.Context, text string, x, y, size float32, rgb uint32, maxw float32) *ui.Element {
	return labelWeight60(c, text, x, y, size, rgb, 600, maxw)
}

func centeredWeight60(c *ui.Context, text string, x, y, w, h, size float32, rgb uint32, weight int) *ui.Element {
	text = i18n.Tr(text)
	ts := textScale(c)
	size = clampSize60(size) * ts
	weight = clampWeight60(weight)
	lh := size * 1.16
	if size >= 24 {
		lh = size * 1.08
	}
	if ts > 1.01 {
		h = max(h, lh+4)
	}
	e := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Justify(ui.Center).AlignItems(ui.Center)
	e.Children(func() {
		line := ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(size).FixedLineHeight(lh).
			TextColor(Col(rgb)).FontWeight(weight)
		if ts <= 1.01 {
			line.SingleLine()
		}
	})
	return &e
}

func textWidth60(text string, size float32) float32 {
	text = i18n.Tr(text)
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
	// 概览菜单专用 2×2 圆角四宫格图标，避免复用带竖线分隔的桌面组件库 SVG
	if name == "overview" {
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true)
		e.Children(func() {
			sq := float32(4.8)
			gap := float32(2.2)
			pad := (size - (sq*2 + gap)) / 2
			for row := 0; row < 2; row++ {
				for col := 0; col < 2; col++ {
					ui.Box(c).Absolute().Left(pad + float32(col)*(sq+gap)).Top(pad + float32(row)*(sq+gap)).
						Width(sq).Height(sq).Radius(1.3).Background(Col(rgb))
				}
			}
		})
		return &e
	}
	if name == "island" {
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true)
		e.Children(func() {
			ui.Box(c).Absolute().Left(1).Top(size/2-4).Width(size-2).Height(8).Radius(4).
				Border(1.4, Col(rgb))
			ui.Box(c).Absolute().Left(size/2 - 1.5).Top(size/2 - 1.5).Width(3).Height(3).Radius(1.5).Background(Col(rgb))
		})
		return &e
	}
	if name == "plus" {
		// 精确像素级居中矢量十字（避免字符 '+' 因字体基线而偏高偏低）
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			arm := min(r.W, r.H) * 0.34
			var path ui.Path
			path.MoveTo(cx-arm, cy)
			path.LineTo(cx+arm, cy)
			path.MoveTo(cx, cy-arm)
			path.LineTo(cx, cy+arm)
			pc.StrokePath(&path, max(1.4, min(r.W, r.H)*0.11), Col(rgb))
		})
		return &e
	}
	if name == "mail" {
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			bw, bh := r.W*0.78, r.H*0.58
			bx, by := cx-bw/2, cy-bh/2
			pc.Stroke(ui.Rect{X: bx, Y: by, W: bw, H: bh}, Col(rgb), 3, 1.45)
			var flap ui.Path
			flap.MoveTo(bx+1.2, by+1.6)
			flap.LineTo(cx, cy+bh*0.12)
			flap.LineTo(bx+bw-1.2, by+1.6)
			pc.StrokePath(&flap, 1.4, Col(rgb))
		})
		return &e
	}
	if name == "water" {
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			u := min(r.W, r.H)
			var drop ui.Path
			drop.MoveTo(cx, cy-u*0.37)
			drop.CubeTo(cx+u*0.18, cy-u*0.12, cx+u*0.30, cy+u*0.04, cx+u*0.30, cy+u*0.14)
			drop.CubeTo(cx+u*0.30, cy+u*0.29, cx+u*0.17, cy+u*0.38, cx, cy+u*0.38)
			drop.CubeTo(cx-u*0.17, cy+u*0.38, cx-u*0.30, cy+u*0.29, cx-u*0.30, cy+u*0.14)
			drop.CubeTo(cx-u*0.30, cy+u*0.04, cx-u*0.18, cy-u*0.12, cx, cy-u*0.37)
			drop.Close()
			pc.StrokePath(&drop, 1.5, Col(rgb))
		})
		return &e
	}
	if name == "stand" {
		e := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			cx, cy := r.X+r.W/2, r.Y+r.H/2
			u := min(r.W, r.H)
			var head ui.Path
			head.Circle(cx, cy-u*0.26, u*0.095)
			pc.FillPath(&head, Col(rgb))
			var body ui.Path
			body.MoveTo(cx-u*0.22, cy-u*0.02)
			body.LineTo(cx, cy-u*0.12)
			body.LineTo(cx+u*0.22, cy-u*0.02)
			body.MoveTo(cx, cy-u*0.12)
			body.LineTo(cx, cy+u*0.14)
			body.LineTo(cx-u*0.15, cy+u*0.35)
			body.MoveTo(cx, cy+u*0.14)
			body.LineTo(cx+u*0.15, cy+u*0.35)
			pc.StrokePath(&body, 1.5, Col(rgb))
		})
		return &e
	}
	return Icon(c, name, x, y, size, rgb)
}

// Button60 按 §2.5 组件规格渲染控制中心按钮：
// kind 0 = 主按钮 (accent r=10 13/500), kind 1 = 次按钮 (bg.control r=10 text.primary),
// kind 2 = 文字按钮 (无底 accent 字), kind 3 = 软嵌槽按钮 (bg.inset),
// kind 4 = 危险确认按钮 (semantic critical red).
const button60KindDanger = 4

func Button60(c *ui.Context, t *tokens60, label string, x, y, w, h float32, text, iconName string, kind int, enabled bool, onClick func()) *ui.Element {
	text = i18n.Tr(text)
	label = i18n.Tr(label)
	ts := textScale(c)
	fontSize := float32(13) * ts
	if ts > 1.01 {
		h = max(h, LineHeight(fontSize)+10)
	}
	hc := c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99
	var bg ui.Color = ui.Transparent
	var borderCol ui.Color
	hasBorder := false
	ink := t.blue
	weight := 500
	radius := h / 2
	switch kind {
	case 0:
		bg = Col(t.blue)
		ink = t.onBlue
		weight = 600
	case 1:
		ink = t.text
		if hc {
			bg = Col(t.control)
			borderCol = Col(t.border)
			hasBorder = true
		} else if t.dark {
			bg = Col(t.inset)
			borderCol = AlphaCol(0xFFFFFF, 0.12)
			hasBorder = true
		} else {
			bg = Col(t.surface)
			borderCol = AlphaCol(0x000000, 0.08)
			hasBorder = true
		}
	case 2:
		ink = t.blue
	case 3:
		ink = t.text
		if hc {
			bg = Col(t.inset)
		} else if t.dark {
			bg = Col(t.inset)
		} else {
			bg = Col(0xE8EAEE)
		}
	case button60KindDanger:
		bg = Col(t.red)
		ink = 0xFFFFFF
		weight = 600
		if hc {
			borderCol = Col(t.border)
			hasBorder = true
		}
	}
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(radius).
		Justify(ui.Center).AlignItems(ui.Center).Gap(5).
		Label(text).Cursor(ui.CursorPointer)
	couiPressMotion(c, t.reducedMotion, &btn, enabled, true, w*h)
	if !enabled {
		btn.Disabled(true).DimDisabled(false).Cursor(ui.CursorDefault)
		ink = t.muted
		hasBorder = false
		if kind == 2 {
			bg = ui.Transparent
		} else {
			bg = Col(t.inset)
		}
	}
	btn.Background(bg)
	if hasBorder {
		btn.Border(1, borderCol)
	}
	if enabled && btn.Hovered() {
		switch kind {
		case 0:
			btn.Background(Col(mix(t.blue, 0x000000, .12)))
		case 1:
			if t.dark {
				btn.Background(Col(mix(t.inset, 0xFFFFFF, .08)))
			} else {
				btn.Background(Col(0xF5F6F8))
			}
		case 2:
			btn.Background(AlphaCol(t.blue, 0.08))
		case 3:
			btn.Background(Col(mix(t.inset, t.text, .07)))
		case button60KindDanger:
			btn.Background(Col(mix(t.red, 0x000000, .14)))
		}
	}
	if enabled && onClick != nil && btn.Clicked() {
		onClick()
	}
	btn.Children(func() {
		labelInk := ink
		if iconName != "" {
			iconSize := float32(15)
			if h >= 32 && iconName != "plus" && iconName != "add" {
				iconSize = 16
			}
			iconSize *= 1 + (ts-1)*0.4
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
		line := ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(fontSize).FixedLineHeight(LineHeight(fontSize)).
			TextColor(Col(labelInk)).FontWeight(weight)
		if ts <= 1.01 {
			line.SingleLine()
		}
	})
	return &btn
}

// buttonWidth60 measures a Button60 pill width so English and CJK labels never
// clip under 100%/150%/200% DPI or narrow viewports.
func buttonWidth60(c *ui.Context, text string, minW, maxW float32) float32 {
	ts := textScale(c)
	measured := textWidth60(text, 13*ts)*1.12 + 32*ts
	w := max(minW, measured)
	if maxW > 0 && w > maxW {
		w = maxW
	}
	return w
}

type input60Options struct {
	placeholder string
	label       string
	password    bool
	maxLength   int
}

// input60 renders a themed single-line TextInput with chained c.Key, dark and
// high-contrast surface/border/focus tokens, accessibility label, and optional
// password masking.
func input60(c *ui.Context, t *tokens60, id string, value *string, x, y, w, h float32, opts input60Options) ui.Element {
	ts := textScale(c)
	fontSize := float32(14) * ts
	h = max(h, LineHeight(fontSize)+14)
	placeholder := i18n.Tr(opts.placeholder)
	a11yLabel := i18n.Tr(opts.label)
	if a11yLabel == "" {
		a11yLabel = placeholder
	}
	if a11yLabel == "" {
		a11yLabel = id
	}
	inCtx := c
	if id != "" {
		inCtx = c.Key(id)
	}
	input := ui.TextInput(inCtx, value).Absolute().Left(x).Top(y).Width(w).Height(h).
		FontSize(fontSize).TextColor(Col(t.text)).
		Radius(min(h/2, 12)).Background(Col(t.inset)).Padding(0, 14, 0, 14).
		Label(a11yLabel)
	if placeholder != "" {
		input.Placeholder(placeholder)
	}
	if opts.maxLength > 0 {
		input.MaxLength(opts.maxLength)
	}
	if opts.password {
		input.Password()
	}
	hc := c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99
	if hc || t.dark {
		input.Border(1, Col(t.border))
	} else {
		input.Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
	}
	if input.Focused() {
		input.Border(1.5, Col(t.blue))
	}
	return input
}

type cardButton60 struct {
	key, text string
	kind      int
	enabled   bool
	minW      float32
	onClick   func()
}

// actionCard60 renders a responsive settings action card with a title/detail
// header and 1+ measured buttons. Buttons stay inline on wide viewports and
// automatically wrap below the header copy on narrow viewports or high DPI.
func actionCard60(c *ui.Context, t *tokens60, x, y, w float32, title, detail string, buttons ...cardButton60) float32 {
	ts := textScale(c)
	const padX float32 = 16
	const gap float32 = 10
	innerW := max(float32(120), w-padX*2)
	btnH := max(float32(34), LineHeight(13*ts)+12)
	widths := make([]float32, len(buttons))
	totalBtnW := float32(0)
	for i, b := range buttons {
		minW := b.minW
		if minW <= 0 {
			minW = 84
		}
		widths[i] = buttonWidth60(c, b.text, minW, innerW)
		totalBtnW += widths[i]
		if i > 0 {
			totalBtnW += gap
		}
	}
	titleH := LineHeight(clampSize60(14) * ts)
	detailH := LineHeight(clampSize60(12) * ts)
	headerMinInline := float32(170)
	inline := len(buttons) > 0 && ts <= 1.15 && innerW-totalBtnW-16 >= headerMinInline

	if inline {
		textW := innerW - totalBtnW - 16
		cardH := max(float32(72), 13+titleH+6+detailH+13)
		card60(c, t, x, y, w, cardH, themes.RadiusCard60)
		label60(c, title, x+padX, y+13, 14, t.text, 500, textW)
		if detail != "" {
			label60(c, detail, x+padX, y+13+titleH+6, 12, t.secondary, 400, textW)
		}
		bx := x + w - padX - totalBtnW
		by := y + (cardH-btnH)/2
		for i, b := range buttons {
			btnCtx := c
			if b.key != "" {
				btnCtx = c.Key(b.key)
			}
			Button60(btnCtx, t, b.key, bx, by, widths[i], btnH, b.text, "", b.kind, b.enabled, b.onClick).
				Label(i18n.Tr(b.text))
			bx += widths[i] + gap
		}
		return y + cardH + 14
	}

	// Wrapped layout: full-width header copy, then buttons flowing across rows.
	titleLines := max(float32(1), float32(math.Ceil(float64(textWidth60(title, clampSize60(14)*ts)/max(innerW, 1)))))
	detailLines := float32(0)
	if detail != "" {
		detailLines = max(float32(1), float32(math.Ceil(float64(textWidth60(detail, clampSize60(12)*ts)/max(innerW, 1)))))
	}
	copyBottom := float32(14) + titleLines*titleH + 6
	if detailLines > 0 {
		copyBottom += detailLines*detailH + 10
	}
	type btnPos struct{ x, y, w float32 }
	positions := make([]btnPos, len(buttons))
	curX, curY := x+padX, y+copyBottom
	for i := range buttons {
		bw := widths[i]
		if curX > x+padX && curX+bw > x+w-padX {
			curX = x + padX
			curY += btnH + 8
		}
		positions[i] = btnPos{x: curX, y: curY, w: bw}
		curX += bw + gap
	}
	cardH := (curY - y) + btnH + 14
	if len(buttons) == 0 {
		cardH = copyBottom + 6
	}
	card60(c, t, x, y, w, cardH, themes.RadiusCard60)
	label60(c, title, x+padX, y+14, 14, t.text, 500, innerW)
	if detail != "" {
		label60(c, detail, x+padX, y+14+titleLines*titleH+6, 12, t.secondary, 400, innerW)
	}
	for i, b := range buttons {
		pos := positions[i]
		btnCtx := c
		if b.key != "" {
			btnCtx = c.Key(b.key)
		}
		Button60(btnCtx, t, b.key, pos.x, pos.y, pos.w, btnH, b.text, "", b.kind, b.enabled, b.onClick).
			Label(i18n.Tr(b.text))
	}
	return y + cardH + 14
}

// iconButton60 renders an icon-only ColorOS 17 pill control with CouiPressMotion.
func iconButton60(c *ui.Context, t *tokens60, label string, x, y, w, h float32, iconName string, filled, enabled bool, onClick func()) *ui.Element {
	var bg ui.Color = ui.Transparent
	ink := t.secondary
	if filled && enabled {
		bg = Col(t.blue)
		ink = t.onBlue
	} else if !enabled {
		bg = Col(t.inset)
		ink = t.muted
	}
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(min(w, h) / 2).
		Justify(ui.Center).AlignItems(ui.Center).Background(bg).Label(label).Cursor(ui.CursorPointer)
	couiPressMotion(c, t.reducedMotion, &btn, enabled, true, w*h)
	if !enabled {
		btn.Disabled(true).DimDisabled(false)
	} else if btn.Hovered() {
		if filled {
			btn.Background(Col(mix(t.blue, 0x000000, .12)))
		} else {
			btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
			ink = t.text
		}
	}
	if enabled && onClick != nil && btn.Clicked() {
		onClick()
	}
	btn.Children(func() {
		if svg := Symbol(iconName); svg != nil {
			ui.Icon(c, svg).FontSize(18).TextColor(Col(ink))
		}
	})
	return &btn
}

// slider60Visual paints the ColorOS 17 COUISeekBar: 18px thick rounded capsule
// track with spring-smoothed brand accent fill and press micro-expansion.
func slider60Visual(c *ui.Context, t *tokens60, w, h float32, frac float64, enabled bool) {
	slider60VisualMotion(c, t, ui.Element{}, "", w, h, frac, enabled, false, false)
}

func slider60VisualMotion(c *ui.Context, t *tokens60, host ui.Element, key string, w, h float32, frac float64, enabled, dragging, hovered bool) {
	f := float32(clamp01(frac))
	thumbScale := float32(1)
	if key != "" {
		f, thumbScale = couiSeekBarSample(c, host, key, frac, dragging, hovered, t.reducedMotion)
	}
	trackH := min(h, float32(18)*(1+(thumbScale-1)*0.65))
	if trackH < 14 {
		trackH = min(h, 14)
	}
	trackR := trackH / 2
	trackY := (h - trackH) / 2
	trackCol := Col(t.inset)
	fillCol := Col(t.blue)
	if !enabled {
		trackCol = AlphaCol(t.inset, 0.5)
		fillCol = AlphaCol(t.blue, 0.45)
	}
	ui.Box(c).Absolute().Left(0).Top(trackY).Width(w).Height(trackH).Radius(trackR).Background(trackCol).IgnoreInput(true)
	fillW := float32(0)
	if f > 0.001 {
		fillW = max(trackH, w*f)
		if fillW > w {
			fillW = w
		}
		ui.Box(c).Absolute().Left(0).Top(trackY).Width(fillW).Height(trackH).Radius(trackR).Background(fillCol).IgnoreInput(true)
		// Subtle pure-white capsule end indicator dot inside the thick track.
		dotSz := max(float32(6), trackH-10)
		dotX := max(float32(4), fillW-dotSz-4)
		ui.Box(c).Absolute().Left(dotX).Top(trackY + (trackH-dotSz)/2).Width(dotSz).Height(dotSz).Radius(dotSz / 2).
			Background(AlphaCol(0xFFFFFF, 0.92)).IgnoreInput(true)
	}
}

func toggle60(c *ui.Context, t *tokens60, label string, x, y float32, on bool, onClick func()) *ui.Element {
	return toggle60Enabled(c, t, label, x, y, on, true, onClick)
}

// toggle60Enabled renders the ColorOS 17 CouiSwitch: 44x24px capsule track with
// brand accent on-fill, neutral off-track, and pure white circular thumb that
// stretches elastically up to 1.3x mid-travel via CouiSwitchMotion.
func toggle60Enabled(c *ui.Context, t *tokens60, label string, x, y float32, on, enabled bool, onClick func()) *ui.Element {
	const (
		switchW float32 = 44
		switchH float32 = 24
		knobD   float32 = 20
		pad     float32 = 2
	)
	btn := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(switchW).Height(switchH).Radius(switchH / 2).
		Role(ui.RoleSwitch).Checked(on).Label(label)
	var track ui.Color
	if enabled {
		btn.Cursor(ui.CursorPointer)
		if on {
			track = Col(t.blue)
		} else {
			track = Col(t.switchOff)
		}
	} else {
		btn.Disabled(true).DimDisabled(false).Cursor(ui.CursorDefault)
		if on {
			track = AlphaCol(t.muted, .42)
		} else {
			track = AlphaCol(t.muted, .26)
		}
	}
	btn.Background(track)
	if enabled && btn.Clicked() && onClick != nil {
		onClick()
	}
	btn.Children(func() {
		progress, widthScale := couiSwitchSample(c, btn, "coui-switch", on, t.reducedMotion)
		thumbW := min(switchW-2*pad, knobD*widthScale)
		maxTravel := switchW - 2*pad - thumbW
		knobX := pad + clamp01F(progress)*maxTravel
		knobBg := Col(t.onBlue)
		if !enabled {
			knobBg = AlphaCol(t.onBlue, .72)
		}
		ui.Box(c).Absolute().Left(knobX).Top(pad).Width(thumbW).Height(knobD).Radius(knobD / 2).
			Background(knobBg).IgnoreInput(true)
	})
	return &btn
}

func switchRow60(c *ui.Context, t *tokens60, label string, x, y, w float32, on bool, onClick func()) {
	label60(c, label, x, y+2, 13, t.text, 400, w-60)
	toggle60(c, t, label, x+w-44, y, on, onClick)
}

func segmented60(c *ui.Context, t *tokens60, labels []string, x, y, w, h float32, selected int, onSelect func(int)) {
	if len(labels) == 0 {
		return
	}
	ts := textScale(c)
	if ts > 1.01 {
		h = max(h, LineHeight(13*ts)+10)
	}
	hc := c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99
	trackBg := Col(0xE5E7EB)
	thumbBg := Col(0xFFFFFF)
	if hc {
		trackBg = Col(t.control)
		thumbBg = Col(t.controlSelected)
	} else if t.dark {
		trackBg = Col(t.surface)
		thumbBg = Col(0x2C2C2E)
	}
	group := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(h / 2).
		Background(trackBg).Role(ui.RoleRadioGroup)
	if !hc && t.dark {
		group.Border(1, AlphaCol(0xFFFFFF, 0.10))
	}
	segW := (w - 4) / float32(len(labels))
	thumbR := (h - 4) / 2
	group.Children(func() {
		if selected >= 0 && selected < len(labels) {
			position := appSpringValue(c, group, "selected-segment", float32(selected), motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
			ui.Box(c).Absolute().Left(2 + position*segW).Top(2).Width(segW).Height(h - 4).
				Radius(thumbR).Background(thumbBg).IgnoreInput(true)
		}
		for i, label := range labels {
			left := 2 + float32(i)*segW
			btn := ui.ButtonBase(c).Absolute().Left(left).Top(2).Width(segW).Height(h - 4).
				Radius(thumbR).Role(ui.RoleRadio).Checked(i == selected).Label(label).Cursor(ui.CursorPointer)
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
	})
}

func chip60(c *ui.Context, t *tokens60, text string, x, y, w, h float32, color uint32, fill bool) {
	ts := textScale(c)
	minH := float32(22)
	if ts > 1.01 {
		minH = max(minH, LineHeight(12*ts)+6)
	}
	if h < minH {
		h = minH
	}
	bg := AlphaCol(color, t.spec.SemTagBgAlpha())
	ink := color
	if fill {
		bg = Col(color)
		ink = 0xFFFFFF
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(h / 2).Background(bg).IgnoreInput(true)
	centered60(c, text, x, y, w, h, 12, ink, 500).IgnoreInput(true)
}

func rule60(c *ui.Context, t *tokens60, x, y, w float32) {
	col := AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)
	if !c.Preferences().HighContrast && t.spec.Divider.Alpha < 0.99 {
		if t.dark {
			col = AlphaCol(0xFFFFFF, 0.10)
		} else {
			col = AlphaCol(0x000000, 0.06)
		}
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(1).Background(col).IgnoreInput(true)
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
