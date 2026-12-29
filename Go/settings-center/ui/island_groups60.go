package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"dotisle/settings/themes"
)

// The shell and layout preview depend on the original 0..4 page numbers.
const (
	islandQuickConfig60 = 5
	islandMotionStage60 = 6
)

// Search and in-page navigation share the same base/sub pair.
var islandAdvanced60 = [...]struct {
	name      string
	tab       uint8
	base, sub int
}{
	{tr(i18n.KeyUiIslandGroups60024090cf), 130, 2, 0},
	{tr(i18n.KeyUiIslandGroups60224cbc03), 128, 3, 0},
	{tr(i18n.KeyUiIslandGroups60Ca266d9c), 129, 3, 1},
	{tr(i18n.KeyUiIslandGroups60869c8455), 131, 3, 2},
	{tr(i18n.KeyUiIslandGroups60Fc92ff99), TabLayoutEditor, 4, 0},
}

func (a *App) showIslandGroup60(base, sub int) {
	a.islandBaseTab, a.islandAdvSubTab = base, sub
	// Search and the strip shortcut may be entered from a scrolled page.
	ensureScroll(&a.Scroll[PageIsland60]).ScrollTo(0, 0)
	a.navigate(PageIsland60)
}

func (a *App) openUnifiedIslandSetting(tab uint8) {
	for _, section := range islandAdvanced60 {
		if tab == section.tab {
			a.showIslandGroup60(section.base, section.sub)
			return
		}
	}
	a.showIslandGroup60(0, 0)
}

func (a *App) islandGroups60(t *tokens60, x, y, w float32) float32 {
	const gap = themes.CardGap60
	group := 0
	switch a.islandBaseTab {
	case 1:
		group = 1
	case islandMotionStage60:
		group = 2
	case 2, 3, 4:
		group = 3
	}
	const tabH float32 = 42
	rule60(t, x, y+tabH, w)
	quick := a.islandBaseTab == islandQuickConfig60
	tabs := [...]struct {
		name string
		base int
		w    float32
	}{
		{tr(i18n.KeyUiIslandGroups605f83e7f6), 0, 56},
		{tr(i18n.KeyUiIslandGroups60C1bebd4a), 1, 56},
		{tr(i18n.KeyUiIslandGroups600bda2771), islandMotionStage60, 76},
		{tr(i18n.KeyUiIslandGroups60Dd07e641), 2, 76},
	}
	tx := x
	for i, tab := range tabs {
		i, tab := i, tab
		tabItem60(t, "island-section-"+tab.name, tab.name, tab.name, tx, y, tab.w, tabH, group == i && !quick, func() {
			if i != group || quick {
				a.showIslandGroup60(tab.base, 0)
			}
		})
		tx += tab.w + 4
	}
	action, target := tr(i18n.KeyUiIsland20E8bd778c), islandQuickConfig60
	if quick {
		action, target = tr(i18n.KeyUiIslandGroups60C32c070b), 0
	}
	if a.islandBaseTab == 1 {
		Button60(t, "island-goto-modules", x+w-112, y+4, 112, 32, tr(i18n.KeyUiIslandGroups6045582c11), "", ButtonKindText, true, func() { a.navigate(PageModules60) })
	} else {
		Button60(t, "island-open-quick", x+w-88, y+4, 88, 32, action, "", ButtonKindSecondary, true, func() { a.showIslandGroup60(target, 0) })
	}
	y += tabH + gap
	switch a.islandBaseTab {
	case islandQuickConfig60:
		return a.islandPresets20(t, x, y, w)
	case islandMotionStage60:
		return a.musicStageView60(t, x, y, w)
	case 1:
		y = a.islandModulesGroup20(t, x, y, w) + gap
		y = a.islandPersistent60(t, x, y, w) + gap
		return a.islandModuleRoutingSummary60(t, x, y, w)
	case 2, 3, 4:
		return a.islandAdvancedGroup60(t, x, y, w)
	default:
		y = a.islandAppearanceGroup20(t, x, y, w) + gap
	}
	return a.islandModulesGroup20(t, x, y, w)
}

// islandModuleRoutingSummary60 explains what wins when several things want the island.
func (a *App) islandModuleRoutingSummary60(t *tokens60, x, y, w float32) float32 {
	rows := [...][2]string{
		{tr(i18n.KeyUiIslandGroups60Ea0d400f), tr(i18n.KeyUiIslandGroups608853197b)},
		{tr(i18n.KeyUiIslandGroups6062bbb582), tr(i18n.KeyUiIslandGroups6045a1d4b5)},
		{tr(i18n.KeyUiIslandGroups6027d20dad), tr(i18n.KeyUiIslandGroups6004d57d8d)},
	}
	const rowH = themes.RowHeight56
	h := 46 + float32(len(rows))*rowH + 4
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "info", tr(i18n.KeyUiIslandGroups6048af526d), x, y, w) + 2
	for i, row := range rows {
		rowY := top + float32(i)*rowH
		if i > 0 {
			rule60(t, x+44, rowY, w-60)
		}
		centered60(fmt.Sprint(i+1), x+14, rowY+18, 22, 22, 12, t.blue, 600)
		label60(row[0], x+44, rowY+10, 13.5, t.text, 500, w-60)
		label60(row[1], x+44, rowY+31, 12, t.muted, 400, w-60)
	}
	return y + h
}

func (a *App) islandAdvancedGroup60(t *tokens60, x, y, w float32) float32 {
	labels := make([]string, len(islandAdvanced60))
	selected := 0
	for i, section := range islandAdvanced60 {
		labels[i] = section.name
		if section.base == a.islandBaseTab && (section.base != 3 || section.sub == a.islandAdvSubTab) {
			selected = i
		}
	}
	segmented60(t, labels, x, y, w, 34, selected, func(i int) {
		a.openUnifiedIslandSetting(islandAdvanced60[i].tab)
	})
	y += 34 + themes.CardGap60
	tab := islandAdvanced60[selected].tab
	switch tab {
	case TabLayoutEditor:
		return a.musicLayoutEditor(&a.Palette, x, y, w)
	case 130:
		y = a.islandMultiMonitor60(t, x, y, w) + themes.CardGap60
	}
	return a.islandSettingsBody(&a.Palette, x, y, w, tab-TabIslandFirst)
}
