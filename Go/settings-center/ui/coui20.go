package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strings"

	"dotisle/settings/themes"
	"dotisle/settings/ui/core"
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
	return core.ShouldFoldSidebar(a.shellW60, a.sidebarFolded20)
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
	mica := core.ResolveMicaSurface(a.backdropMica, t.dark, t.highContrast)
	sidebarBg := Col(t.sidebar)
	if mica.UseMicaBackdrop {
		sidebarBg = AlphaCol(t.sidebar, float64(mica.SidebarAlpha))
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(sideW), s.Height(h), s.Background(sidebarBg)).DragWindow()
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

	ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(12), s.Width(28), s.Height(28), s.Radius(themes.RadiusInset60), s.Background(Col(t.text))).IgnoreInput(true).Children(func() {
		icon60("island", 4, 4, 20, t.sidebar)
	})
	if !folded {
		heading60(tr(i18n.KeyUiCoui20A33fee67), 52, 16, 15, t.text, 80).IgnoreInput(true)
	}

	main := []navItem60{
		{PageOverview60, tr(i18n.KeyUiCoui205060421d), "overview"},
		{PageIsland60, tr(i18n.KeyUiCoui2049dca265), "island"},
	}
	if a.hubModuleEnabled("focus") {
		main = append(main, navItem60{PageFocus60, tr(i18n.KeyUiCoui20Ffd7dc92), "timer"})
	}
	extra := []navItem60{}
	if a.hubModuleEnabled("widgets") {
		extra = append(extra, navItem60{PageWidgets, tr(i18n.KeyUiCoui204c54093a), "layers"})
	}
	if a.hubModuleEnabled("quota") {
		extra = append(extra, navItem60{PageQuota60, tr(i18n.KeyWidgetQuotaTitle), "gauge"})
	}
	if a.hubModuleEnabled("shelf") {
		extra = append(extra, navItem60{PageShelf60, tr(i18n.KeyUiCoui20135ec1b7), "widgets"})
	}
	if a.hubModuleEnabled("mail") {
		extra = append(extra, navItem60{PageMail60, tr(i18n.KeyUiCoui20Dfb8560a), "mail"})
	}
	if a.hubModuleEnabled("calendar") {
		extra = append(extra, navItem60{PageCalendar60, tr(i18n.KeyUiCoui20Eb6bbd5e), "calendar"})
	}
	if a.hubModuleEnabled("hydration") || a.hubModuleEnabled("sedentary") {
		extra = append(extra, navItem60{PageHydration60, tr(i18n.KeyUiCoui207d5bbbe0), "water"})
	}
	if a.hubModuleEnabled("notifications") {
		extra = append(extra, navItem60{PageNotifications, tr(i18n.KeyUiCoui20335af438), "volume_up"})
	}
	if a.hubModuleEnabled("plugins") {
		extra = append(extra, navItem60{PagePlugins, tr(i18n.KeyUiCoui20D274e0cc), "puzzle"})
	}
	extra = append(extra, navItem60{PageModules60, tr(i18n.KeyUiCoui2087e5a91c), "widgets"})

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
	scrollContainer60("side20-nav-scroll", 0, navTop, sideW-1, navAvailH, &a.sidebarNavScroll).Children(func() {
		ui.Box().Style(s.Width(sideW-1), s.Height(max(navAvailH, totalNavH))).Children(func() {
			y := float32(2)
			y = a.couiSideNavItems20(t, main, y, sideW)
			if folded {
				rule60(t, 16, y+8, sideW-32)
				y += 18
			} else {
				label60(tr(i18n.KeyUiCoui2017d13aa4), 18, y+12, 12, t.muted, 500, 100).IgnoreInput(true)
				y += 34
			}
			a.couiSideNavItems20(t, extra, y, sideW)
		})
	})

	a.sidebarSponsorCard60(t, sponsorTop, sideW, folded)
	a.couiSideNavItems20(t, []navItem60{{PageSettings, tr(i18n.KeyUiCoui20918a0a7c), "settings"}}, h-footH-46, sideW)
	rule60(t, 0, h-footH, sideW-1)
	a.sidebarFoot60(t, h-footH, sideW, folded)
}

// sidebarSponsorCard60 在左侧导航栏「通用设置」正上方展示精致的赞助支持卡片，点击唤起原生双码赞助弹窗。
func (a *App) sidebarSponsorCard60(t *tokens60, y, sideW float32, folded bool) {
	if folded {
		btn := ui.ButtonBase().Key("side20-sponsor").Style(
			s.Position(s.Absolute), s.Left(8), s.Top(y+4), s.Width(sideW-17), s.Height(36),
			s.Radius(themes.RadiusControl60), s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer),
			s.Background(AlphaCol(0xF59E0B, 0.14)), s.Hover(s.Background(AlphaCol(0xF59E0B, 0.24))),
			s.Pressed(s.Scale(0.95)), ui.Animate(&ui.Transition{Animation: ui.Snappy}),
		).Label(tr(i18n.KeyUiCoui2057d0ceb6)).Tooltip(tr(i18n.KeyUiCoui20F637637f))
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
	).Label(tr(i18n.KeyUiCoui2057d0ceb6)).Tooltip(tr(i18n.KeyUiCoui20059a7a24))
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
		label60(tr(i18n.KeyUiCoui2057d0ceb6), 56, 13, 13, t.text, 600, cardW-66).IgnoreInput(true)
		label60(tr(i18n.KeyUiCoui20Ec467c22), 56, 34, 11.5, t.secondary, 400, cardW-66).IgnoreInput(true)
	})
}

// sidebarFoot60 shows the live connection state and the theme switch.
func (a *App) sidebarFoot60(t *tokens60, y, sideW float32, folded bool) {
	dot, text := t.green, tr(i18n.KeyUiCoui205cf2e4a6)
	if !a.Connected {
		dot, text = t.orange, tr(i18n.KeyUiCoui205496f3e8)
	}
	w := sideW - 60
	if folded {
		w = 40
	}
	status := ui.ButtonBase().Key("side20-status").Style(
		s.Position(s.Absolute), s.Left(8), s.Top(y+8), s.Width(w), s.Height(40), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(hoverFill60(t))), ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	).Label(tr(i18n.KeyUiCoui2076ac5fda)).Tooltip(text + tr(i18n.KeyUiCoui2039fc0d2f))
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
			label60(tr(i18n.KeyUiCoui20393e769d)+version, 26, 20, 12, t.muted, 400, w-30).IgnoreInput(true)
		}
	})

	themeX, themeY := sideW-46, y+11
	if folded {
		themeX, themeY = 11, y+50
	}
	shellIconButton60(t, "side20-theme-toggle", tr(i18n.KeyUiCoui209fea52fb), darkModeIcon(a.Palette.Dark), themeX, themeY, 34, func() {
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
	ui.Box().Style(s.Position(s.Absolute), s.Left(sideW), s.Top(0), s.Width(w-sideW), s.Height(couiDesktopTopH)).DragWindow()
	rule60(t, sideW, couiDesktopTopH-1, w-sideW)

	x := sideW + 20
	if w >= sidebarFoldW60 {
		shellIconButton60(t, "side20-brand-toggle", tr(i18n.KeyUiCoui20198c1e30), "panel_left", sideW+12, 10, 32, func() {
			a.sidebarFolded20 = !a.sidebarFolded20
			a.requestRebuild()
		})
		x = sideW + 54
	}
	searching := strings.TrimSpace(a.topSearchQuery20) != ""

	caption60(t, w-74, 12, "minimize", false, func() {
		if a.Win != nil {
			a.Win.Minimize()
		}
	})
	caption60(t, w-40, 12, "close", true, func() {
		if a.Win != nil {
			a.Win.Hide()
		}
	})

	const barY, barH float32 = 10, 32
	searchW := float32(200)
	if w < sidebarFoldW60 {
		searchW = 148
	}
	searchX := w - 88 - searchW
	actionsRight := searchX - 10
	a.headerSearch60(t, searchX, barY, searchW, barH, searching)

	if searching {
		heading60(tr(i18n.KeyUiCoui20A38e3cbf), x, 16, 15, t.text, 110)
		label60(tr(i18n.KeyUiCoui20139aecfb), x+74, 18, 12, t.muted, 400, max(100, actionsRight-x-150))
		Button60(t, tr(i18n.KeyUiCoui20175940f7), actionsRight-60, barY, 60, barH, tr(i18n.KeyUiBackupPanel4d0b4688), "", ButtonKindSecondary, true, func() {
			a.topSearchQuery20 = ""
		})
		return
	}
	title, subtitle := a.title60(a.Page)
	heading60(title, x, 16, 15, t.text, 160)
	tw := textWidth60(title, 15)
	if room := actionsRight - (x + tw + 14) - 240; room > 88 {
		label60(subtitle, x+tw+10, 18, 12, t.muted, 400, room)
	}
	a.couiPageActions20(t, a.Page, actionsRight, barY)
}

func (a *App) headerSearch60(t *tokens60, x, y, w, h float32, searching bool) {
	box := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(themes.RadiusControl60), s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t))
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
			Placeholder(tr(i18n.KeyUiCoui20F03591f2)).Style(s.Position(s.Absolute), s.Left(32), s.Top(6), s.Width(inputW), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label(tr(i18n.KeyUiCoui20Fcca71c2))
		if searching {
			clr := ui.ButtonBase().Key("side-search-clear").Style(s.Position(s.Absolute), s.Left(w-26), s.Top(5), s.Width(20), s.Height(20), s.Radius(themes.RadiusTag60),
				s.Justify(s.Center), s.Align(s.Center), s.Cursor(s.CursorPointer), s.Hover(s.Background(hoverFill60(t)))).Label(tr(i18n.KeyUiCoui20318ea18e))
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
		{tr(i18n.KeyUiCoui201ae99f46), tr(i18n.KeyUiCoui2007687ef4), tr(i18n.KeyUiCoui200c022726), tr(i18n.KeyUiCoui20B6edf34d), func() {
			a.topSearchQuery20 = ""
			a.startGestureTutorial()
			a.Refresh()
		}},
		{tr(i18n.KeyUiCoui205060421d), tr(i18n.KeyUiCoui20758700b5), tr(i18n.KeyUiCoui200d525d15), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.navigate(PageOverview60)
		}},
		{tr(i18n.KeyUiCoui2087e5a91c), tr(i18n.KeyUiCoui2088137038), tr(i18n.KeyUiCoui20Bc179305), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.navigate(PageModules60)
		}},
		{tr(i18n.KeyUiCoui20918a0a7c), tr(i18n.KeyUiCoui2006afbdb3), tr(i18n.KeyWidgetMenuSysSettings), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.openSettings(TabRoot)
		}},
		{tr(i18n.KeyUiCoui2049dca265), tr(i18n.KeyUiCoui208c6c7892), tr(i18n.KeyUiCoui20A291a51e), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.navigate(PageIsland60)
		}},
		{tr(i18n.KeyUiCoui20Ffd7dc92), tr(i18n.KeyUiCoui206715a02d), tr(i18n.KeyUiCoui2031757ba7), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.navigate(PageFocus60)
		}},
		{tr(i18n.KeyUiCoui20F736fe5d), tr(i18n.KeyUiCoui203b3daaed), tr(i18n.KeyUiCoui201e6dbd48), tr(i18n.KeyCommonActionSettings), func() {
			a.topSearchQuery20 = ""
			a.openSettings(2)
		}},
		{tr(i18n.KeyUiCoui2074ff7881), tr(i18n.KeyUiCoui20Dca87ec6), tr(i18n.KeyUiCoui203f35cdbf), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(130)
		}},
		{tr(i18n.KeyUiCoui20B7564dab), tr(i18n.KeyUiCoui2089005712), tr(i18n.KeyUiCoui200575b440), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(129)
		}},
		{tr(i18n.KeyUiCoui20A0e8d425), tr(i18n.KeyUiCoui2010781209), tr(i18n.KeyUiCoui20862e60f7), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.openUnifiedIslandSetting(135)
		}},
		{tr(i18n.KeyUiCoui20Ffc5af16), tr(i18n.KeyUiCoui206ec97a4b), tr(i18n.KeyUiCoui203ff9e91d), tr(i18n.KeyCommonActionSettings), func() {
			a.topSearchQuery20 = ""
			a.openSettings(tabExtensions)
		}},
		{tr(i18n.KeyUiBackupPanel2052e443), tr(i18n.KeyUiCoui207c1b685e), tr(i18n.KeyUiCoui20677a0484), tr(i18n.KeyCommonActionSettings), func() {
			a.topSearchQuery20 = ""
			a.openBackupSettings60()
		}},
		{tr(i18n.KeyUiCoui20F0f598fd), tr(i18n.KeyUiCoui201e2d339d), tr(i18n.KeyUiCoui201d073459), tr(i18n.KeyUiCoui2017d13aa4), func() {
			a.topSearchQuery20 = ""
			a.navigate(PageShelf60)
		}},
	}
	if a.extensionEnabled(PageWidgets) {
		entries = append(entries, quickEntry{tr(i18n.KeyUiCoui204c54093a), tr(i18n.KeyUiCoui2025453b1d), tr(i18n.KeyUiCoui207786c858), tr(i18n.KeyUiCoui2006dfb846), func() {
			a.topSearchQuery20 = ""
			a.navigate(PageWidgets)
		}})
	}
	for _, ext := range extensions60 {
		if ext.page == PageWidgets || !a.extensionEnabled(ext.page) {
			continue
		}
		ext := ext
		entries = append(entries, quickEntry{ext.name, ext.detail, ext.name + " " + ext.detail + tr(i18n.KeyUiCoui2004abb290), tr(i18n.KeyUiCoui2017d13aa4), func() {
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
			badge:  tr(i18n.KeyCommonActionSettings),
			action: func() {
				a.topSearchQuery20 = ""
				a.openSettingsSearchMatch(tTab)
				if a.Shell60 && tTab == 4 {
					a.revealGeneralSearch60(q)
				}
			},
		})
	}

	cursor := couiCategory60(t, fmt.Sprintf(tr(i18n.KeyUiCoui20D12e9b94), len(results)), x, y, w)
	if len(results) == 0 {
		card60(t, x, cursor, w, 124, themes.RadiusCard60)
		centered60(tr(i18n.KeyUiCoui208f012873)+q+tr(i18n.KeyUiCoui209d5f58f6), x, cursor+26, w, 24, 15, t.text, 500)
		centered60(tr(i18n.KeyUiCoui2035fcc821), x, cursor+58, w, 22, 13, t.secondary, 400)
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
		Button60(t, tr(i18n.KeyUiCoui20F7d900fb), right-buttonW, y, buttonW, 32, tr(i18n.KeyUiCoui20F7d900fb), "", 1, true, func() {
			a.layoutEdit60 = true
			a.layoutDraft60 = a.visibleCards60()
			a.requestRebuild()
		})
	case PageShelf60:
		cfgLabel := tr(i18n.KeyUiCoui20Caa22e6b)
		if a.shelfConfigOpen60 {
			cfgLabel = tr(i18n.KeyUiCoui202426c34e)
		}
		Button60(t, tr(i18n.KeyUiCoui20B05f0b00), right-86, y, 86, 32, cfgLabel, "sliders", 1, true, func() {
			a.shelfConfigOpen60 = !a.shelfConfigOpen60
			a.requestRebuild()
		})
	case PageIsland60:
		Button60(t, tr(i18n.KeyUiCoui20F856d672), right-180, y, 90, 32, tr(i18n.KeyUiCoui20F856d672), "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		Button60(t, tr(i18n.KeyUiCoui20A191935b), right-82, y, 82, 32, tr(i18n.KeyUiCoui20A191935b), "", 1, true, func() {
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
			a.pushToast(tr(i18n.KeyUiCoui2087e77ba0))
		})
	case PageModules60:
		Button60(t, tr(i18n.KeyUiCoui20F856d672), right-92, y, 92, 32, tr(i18n.KeyUiCoui20F856d672), "play_arrow", 1, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
	case PageSettings:
		Button60(t, tr(i18n.KeyUiCoui207346c035), right-72, y, 72, 32, tr(i18n.KeyUiCoui2011d02415), "", 1, true, a.closeSettings).Label(tr(i18n.KeyUiCoui207346c035))
	case PageFocus60, PageFocus, PageTodos:
		weekLabel := tr(i18n.KeyUiCoui20Fa21904f)
		if a.focusView60 == 1 {
			weekLabel = tr(i18n.KeyUiCoui207a7eee17)
		}
		Button60(t, tr(i18n.KeyUiCoui209fefd3eb), right-192, y, 88, 32, weekLabel, "", 1, true, func() {
			if a.focusView60 == 1 {
				a.focusView60 = 0
				a.todoFilter60 = 0
			} else {
				a.focusView60 = 1
			}
			a.requestRebuild()
		})
		Button60(t, tr(i18n.KeyWidgetMenuNewTodo), right-96, y, 96, 32, tr(i18n.KeyWidgetMenuNewTodo), "add", 0, true, func() {
			a.openTodoDialog("")
		})
	case PageQuota60:
		const addW = 92
		Button60(t, tr(i18n.KeyUiCoui201fb2e289), right-addW, y, addW, 32, tr(i18n.KeyUiCoui201fb2e289), "add", 0, true, func() {
			a.quotaSources.open = true
			a.Refresh()
		})
	case PageMail60:
		label := tr(i18n.KeyUiCoui2014ac719f)
		if len(a.mail.accounts) > 0 {
			label = tr(i18n.KeyUiCoui207e0e3d0b)
		}
		Button60(t, tr(i18n.KeyUiCoui2014ac719f), right-96, y, 96, 32, label, "plus", 0, true, func() {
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
