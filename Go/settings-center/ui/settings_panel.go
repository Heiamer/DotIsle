package ui

import (
	"dotisle/settings/i18n"
	"slices"
	"strconv"
	"strings"

	"dotisle/settings/themes"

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

const tabExtensions = 10

var settingsCategories = []settingCategory{
	{tr(i18n.KeyUiSettingsPanel18d698da), "settings", []settingSection{
		{4, tr(i18n.KeyUiPagesLeaves8ae6c466), tr(i18n.KeyUiSettingsPanel4abcda44), tr(i18n.KeyUiSettingsPanel9dc16ae4)},
	}},
	{tr(i18n.KeyUiPages9930a859), "palette", []settingSection{
		{0, tr(i18n.KeyUiSettingsPanel365267cd), tr(i18n.KeyUiSettingsPanel0b881cb2), tr(i18n.KeyUiSettingsPanel86aafdfd)},
	}},
	{tr(i18n.KeyUiCoui2049dca265), "island", []settingSection{
		{128, tr(i18n.KeyUiIslandGroups60224cbc03), tr(i18n.KeyUiSettingsPanel87d22f60), tr(i18n.KeyUiSettingsPanelB8acf63e)},
		{129, tr(i18n.KeyUiIslandGroups60Ca266d9c), tr(i18n.KeyUiSettingsPanel5079d65c), tr(i18n.KeyUiSettingsPanelF55d8c50)},
		{130, tr(i18n.KeyUiSettingsPanel3f4f0d52), tr(i18n.KeyUiSettingsPanel07a178e5), tr(i18n.KeyUiSettingsPanelDb1bcc27)},
		{131, tr(i18n.KeyUiIslandGroups60869c8455), tr(i18n.KeyUiSettingsPanel246a08dd), tr(i18n.KeyUiSettingsPanel991150e4)},
		{135, tr(i18n.KeyUiIslandGroups60Fc92ff99), tr(i18n.KeyUiSettingsPanel16d6dd38), tr(i18n.KeyUiSettingsPanel535507f9)},
	}},
	{tr(i18n.KeyUiIsland60768d60e4), "music_note", []settingSection{
		{132, tr(i18n.KeyUiPages09b2a4a3), tr(i18n.KeyUiSettingsPanel913ffd68), tr(i18n.KeyUiSettingsPanelFa158b56)},
		{1, tr(i18n.KeyUiPages22506923), tr(i18n.KeyUiSettingsPanelA70e7015), tr(i18n.KeyUiSettingsPanelE321f91c)},
	}},
	{tr(i18n.KeyUiSettingsPanelE5a7fa0f), "bell", []settingSection{
		{2, tr(i18n.KeyUiPagesLeaves605a85c9), tr(i18n.KeyUiSettingsPanel19428de0), tr(i18n.KeyUiSettingsPanel2d2b0988)},
		{5, tr(i18n.KeyWidgetToggleDevConnect), tr(i18n.KeyUiSettingsPanelB573b94e), tr(i18n.KeyUiSettingsPanelC20bf8b0)},
		{6, tr(i18n.KeyUiPagesC47664e1), tr(i18n.KeyUiSettingsPanel55e07c15), tr(i18n.KeyUiSettingsPanelAea4efe0)},
		{7, tr(i18n.KeyUiPages61074587), tr(i18n.KeyUiSettingsPanel5fc7771b), tr(i18n.KeyUiSettingsPanelB7d1bb96)},
	}},
	{tr(i18n.KeyUiSettingsPanel7c7111dd), "timer", []settingSection{
		{8, tr(i18n.KeyUiPages1c07ebab), tr(i18n.KeyUiSettingsPanelE2d32085), tr(i18n.KeyUiSettingsPanel71692f64)},
	}},
	{tr(i18n.KeyUiSettingsPanel9c35e5d9), "puzzle", []settingSection{
		{tabExtensions, tr(i18n.KeyUiSettingsPanel9c35e5d9), tr(i18n.KeyUiSettingsPanel3ae65f55), tr(i18n.KeyUiSettingsPanelD37b434a)},
	}},
	{tr(i18n.KeyUiSettingsPanel4f61e988), "clipboard", []settingSection{
		{tabShelfClipboardInbox, tr(i18n.KeyUiSettingsPanelE59250b8), tr(i18n.KeyUiSettingsPanel72e7114b), tr(i18n.KeyUiSettingsPanel2599e777)},
	}},
	{tr(i18n.KeyUiPages0902e6b9), "info", []settingSection{
		{3, tr(i18n.KeyUiPages0902e6b9), tr(i18n.KeyUiSettingsPanel034300ef), tr(i18n.KeyUiSettingsPanelE72473b2)},
	}},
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
	if a.extensionEnabled(PageWidgets) && containsFold(tr(i18n.KeyUiSettingsPanelAebbe0b9), query) && !slices.Contains(matches, tabExtensions) {
		matches = append(matches, tabExtensions)
	}
	return matches
}

// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
type settingsPanelState struct {
	returnPage        int
	query             string
	navScroll, scroll ui.ScrollState
	bodyHeight        float32
	generalTarget     generalTarget60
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
	case 128, 129, 130, 131, TabLayoutEditor:
		return true
	default:
		return false
	}
}

func (a *App) openSettingsSearchMatch(tab uint8) {
	if a.Shell60 && isUnifiedIslandSettingTab(tab) {
		a.openUnifiedIslandSetting(tab)
		return
	}
	a.openSettings(tab)
}

func (a *App) closeSettings() {
	if a.Page == PageSettings {
		a.navigate(a.settingsPanel.returnPage)
	}
}

func (a *App) settingsPanelView(w, h float32) {
	if a.Page != PageSettings {
		return
	}
	p := a.Palette
	t := theme60(&p)
	if !p.DynamicColor || p.HighContrast {
		syncSchemeFromTokens60(&p.Scheme, &t)
	}
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	// 精密双栏设置页：左侧 200dp 分类侧栏 + 右侧精密卡片流
	const side float32 = 200
	ui.Overlay(func() {
		back := ui.Box().Key("settings-overlay").Style(s.Position(s.Absolute), s.Width(s.Fill), s.Height(s.Fill), s.Background(Col(t.canvas))).Modal().Role(ui.RoleDialog).
			Label(tr(i18n.KeyUiSettingsPanel2693cba3))
		back.OverlayShortcut(0, ui.KeyEscape, func() {
			a.closeSettings()
			a.requestRebuild()
		})
		back.Children(func() {
			// TODO(mygo 1.0): .Background(Col(t.sidebar)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(side), s.Height(h), s.Background(Col(t.sidebar))).IgnoreInput(true)
			// TODO(mygo 1.0): .Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(side-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)

			ui.Box().Style(s.Position(s.Absolute), s.Left(side), s.Top(0), s.Width(w-side), s.Height(couiDesktopTopH)).DragWindow()
			a.settingsSidebar20(&t, 0, 0, side, h, category)

			x := side + couiDesktopPadX
			bodyW := max(float32(360), w-x-couiDesktopPadX)
			top := couiDesktopTopH + 6
			heading60(group.name, x, 17, 20, t.text, 220)
			gw := textWidth60(group.name, 20)
			label60(section.detail, x+gw+14, 22, 12, t.secondary, 400, max(120, bodyW-gw-140)).Style(s.Overflow(s.Clip))
			if len(group.sections) > 1 {
				top = a.settingsSubcategories(&t, group.sections, section.tab, x, couiDesktopTopH+2, bodyW) + 12
			}
			bodyBottom := h - 16
			if section.tab == tabExtensions {
				bodyBottom = h - extensionFooterHeight
			}
			// TODO(mygo 1.0): .Width(bodyW + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.ScrollView().Key("settings-body-"+strconv.Itoa(int(section.tab))).Style(s.Position(s.Absolute), s.Left(x-3), s.Top(top), s.Width(bodyW+14), s.Height(max(0, bodyBottom-top))).Scrollbars(true).TrackScroll(ensureScroll(&state.scroll)).
				Label(tr(i18n.KeyUiSettingsPanel3e24c716)).Children(func() {
				// TODO(mygo 1.0): .Width(bodyW + 9) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Height(state.bodyHeight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Width(bodyW+9), s.Height(state.bodyHeight)).Children(func() {
					height := a.settingsBody(&p, section.tab, 3, 5, bodyW) + 16
					if state.bodyHeight != height {
						state.bodyHeight = height
						a.requestAnimFrame()
					}
				})
			})
			if section.tab == tabExtensions {
				a.extensionFooter(&t, x, bodyBottom, bodyW)
			}
			Button60(&t, tr(i18n.KeyUiCoui207346c035), w-158, 14, 76, 32, tr(i18n.KeyUiCoui2011d02415), "", 1, true, a.closeSettings).Label(tr(i18n.KeyUiCoui207346c035))
			caption60(&t, w-68, 16, "minimize", false, func() {
				if a.Win != nil {
					a.Win.Minimize()
				}
			})
			caption60(&t, w-42, 16, "close", true, func() {
				if a.Win != nil {
					a.Win.Hide()
				}
			})
		})
	})
}

func (a *App) settingsSidebar20(t *tokens60, ox, oy, w, h float32, active int) {
	state := &a.settingsPanel
	heading60(tr(i18n.KeyWidgetMenuSysSettings), ox+18, oy+16, 16, t.text, w-36)
	searchBox := ui.Box().Style(s.Position(s.Absolute), s.Left(ox+14), s.Top(oy+48), s.Width(w-28), s.Height(32), s.Radius(FieldRadius), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).IgnoreInput(true)
	if t.highContrast {
		searchBox.Style(s.BorderWidth(1), s.BorderColor(Col(t.border)))
	}
	icon60("search", ox+24, oy+56, 15, t.secondary).IgnoreInput(true)
	querySig := ui.NewSignal(state.query)
	ui.TextInputBase(querySig).
		Placeholder(tr(i18n.KeyUiSettingsPanel32318830)).
		OnChange(func() {
			v := querySig.Peek()
			if v != state.query {
				state.query = v
				state.navScroll = ui.ScrollState{}
				a.requestRebuild()
			}
		}).
		OnTextKey(func(k ui.TextKey) bool {
			if k.Mods != 0 || k.Key != ui.KeyEnter {
				return false
			}
			query := strings.TrimSpace(k.Text())
			if matches := a.searchSettings(query, nil); query != "" && len(matches) != 0 {
				a.openSettingsSearchMatch(matches[0])
				a.requestRebuild()
				return true
			}
			return false
		}).Style(s.Position(s.Absolute), s.Left(ox+47), s.Top(oy+57), s.Width(w-68), s.Height(19), s.FixedLineHeight(19), s.Font(textFamily60(tr(i18n.KeyUiSettingsPanel07f40562))), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label(tr(i18n.KeyUiSettingsPanel07f40562))

	query := strings.TrimSpace(state.query)
	top := oy + 96
	ui.ScrollView().Key("settings-navigation").Style(s.Position(s.Absolute), s.Left(ox+12), s.Top(top), s.Width(w-24), s.Height(max(60, oy+h-top-14))).
		Scrollbars(true).TrackScroll(ensureScroll(&state.navScroll)).Label(tr(i18n.KeyUiSettingsPanelF7bbde69)).Children(func() {
		if query == "" {
			visible := make([]int, 0, len(settingsCategories))
			for i, category := range settingsCategories {
				if a.Shell60 && category.name == tr(i18n.KeyUiCoui2049dca265) {
					continue
				}
				visible = append(visible, i)
			}
			ui.Box().Style(s.Width(w-24), s.Height(float32(len(visible))*sidebarPitch60), s.NoShrink(true)).Children(func() {
				for rowIdx, i := range visible {
					category := settingsCategories[i]
					tab := category.sections[0].tab
					a.settingsNavItem(t, tr(i18n.KeyUiSettingsPanel5131dd37)+category.name, category.name, category.icon, w-24, float32(rowIdx)*sidebarPitch60, i == active, func() {
						if i != active {
							a.openSettings(tab)
						}
					})
				}
			})
			return
		}
		var buffer [24]uint8
		matches := a.searchSettings(query, buffer[:0])
		if len(matches) == 0 {
			label60(tr(i18n.KeyUiSettingsPanel9a802c3a), 6, 6, 13, t.secondary, 400, w-36)
			return
		}
		ui.Box().Style(s.Width(w-24), s.Height(float32(len(matches))*sidebarPitch60), s.NoShrink(true)).Children(func() {
			for i, tab := range matches {
				tab := tab
				category, section := settingLocation(tab)
				a.settingsNavItem(t, tr(i18n.KeyUiSettingsPanel0acfb742)+section.name, section.name, settingsCategories[category].icon,
					w-24, float32(i)*sidebarPitch60, false, func() {
						a.openSettingsSearchMatch(tab)
					})
			}
		})
	})
}

func (a *App) settingsNavItem(t *tokens60, label, name, icon string, w, y float32, selected bool, action func()) {
	ink, iconInk, weight := t.text, t.secondary, 500
	e := ui.ButtonBase().Key(label).Style(s.Position(s.Absolute), s.Left(0), s.Top(y), s.Width(w), s.Height(sidebarItemH60), s.Radius(sidebarItemH60/2), s.Cursor(s.CursorPointer)).Label(label).AccessSelected(selected)
	if selected {
		ink, iconInk, weight = t.blue, t.blue, 600
		e.Style(s.Background(Col(t.rowActive)))
	} else {
		e.Style(s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
	}
	e.OnClick(func() {
		action()
		a.requestRebuild()
	})
	e.Children(func() {
		icon60(icon, 14, (sidebarItemH60-16)/2, 16, iconInk).IgnoreInput(true)
		label60(name, 38, (sidebarItemH60-18)/2, 14, ink, weight, w-46).IgnoreInput(true)
	})
}

const settingsNavW60 float32 = 184

// settingsNav60 将通用设置二级分类包裹在持久化垂直 ScrollView 中，
// 确保矮视口或高 DPI 缩放下全部分类均可完整滚动访问。
func (a *App) settingsNav60(t *tokens60, w, h float32) {
	active, _ := settingLocation(settingLeaf(a.SettingsTab))
	ui.Box().Style(s.Position(s.Absolute), s.Left(w-1), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	const itemH, pitch float32 = 36, 40
	visibleCats := make([]int, 0, len(settingsCategories))
	for i, category := range settingsCategories {
		// Shell60 下灵动岛全部二级设置已统一整合到主页一级导航「灵动岛 → 高级设置」，通用设置中不再重复展示
		if a.Shell60 && category.name == tr(i18n.KeyUiCoui2049dca265) {
			continue
		}
		visibleCats = append(visibleCats, i)
	}
	contentH := max(h, 16+float32(len(visibleCats))*pitch+16)
	scrollContainer60("settings-nav-60", 0, 0, max(float32(0), w-1), h, &a.settingsNavScroll60).Children(func() {
		ui.Box().Style(s.Width(max(float32(0), w-1)), s.Height(contentH)).Children(func() {
			for rowIdx, i := range visibleCats {
				category := settingsCategories[i]
				selected := i == active
				btn := ui.ButtonBase().Key("settings-cat-"+category.name).Style(
					s.Position(s.Absolute), s.Left(10), s.Top(16+float32(rowIdx)*pitch), s.Width(max(float32(40), w-21)), s.Height(itemH), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
					ui.Animate(&ui.Transition{Animation: ui.Snappy})).Label(tr(i18n.KeyUiSettingsPanel5131dd37) + category.name).AccessSelected(selected)
				ink, weight := t.secondary, 400
				if selected {
					ink, weight = t.text, 500
					btn.Style(s.Background(Col(t.control)))
				} else {
					btn.Style(s.Hover(s.Background(hoverFill60(t))))
				}
				catTab := category.sections[0].tab
				btn.OnClick(func() {
					if !selected {
						a.openSettings(catTab)
					}
				})
				btn.Children(func() {
					icon60(category.icon, 11, 10, 16, ink).IgnoreInput(true)
					label60(category.name, 37, 9, 13, ink, weight, max(float32(40), w-66)).IgnoreInput(true)
				})
			}
		})
	})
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
	heading60(group.name, x, y+4, 18, t.text, w)
	label60(section.detail, x, y+31, 13, t.muted, 400, w)
	y += 60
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
		tabItem60(t, "settings-section-"+strconv.Itoa(int(section.tab)), tr(i18n.KeyUiSettingsPanel8329c250)+section.name, section.name, left, y, tabW, h, section.tab == active, func() {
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
	case tab == tabShelfClipboardInbox:
		return a.shelfClipboardInboxSettings(p, x, y, w)
	case tab == TabLayoutEditor:
		return a.musicLayoutEditor(p, x, y, w)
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
