package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strings"
	"time"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// Overview cards consume the core snapshot. Tiles configured in the overview own
// their content first; a desktop widget of the same kind is only a migration
// fallback, so adding a card never requires placing it on the desktop.
type overviewWidgetSource struct {
	id     string
	config map[string]any
	data   map[string]any
}

func (a *App) overviewWidgetSource(kind string) overviewWidgetSource {
	root, _ := a.State["widgetData"].(map[string]any)
	if items, ok := a.State["overviewWidgets"].([]any); ok {
		for _, item := range items {
			tile, ok := item.(map[string]any)
			if !ok || stateString(tile, "", "kind") != kind {
				continue
			}
			id := stateString(tile, "", "id")
			config, _ := tile["config"].(map[string]any)
			data, _ := root[id].(map[string]any)
			return overviewWidgetSource{id, config, data}
		}
	}
	items, _ := a.State["desktopWidgets"].([]any)
	for _, item := range items {
		widget, ok := item.(map[string]any)
		if !ok || stateString(widget, "", "kind") != kind {
			continue
		}
		config, _ := widget["config"].(map[string]any)
		id := stateString(widget, "", "id")
		data, _ := root[id].(map[string]any)
		return overviewWidgetSource{id, config, data}
	}
	return overviewWidgetSource{}
}

// overviewConfigurable lists the kinds that own user content. Automatic readings
// (clock, calendar, battery, system, screen time, today) have nothing to edit and
// therefore no "..." affordance.
func overviewConfigurable(kind string) bool {
	switch kind {
	case "weather", "storage", "worldClock", "note", "anniversary", "schedule", "launcher":
		return true
	}
	return false
}

func (a *App) overviewWidget(r overviewRect) {
	c := ui.Current()
	p, s := &a.Palette, &a.Palette.Scheme
	kind := strings.TrimPrefix(r.key, "widget:")
	src := a.overviewWidgetSource(kind)
	config := src.config
	if config == nil {
		config = map[string]any{}
	}
	data := src.data
	if overviewConfigurable(kind) {
		IconButton(p, tr(i18n.KeyCommonActionSettings)+overviewName(r.key), r.x+r.w-50, r.y+10, 32, 32, "more_horiz", false, true, func() { a.openOverviewEditor(kind) })
	}
	x, y, w := r.x+20, r.y+54, r.w-40
	empty := func(title, detail, action string) {
		Label(title, x, y+25, 17, s.OnSurface, true, w)
		Label(detail, x, y+64, 11, s.OnSurfaceVariant, false, w)
		if action != "" {
			widgetTextAction(p, tr(i18n.KeyCommonActionSettings)+overviewName(r.key)+tr(i18n.KeyUiOverviewWidgets163aec91), action, x, r.y+r.h-44, w, func() { a.openOverviewEditor(kind) })
		}
	}
	value := func(text, detail string) {
		Label(text, x, y+8, 42, s.OnSurface, true, w)
		Label(detail, x, y+66, 12, s.OnSurfaceVariant, false, w)
	}
	switch kind {
	case "schedule":
		a.scheduleCard(config, x, y, w, r.h-70, false)
		if stateString(config, "", "deadline") == "" {
			widgetTextAction(p, tr(i18n.KeyUiOverviewWidgets52ceb48a), tr(i18n.KeyUiOverviewWidgetsB791ce2a), x, r.y+r.h-44, w, func() { a.openOverviewEditor("schedule") })
		}
	case "screenTime":
		a.screenTimeCard(x, y, w, r.h-70, false)
	case "calendar":
		now := time.Now()
		// TODO(mygo 1.0): c.After(d) asked for a frame later; c.After(d, fn) runs fn then (returning a cancel func): change state in fn
		c.After(time.Minute, a.requestRebuild)
		weekdayName := []string{tr(i18n.KeyCommonWeekdaySun), tr(i18n.KeyCommonWeekdayMon), tr(i18n.KeyCommonWeekdayTue), tr(i18n.KeyCommonWeekdayWed), tr(i18n.KeyCommonWeekdayThu), tr(i18n.KeyCommonWeekdayFri), tr(i18n.KeyCommonWeekdaySat)}[now.Weekday()]
		Label(now.Format(tr(i18n.KeyUiOverviewWidgets335573f9)), x, y-2, 15, s.OnSurface, true, w-70)
		cardBadge(&a.Palette, weekdayName, x+w-52, y-4, 52, true)
		cell := w / 7
		for i, name := range []string{tr(i18n.KeyCommonWeekdayShortMon), tr(i18n.KeyCommonWeekdayShortTue), tr(i18n.KeyCommonWeekdayShortWed), tr(i18n.KeyCommonWeekdayShortThu), tr(i18n.KeyCommonWeekdayShortFri), tr(i18n.KeyCommonWeekdayShortSat), tr(i18n.KeyCommonWeekdayShortSun)} {
			fg := s.OnSurfaceVariant
			if i >= 5 {
				fg = mix(s.OnSurfaceVariant, s.Primary, 0.25)
			}
			CenteredText(name, x+float32(i)*cell, y+25, cell, 18, 10, fg, i >= 5)
		}
		// TODO(mygo 1.0): .Left(x + 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(y + 45) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(w - 4) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, 0.06)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+2), style.Top(y+45), style.Width(w-4), style.Height(1), style.Background(AlphaCol(s.OnSurface, 0.06))).IgnoreInput(true)
		first := time.Date(now.Year(), now.Month(), 1, 0, 0, 0, 0, now.Location())
		offset := (int(first.Weekday()) + 6) % 7
		daysCount := first.AddDate(0, 1, -1).Day()
		rowsCount := (offset + daysCount + 6) / 7
		rowStep := float32(22)
		if rowsCount >= 6 {
			rowStep = 20
		}
		for day := 1; day <= daysCount; day++ {
			index := day - 1 + offset
			col := index % 7
			xx, yy := x+float32(col)*cell, y+50+float32(index/7)*rowStep
			fg := s.OnSurface
			if col >= 5 {
				fg = mix(s.OnSurface, s.OnSurfaceVariant, 0.35)
			}
			if day == now.Day() {
				dotCol := uint32(0x16181D)
				fg = 0xFFFFFF
				haloCol := AlphaCol(s.Primary, 0.14)
				if a.Palette.Dark {
					dotCol, fg = 0xF3F4F6, 0x111316
					haloCol = AlphaCol(0xFFFFFF, 0.12)
				}
				if a.Palette.HighContrast {
					dotCol, fg = s.Primary, s.OnPrimary
				}
				// TODO(mygo 1.0): .Left(xx + (cell-26)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(yy - 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(haloCol) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(xx+(cell-26)/2), style.Top(yy-2), style.Width(26), style.Height(26), style.Radius(13), style.Background(haloCol)).IgnoreInput(true)
				// TODO(mygo 1.0): .Left(xx + (cell-20)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(yy + 1) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(xx+(cell-20)/2), style.Top(yy+1), style.Width(20), style.Height(20), style.Radius(10), style.Background(Col(dotCol))).IgnoreInput(true)
			}
			CenteredText(itoa(day), xx, yy, cell, 22, 11, fg, day == now.Day())
		}
		return
	case "system":
		m := a.widgetSystemMetrics()
		// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		for i, entry := range []struct {
			name      string
			amount    float64
			available bool
		}{{"CPU", m.cpu, m.hasCPU}, {tr(i18n.KeyCommonSysMemory), m.memory, m.hasMemory}} {
			text := tr(i18n.KeyUiOverviewWidgets45b8f522)
			if entry.available {
				text = fmt.Sprintf("%.0f%%", entry.amount)
			}
			tw := (w - 12) / 2
			xx := x + float32(i)*(tw+12)
			if i == 1 {
				// TODO(mygo 1.0): .Left(xx - 6) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(y + 4) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .07)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(xx-6), style.Top(y+4), style.Width(1), style.Height(120), style.Background(AlphaCol(s.OnSurface, .07))).IgnoreInput(true)
			}
			Label(entry.name, xx, y+4, 12, s.OnSurfaceVariant, false, tw-8)
			if !entry.available {
				text = "—"
			}
			Label(text, xx, y+36, 32, s.OnSurface, true, tw-8)
			if entry.available {
				progressLine(p, xx, y+100, tw-12, entry.amount/100)
			} else {
				Label(tr(i18n.KeyWidgetTempWaiting), xx, y+96, 10, s.OnSurfaceVariant, false, tw-8)
			}
		}
	case "battery":
		raw, _ := a.State["systemMetrics"].(map[string]any)
		if percent, ok := stateFloat(raw, "batteryPercent"); ok && percent >= 0 && percent <= 100 {
			status := tr(i18n.KeyUiOverviewWidgets60b52e83)
			if stateBool(raw, "externalPower") {
				status = tr(i18n.KeyUiDashboardSystem2a1c56b2)
			}
			value(fmt.Sprintf("%.0f%%", percent), status)
			progressLine(p, x, y+112, w, percent/100)
		} else {
			empty(tr(i18n.KeyWidgetBatteryNone), tr(i18n.KeyUiOverviewWidgets9c098fd4), "")
		}
	case "today":
		for i, entry := range []struct {
			count int
			label string
		}{{a.pendingTodos(), tr(i18n.KeyWidgetTodoTitle)}, {a.runningTimers(), tr(i18n.KeyUiDesktopAppleDf670281)}} {
			tw := (w - 12) / 2
			xx := x + float32(i)*(tw+12)
			Label(itoa(entry.count), xx, y+15, 42, s.Primary, true, tw-12)
			Label(entry.label, xx+2, y+80, 11, s.OnSurfaceVariant, false, tw-12)
		}
		widgetTextAction(p, tr(i18n.KeyUiOverviewWidgets52703967), tr(i18n.KeyUiOverviewWidgetsC6781742), x, r.y+r.h-44, w, func() { a.navigate(PageTodos) })
		return
	case "focusStats":
		root, _ := a.State["widgetData"].(map[string]any)
		stats, _ := root["focusStats"].(map[string]any)
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if ms, ok := stateFloat(stats, "todayMs"); ok {
			Label(itoa(int(ms/60000)), x, y, 36, s.OnSurface, true, w)
			Label(tr(i18n.KeyUiDesktopApple569797a7), x, y+48, 11, s.OnSurfaceVariant, false, w)
			week, _ := stats["week"].([]any)
			maximum := float64(1)
			for _, v := range week {
				if n, ok := v.(float64); ok && n > maximum {
					maximum = n
				}
			}
			for i := 0; i < 7; i++ {
				v := float64(0)
				if i < len(week) {
					v, _ = week[i].(float64)
				}
				barW, barH := (w-36)/7, float32(3+clamp01(v/maximum)*35)
				// TODO(mygo 1.0): .Left(x + float32(i)*(barW+6)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top(y + 115 - barH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Width(barW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Height(barH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(mix(s.High, s.Primary, .3+.7*clamp01(v/maximum)))) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(x+float32(i)*(barW+6)), style.Top(y+115-barH), style.Width(barW), style.Height(barH), style.Radius(3), style.Background(Col(mix(s.High, s.Primary, .3+.7*clamp01(v/maximum))))).IgnoreInput(true)
			}
		} else {
			empty(tr(i18n.KeyUiOverviewWidgets5f8136c3), tr(i18n.KeyUiOverviewWidgets4a9cd179), "")
		}
	case "note":
		if text := stateString(config, "", "text"); text != "" {
			for i, line := range strings.Split(text, "\n") {
				if i == 4 {
					break
				}
				Label(line, x, y+float32(i)*28, 14, s.OnSurface, false, w)
			}
		} else {
			empty(tr(i18n.KeyUiOverviewWidgets0daa0ca1), tr(i18n.KeyUiOverviewWidgets6fc35b50), tr(i18n.KeyUiOverviewWidgetsB527a049))
		}
	case "anniversary":
		date, days, err := calendarDateDistance(stateString(config, "", "date"), time.Now())
		if err != nil {
			empty(tr(i18n.KeyUiOverviewWidgetsA189fbc1), tr(i18n.KeyUiOverviewWidgetsEe8f0746), tr(i18n.KeyUiOverviewWidgets21892b98))
		} else {
			detail := stateString(config, date.Format("2006-01-02"), "title")
			prefix := tr(i18n.KeyUiOverviewWidgetsE2698ec3)
			if days < 0 {
				prefix = tr(i18n.KeyUiOverviewWidgets6e9a1554)
				days = -days
			}
			value(itoa(days)+tr(i18n.KeyWidgetUnitSpDay), prefix+detail)
			Label(date.Format(tr(i18n.KeyUiOverview9e4fd5c0)), x, y+107, 11, s.OnSurfaceVariant, false, w)
		}
	case "weather":
		if temperature, ok := stateFloat(data, "temperature"); ok {
			detail := stateString(data, "", "city")
			if stateBool(data, "stale") {
				detail += tr(i18n.KeyUiOverviewWidgets07bd433c)
			}
			Label(detail, x, y-2, 14, s.OnSurface, true, w)
			Label(fmt.Sprintf("%.0f°", temperature), x-2, y+22, 52, s.OnSurface, false, w)
			high, hok := stateFloat(data, "high")
			low, lok := stateFloat(data, "low")
			if hok && lok {
				label := fmt.Sprintf(tr(i18n.KeyUiOverviewWidgetsD947afee), high, low)
				if stateString(data, "", "dailyRangeKind") == "available-hourly-samples" {
					label = fmt.Sprintf(tr(i18n.KeyUiOverviewWidgets6f6fb7d2), low, high)
				}
				Label(label, x, y+115, 11, s.OnSurfaceVariant, false, w)
			}
		} else if msg := stateString(data, "", "error"); msg != "" {
			empty(tr(i18n.KeyUiOverviewWidgets708c399c), msg, tr(i18n.KeyUiOverviewWidgetsD0ab4443))
		} else {
			empty(tr(i18n.KeyUiDesktopAppleA8dc7d77), tr(i18n.KeyUiOverviewWidgets3f99e9c1), tr(i18n.KeyWidgetEditSetCity))
		}
	case "storage":
		free, fok := stateFloat(data, "free")
		total, tok := stateFloat(data, "total")
		if fok && tok && total > 0 && free >= 0 && free <= total {
			value(fmt.Sprintf("%.0f GB", free/1e9), stateString(data, "", "drive")+tr(i18n.KeyUiOverviewWidgetsF8b16c19)+fmt.Sprintf("%.0f GB", total/1e9))
			progressLine(p, x, y+112, w, 1-free/total)
		} else {
			empty(tr(i18n.KeyUiDesktopAppleF8d5fb25), tr(i18n.KeyUiOverviewWidgets43e858a9), tr(i18n.KeyUiOverviewWidgets27af4b03))
		}
	case "worldClock":
		if clock := stateString(data, "", "clock"); clock != "" {
			value(clock, stateString(data, "", "date"))
			Label(stateString(config, stateString(data, "", "city"), "city"), x, y+107, 12, s.OnSurfaceVariant, false, w)
		} else {
			empty(tr(i18n.KeyUiOverviewWidgets6fe3b988), tr(i18n.KeyUiOverviewWidgets80c85639), tr(i18n.KeyUiDesktopApple0006e106))
		}
	case "launcher":
		target := stateString(config, "", "target")
		if target == "" {
			empty(stateString(config, tr(i18n.KeyUiOverviewWidgetsB200d22c), "title"), tr(i18n.KeyUiOverviewWidgets6f70e267), tr(i18n.KeyUiOverviewWidgets6726ff84))
			return
		}
		empty(stateString(config, tr(i18n.KeyUiOverviewWidgetsB200d22c), "title"), target, "")
		Button(p, tr(i18n.KeyUiOverviewWidgets7d53f250), x, r.y+r.h-46, w, 32, tr(i18n.KeyCommonActionOpen), "", false, a.Connected, func() { a.command("widgetLaunch", map[string]any{"id": src.id}) })
		return
	}
}
