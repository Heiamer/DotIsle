package ui

import (
	"slices"

	"dotisle/settings/themes"
)

// todayDetails60 follows the todo list and timer: usage, live status, the
// month, and the plugin cards the user pinned.
func (a *App) todayDetails60(t *tokens60, x, y, w float32) float32 {
	const gap, usageH, rowH = themes.CardGap60, float32(250), float32(280)
	a.loadCenterLayout()
	a.usageCard60(t, x, y, w, usageH)
	y += usageH + gap
	half := (w - gap) / 2
	if w < 640 {
		a.statusCard60(t, x, y, w, rowH)
		y += rowH + gap
		a.calendarCard60(t, x, y, w, rowH)
	} else {
		a.statusCard60(t, x, y, half, rowH)
		a.calendarCard60(t, x+half+gap, y, half, rowH)
	}
	y += rowH

	available, shown := a.pluginCardIDs(), 0
	for _, key := range a.layout.OverviewCards {
		if !containsString(available, key) {
			continue
		}
		col := shown % 2
		if col == 0 {
			y += gap + rowH
		}
		a.renderOverviewCard(overviewRect{key: key, x: x + float32(col)*(half+gap), y: y - rowH, w: half, h: rowH})
		Button60(t, "移出专注页 "+key, x+float32(col)*(half+gap)+half-62, y-rowH+8, 54, 30, "移出", "", ButtonKindText, true, func() {
			a.layout.OverviewCards = slices.DeleteFunc(slices.Clone(a.layout.OverviewCards), func(item string) bool { return item == key })
			a.saveCenterLayout60()
		}).Label("移出专注页 " + key)
		shown++
	}
	return y
}
