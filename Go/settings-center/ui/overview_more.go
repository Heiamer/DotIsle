package ui

import (
	"cmp"
	"dotisle/settings/i18n"
	"fmt"
	"slices"
	"strings"
	"time"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type wirelessBattery struct {
	id, name, kind string
	percent        float64
	known          bool
}

func (a *App) wirelessBatteries() []wirelessBattery {
	metrics, _ := a.State["systemMetrics"].(map[string]any)
	raw, _ := metrics["wirelessDevices"].([]any)
	out := []wirelessBattery{}
	seen := map[string]bool{}
	for _, entry := range raw {
		v, ok := entry.(map[string]any)
		if !ok || !stateBool(v, "connected") {
			continue
		}
		id := stateString(v, "", "id")
		if id == "" || seen[id] {
			continue
		}
		seen[id] = true
		percent, known := stateFloat(v, "batteryPercent")
		known = known && percent >= 0 && percent <= 100
		out = append(out, wirelessBattery{id, stateString(v, tr(i18n.KeyWidgetWirelessTitle), "name"), stateString(v, "device", "kind"), percent, known})
	}
	return out
}
func (a *App) wirelessBatteryBody(r overviewRect) {
	s := &a.Palette.Scheme
	devices := a.wirelessBatteries()
	if len(devices) == 0 {
		Icon("headphones", r.x+22, r.y+66, 32, s.OnSurfaceVariant)
		Label(tr(i18n.KeyUiOverviewMore7ab59bdc), r.x+22, r.y+117, 16, s.OnSurface, true, r.w-44)
		Label(tr(i18n.KeyUiOverviewMore482cc4a6), r.x+22, r.y+151, 11, s.OnSurfaceVariant, false, r.w-44)
		return
	}
	columns := 2
	if r.w >= 400 {
		columns = 3
	}
	if len(devices) < columns {
		columns = len(devices)
	}
	cell := (r.w - 32) / float32(columns)
	maxRows := max(1, int((r.h-65)/156))
	for i, device := range devices {
		if i >= columns*maxRows {
			break
		}
		x, y := r.x+16+float32(i%columns)*cell, r.y+58+float32(i/columns)*156
		ring := float32(66)
		icon := "headphones"
		if device.kind == "mouse" {
			icon = "mouse"
		}
		if device.kind == "keyboard" {
			icon = "keyboard"
		}
		if device.kind == "gamepad" {
			icon = "gamepad"
		}
		if device.kind == "device" {
			icon = "bluetooth"
		}
		ink := s.Primary
		if device.known && device.percent <= 20 {
			ink = 0xF29B49
		}
		fraction := float64(0)
		if device.known {
			fraction = device.percent / 100
		}
		widgetCircle(x+(cell-ring)/2, y, ring, fraction, ink, mix(s.Container, s.OnSurface, .07))
		Icon(icon, x+(cell-26)/2, y+20, 26, s.OnSurface)
		text := "—"
		if device.known {
			text = fmt.Sprintf("%.0f%%", device.percent)
		}
		CenteredText(text, x, y+78, cell, 28, 22, s.OnSurface, true)
		CenteredText(device.name, x+3, y+111, cell-6, 20, 11, s.OnSurfaceVariant, false)
		if !device.known {
			CenteredText(tr(i18n.KeyUiOverviewMore8b8f8449), x, y+132, cell, 16, 9, s.OnSurfaceVariant, false)
		}
	}
}

func (a *App) overviewMore(r overviewRect) {
	c := ui.Current()
	s := &a.Palette.Scheme
	a.cardHeader(r, overviewName(r.key))
	x, y, w := r.x+20, r.y+54, r.w-40
	switch r.key {
	case "wireless":
		a.wirelessBatteryBody(r)
	case "cpu", "memory":
		m := a.widgetSystemMetrics()
		v, known, label := m.cpu, m.hasCPU, tr(i18n.KeyUiOverviewMore75d9db13)
		if r.key == "memory" {
			v, known = m.memory, m.hasMemory
		}
		text := "—"
		if known {
			text = fmt.Sprintf("%.0f%%", v)
		}
		widgetCircle(x+w-104, y+12, 100, v/100, s.Primary, mix(s.Container, s.OnSurface, .06))
		Label(text, x, y+20, 38, s.OnSurface, true, w-106)
		Label(label, x, y+78, 11, s.OnSurfaceVariant, false, w-108)
		if !known {
			Label(tr(i18n.KeyWidgetTempWaiting), x, r.y+r.h-52, 12, s.OnSurfaceVariant, false, w)
		} else {
			detail := tr(i18n.KeyUiOverviewMoreF309fe9d)
			if r.key == "memory" {
				raw, _ := a.State["systemMetrics"].(map[string]any)
				used, ok := stateFloat(raw, "memoryUsedGib")
				total, tok := stateFloat(raw, "memoryTotalGib")
				if ok && tok {
					detail = fmt.Sprintf("%.1f / %.1f GB", used, total)
				}
			}
			Label(detail, x, r.y+r.h-52, 12, s.OnSurfaceVariant, false, w)
		}
	case "week":
		now := time.Now()
		// TODO(mygo 1.0): c.After(d) asked for a frame later; c.After(d, fn) runs fn then (returning a cancel func): change state in fn
		c.After(time.Minute, a.requestRebuild)
		weekday := (int(now.Weekday()) + 6) % 7
		progress := (float64(weekday*86400 + now.Hour()*3600 + now.Minute()*60)) / 604800
		Label(fmt.Sprintf("%.0f%%", progress*100), x, y+2, 42, s.OnSurface, true, w)
		Label(tr(i18n.KeyUiOverviewMoreAbaf6fc2), x, y+66, 12, s.OnSurfaceVariant, false, w)
		cell := (w - 36) / 7
		for i, name := range []string{tr(i18n.KeyCommonWeekdayShortMon), tr(i18n.KeyCommonWeekdayShortTue), tr(i18n.KeyCommonWeekdayShortWed), tr(i18n.KeyCommonWeekdayShortThu), tr(i18n.KeyCommonWeekdayShortFri), tr(i18n.KeyCommonWeekdayShortSat), tr(i18n.KeyCommonWeekdayShortSun)} {
			bg := mix(s.Container, s.OnSurface, .06)
			if i <= weekday {
				bg = s.Primary
			}
			// TODO(mygo 1.0): .Left(x + float32(i)*(cell+6)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(r.y + r.h - 82) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(cell) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(bg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(x+float32(i)*(cell+6)), style.Top(r.y+r.h-82), style.Width(cell), style.Height(10), style.Radius(5), style.Background(Col(bg))).IgnoreInput(true)
			CenteredText(name, x+float32(i)*(cell+6), r.y+r.h-58, cell, 20, 10, s.OnSurfaceVariant, false)
		}
	case "agenda":
		today, _ := a.todoNow()
		items := []goTodo{}
		for _, t := range a.todoItems() {
			if !todoDone(t, today) {
				items = append(items, t)
			}
		}
		slices.SortStableFunc(items, func(a, b goTodo) int { return cmp.Compare(a.Date+a.Time, b.Date+b.Time) })
		if len(items) == 0 {
			Label(tr(i18n.KeyUiOverviewMore952712a2), x, y+30, 18, s.OnSurface, true, w)
			Label(tr(i18n.KeyUiOverviewMoreA627e066), x, y+70, 11, s.OnSurfaceVariant, false, w)
			return
		}
		for i, item := range items {
			if i >= int((r.h-68)/64) {
				break
			}
			a.todoAgendaRow(item, i, r.x+10, y-4+float32(i)*64, r.w-20, 58, i == 0, false)
		}
	}
}

func overviewIsMore(key string) bool {
	return strings.Contains("|wireless|agenda|cpu|memory|week|", "|"+key+"|")
}
