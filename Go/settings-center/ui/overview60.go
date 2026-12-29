// B — DotIsle 1.0 overview: layered music card, live screen-time chart,
// today's todos, focus timer and the dynamic seven-column calendar.
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// usageTracker60 accumulates real per-hour deltas from the island snapshots.
// ScreenTime itself only publishes aggregate day totals, so the control center
// derives hourly buckets from successive snapshots while it is resident. No
// synthetic distribution is invented for hours before the first snapshot.
type usageTracker60 struct {
	day       string
	seeded    bool
	lastToday float64
	lastFocus float64
	active    [24]float64
	focus     [24]float64
}

func (u *usageTracker60) observe(state map[string]any, now time.Time) {
	day := now.Format("2006-01-02")
	if u.day != day {
		u.day = day
		u.seeded = false
		u.active = [24]float64{}
		u.focus = [24]float64{}
	}
	screen, _ := state["screenTime"].(map[string]any)
	today, _ := stateFloat(screen, "todayMs")
	focusTotal := float64(0)
	if raw, ok := state["timers"].([]any); ok {
		for _, entry := range raw {
			if timer, ok := entry.(map[string]any); ok {
				if elapsed, ok := stateFloat(timer, "elapsedMs"); ok && elapsed > 0 {
					focusTotal += elapsed
				}
			}
		}
	}
	if !u.seeded {
		u.lastToday, u.lastFocus, u.seeded = today, focusTotal, true
		return
	}
	if delta := today - u.lastToday; delta > 0 && delta <= 10*60*1000 {
		u.active[now.Hour()] += delta
	}
	if delta := focusTotal - u.lastFocus; delta > 0 && delta <= 10*60*1000 {
		u.focus[now.Hour()] += delta
	}
	u.lastToday, u.lastFocus = today, focusTotal
}

var defaultCards60 = []string{"music", "usage", "todos", "focus", "calendar", "quick"}

func (a *App) overviewOptions60() []string {
	options := append([]string{}, defaultCards60...)
	for _, key := range prefs.OverviewCardIDs {
		if key != "widget:screenTime" && key != "widget:calendar" && !containsString(options, key) {
			options = append(options, key)
		}
	}
	return append(options, a.pluginCardIDs()...)
}

func overviewLabel60(key string) string {
	switch key {
	case "music":
		return tr(i18n.KeyUiIsland60768d60e4)
	case "usage":
		return tr(i18n.KeyUiHome60E4441369)
	case "todos":
		return tr(i18n.KeyWidgetTodoTodayTitle)
	case "calendar":
		return tr(i18n.KeyUiOverview60103e0a65)
	}
	return overviewName(key)
}

func (a *App) visibleCards60() []string {
	keys := a.layout.OverviewCards
	if keys == nil {
		keys = defaultCards60
	}
	out := make([]string, 0, len(keys))
	options := a.overviewOptions60()
	for _, key := range keys {
		if containsString(options, key) && !containsString(out, key) {
			out = append(out, key)
		}
	}
	return out
}

func containsString(items []string, value string) bool {
	for _, item := range items {
		if item == value {
			return true
		}
	}
	return false
}

func (a *App) cardVisible60(key string) bool { return containsString(a.visibleCards60(), key) }

func (a *App) saveCenterLayout60() {
	if a.Data == "" {
		return
	}
	if err := prefs.SaveCenterLayout(filepath.Join(a.Data, "center-layout.json"), a.layout); err != nil {
		a.pushToast(tr(i18n.KeyUiOverview608b70a83b) + err.Error())
	}
}

// overview60Page is a two-column board: what is happening on the left, what to
// do next on the right. At the default window size it needs no scrolling.
func (a *App) overview60Page(x, y, w float32) float32 {
	a.usage60.observe(a.State, a.now60())
	t := theme60(&a.Palette)
	const pad, top, gap = float32(20), float32(16), themes.CardGap60
	visible := a.visibleCards60()
	x, y, w = x+pad, y+top, w-2*pad
	if len(visible) == 0 {
		EmptyState60(&t, "overview", tr(i18n.KeyUiOverview60458c4ed0), tr(i18n.KeyUiOverview60F84bc8a4), x, y, w, 240, "", nil)
		return y + 240
	}
	shown := func(key string) bool { return containsString(visible, key) }
	extras := []string{}
	for _, key := range visible {
		if !containsString(defaultCards60, key) {
			extras = append(extras, key)
		}
	}

	if w < 720 {
		for _, key := range visible {
			h := overviewHeights60[key]
			if h == 0 {
				h = 236
			}
			a.overviewItem60(&t, key, x, y, w, h)
			y += h + gap
		}
		a.statusCard60(&t, x, y, w, 260)
		return y + 260
	}

	const sideW float32 = 300
	side := shown("focus") || shown("todos") || shown("quick")
	mainW := w
	if side {
		mainW = w - sideW - gap
	}
	height := max(float32(clipH)-2*top, 660)

	// Left: music, usage, then system state beside the calendar.
	left := y
	if shown("music") {
		a.overviewItem60(&t, "music", x, left, mainW, 124)
		left += 124 + gap
	}
	lowerH := float32(292)
	if shown("usage") {
		h := max(200, y+height-left-gap-lowerH)
		a.overviewItem60(&t, "usage", x, left, mainW, h)
		left += h + gap
	}
	if shown("calendar") {
		half := (mainW - gap) / 2
		a.statusCard60(&t, x, left, half, lowerH)
		a.overviewItem60(&t, "calendar", x+half+gap, left, half, lowerH)
	} else {
		a.statusCard60(&t, x, left, mainW, lowerH)
	}
	left += lowerH

	// Right: the running timer, today's list, then switches.
	right, sideX := y, x+mainW+gap
	if shown("focus") {
		a.overviewItem60(&t, "focus", sideX, right, sideW, 238)
		right += 238 + gap
	}
	quickH := float32(0)
	if shown("quick") {
		quickH = 168 + gap
	}
	if shown("todos") {
		h := max(200, y+height-right-quickH)
		a.overviewItem60(&t, "todos", sideX, right, sideW, h)
		right += h + gap
	}
	if shown("quick") {
		a.overviewItem60(&t, "quick", sideX, right, sideW, 168)
		right += 168
	}

	end := max(left, right)
	if len(extras) > 0 {
		end += gap
		cols := 2
		if w >= 900 {
			cols = 3
		}
		cw := (w - gap*float32(cols-1)) / float32(cols)
		for i, key := range extras {
			a.overviewItem60(&t, key, x+float32(i%cols)*(cw+gap), end+float32(i/cols)*(236+gap), cw, 236)
		}
		end += float32((len(extras)+cols-1)/cols) * (236 + gap)
	}
	return end
}

// overviewHeights60 are the single-column heights of the built-in cards.
var overviewHeights60 = map[string]float32{"music": 124, "usage": 250, "todos": 320, "focus": 238, "calendar": 280, "quick": 200}

func boolText(cond bool, a, b string) string {
	if cond {
		return a
	}
	return b
}

func (a *App) overviewItem60(t *tokens60, key string, x, y, w, h float32) {
	attrs := []style.Attr{style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h)}
	if !t.reducedMotion && !ui.Current().Preferences().ReduceMotion {
		attrs = append(attrs, style.Enter(style.Opacity(0), style.Y(10), style.Scale(0.985)), ui.Animate(&ui.Transition{Animation: ui.Smooth}))
	}
	ui.Box().Key("overview-card-" + key).Style(attrs...).Children(func() {
		switch key {
		case "music":
			a.musicCard60(t, 0, 0, w, h)
		case "usage":
			a.usageCard60(t, 0, 0, w, h)
		case "todos":
			a.todosCard60(t, 0, 0, w, h)
		case "focus":
			a.focusCard60(t, 0, 0, w, h)
		case "calendar":
			a.calendarCard60(t, 0, 0, w, h)
		case "quick":
			a.quickCard60(t, 0, 0, w, h)
		default:
			a.renderOverviewCard(overviewRect{key, 0, 0, w, h})
		}
	})
}

// ---------------------------------------------------------------------------
// Music

func (a *App) musicStatus60() (string, string) {
	if !a.hasTrack() {
		return tr(i18n.KeyUiOverview601c73a785), tr(i18n.KeyUiOverview60291de43d)
	}
	if a.playing() {
		return tr(i18n.KeyUiOverview6099854c7c), tr(i18n.KeyUiOverview6020406f00)
	}
	return tr(i18n.KeyWidgetFocusPaused), tr(i18n.KeyUiOverview6038b925ec)
}

// overviewSeekbar60 uses the shared slider gesture (click, drag preview and one
// release commit) while preserving the B card's 4 DIP rail geometry. Disabled
// bars fall back to a plain box with no input and no pointer affordance.
func (a *App) overviewSeekbar60(t *tokens60, x, y, w, h float32, fraction float64, enabled bool, onCommit func(float64)) {
	control := sliderControl(&a.Palette, tr(i18n.KeyUiOverview60660035f7), x, y, w, h, fraction, enabled, onCommit,
		func(_ *Palette, w, h float32, frac float64, enabled, _ bool) {
			railX, railW := float32(4), w-8
			railY := (h - 4) / 2
			var track, fill style.Color
			if enabled {
				track, fill = Col(t.inset), Col(t.blue)
			} else {
				track, fill = AlphaCol(t.muted, .22), AlphaCol(t.muted, .40)
			}
			// TODO(mygo 1.0): .Background(track) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(railX), style.Top(railY), style.Width(railW), style.Height(4), style.Radius(2), style.Background(track)).IgnoreInput(true)
			if frac > 0 {
				// TODO(mygo 1.0): .Background(fill) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(railX), style.Top(railY), style.Width(railW*float32(clamp01(frac))), style.Height(4), style.Radius(2), style.Background(fill)).IgnoreInput(true)
			}
			if enabled {
				// TODO(mygo 1.0): .Left(railX + float32(clamp01(frac))*(railW-10)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(t.onBlue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				knob := ui.Box().Style(style.Position(style.Absolute), style.Left(railX+float32(clamp01(frac))*(railW-10)), style.Top((h-10)/2), style.Width(10), style.Height(10), style.Radius(5), style.Background(Col(t.onBlue))).IgnoreInput(true)
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				knob.Style(style.BorderWidth(1), style.BorderColor(Col(t.blue)))
				if !t.dark && !t.highContrast {
					// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
					knob.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x0F172A, .18)}))
				}
			}
		})
	if enabled {
		// TODO(mygo 1.0): .Cursor is an attribute now: put s.Cursor(…) in the element's Style, given a signal or a function of the state
		control.Style(style.Cursor(style.CursorPointer))
	} else {
		// Disabled seek: no pointer affordance and no hit-test interception.
		control.IgnoreInput(true)
		// TODO(mygo 1.0): .Cursor is an attribute now: put s.Cursor(…) in the element's Style, given a signal or a function of the state
		control.Style(style.Cursor(style.CursorDefault))
	}
}

func clock60(seconds float64) string {
	if seconds < 0 || math.IsNaN(seconds) {
		return "0:00"
	}
	total := int(seconds)
	if total >= 3600 {
		return fmt.Sprintf("%d:%02d:%02d", total/3600, (total/60)%60, total%60)
	}
	return fmt.Sprintf("%d:%02d", total/60, total%60)
}

// ---------------------------------------------------------------------------
// Usage

// usageChart60 stacks focus under active time, one bar an hour.
func (a *App) usageChart60(t *tokens60, x, y, w, h float32) {
	active, focus := a.hourlyUsage60()
	maxMs := float64(60 * 60 * 1000)
	for i := range active {
		maxMs = max(maxMs, active[i]+focus[i])
	}
	const axisW, labelH float32 = 40, 22
	plotX, plotW, plotH := x+axisW, w-axisW, h-labelH
	for i, frac := range []float32{1, .5, 0} {
		lineY := y + plotH*(1-frac)
		ui.Box().Style(style.Position(style.Absolute), style.Left(plotX), style.Top(lineY), style.Width(plotW), style.Height(1), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
		text := "0"
		if i < 2 {
			text = fmt.Sprintf(tr(i18n.KeyUiOverview60905ad80f), maxMs*float64(frac)/60000)
		}
		label60(text, x, lineY-8, 12, t.muted, 400, axisW-4)
	}
	pitch := plotW / 24
	barW := min(float32(14), pitch*.56)
	bar := func(hour int, ms float64, color uint32) {
		if ms <= 0 {
			return
		}
		barH := min(plotH, max(3, float32(ms/maxMs)*plotH))
		ui.Box().Style(style.Position(style.Absolute), style.Left(plotX+(float32(hour)+.5)*pitch-barW/2), style.Top(y+plotH-barH), style.Width(barW), style.Height(barH), style.Radius(3), style.Background(Col(color))).IgnoreInput(true)
	}
	for hour := range active {
		bar(hour, active[hour]+focus[hour], t.usage())
		bar(hour, focus[hour], t.focus)
	}
	now := a.now60().Hour()
	for hour := 0; hour < 24; hour += 3 {
		ink := t.muted
		if hour == now/3*3 {
			ink = t.text
		}
		centered60(fmt.Sprintf("%02d", hour), plotX+(float32(hour)+.5)*pitch-16, y+plotH+5, 32, 16, 12, ink, 400)
	}
}

func (a *App) hourlyUsage60() ([24]float64, [24]float64) {
	active, focus := a.usage60.active, a.usage60.focus
	screen, _ := a.State["screenTime"].(map[string]any)
	read := func(key string, dst *[24]float64) bool {
		raw, ok := screen[key].([]any)
		if !ok {
			return false
		}
		for i := 0; i < 24 && i < len(raw); i++ {
			if v, ok := raw[i].(float64); ok {
				dst[i] = v
			}
		}
		return true
	}
	read("hourlyActive", &active)
	read("hourlyFocus", &focus)
	return active, focus
}

func (a *App) focusToday60() float64 {
	stats, ok := a.State["focusStats"].(map[string]any)
	if !ok {
		root, _ := a.State["widgetData"].(map[string]any)
		stats, _ = root["focusStats"].(map[string]any)
	}
	if ms, ok := stateFloat(stats, "todayMs"); ok {
		return ms
	}
	sum := float64(0)
	for _, v := range a.usage60.focus {
		sum += v
	}
	return sum
}

func compactDuration60(ms float64) string {
	if ms <= 0 {
		return tr(i18n.KeyUiOverview6092e929b6)
	}
	if ms < 60000 {
		return tr(i18n.KeyUiOverview60Dc6524e8)
	}
	minutes := int(math.Round(ms / 60000))
	if minutes >= 60 {
		if minutes%60 == 0 {
			return fmt.Sprintf(tr(i18n.KeyUiOverview6057d1b81c), minutes/60)
		}
		return fmt.Sprintf(tr(i18n.KeyUiOverview60Db93b964), minutes/60, minutes%60)
	}
	return fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), minutes)
}

// ---------------------------------------------------------------------------
// Todos

func (a *App) todayTodos60() []goTodo {
	date, _ := a.todoNow()
	items := []goTodo{}
	for _, todo := range a.todoItems() {
		if todo.Daily || todo.Date == date {
			items = append(items, todo)
		}
	}
	// The native store order is the user's manual order; keep it so completed
	// items do not jump rows when their state changes.
	return items
}

func (a *App) focusTask60() (goTodo, bool) {
	date, _ := a.todoNow()
	items := a.todayTodos60()
	if timer, ok := a.currentGoTimer60(); ok && timer.TodoID != "" {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			return linked, true
		}
	}
	if a.focusTaskID60 != "" {
		for _, todo := range items {
			if todo.ID == a.focusTaskID60 {
				return todo, true
			}
		}
	}
	for _, todo := range items {
		if !todoDone(todo, date) {
			return todo, true
		}
	}
	return goTodo{}, false
}

func (a *App) todoRow60(t *tokens60, todo goTodo, x, y, w, h float32, date string) {
	done := todoDone(todo, date)
	selected := a.focusTaskID60 == todo.ID
	if !selected && a.focusTaskID60 == "" {
		if focus, ok := a.focusTask60(); ok && focus.ID == todo.ID {
			selected = true
		}
	}
	row := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y+1), style.Width(w), style.Height(h-2), style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer),
		style.Hover(style.Background(hoverFill60(t)))).Label(tr(i18n.KeyUiOverview60843de175) + todo.Title)
	row.OnClick(func() {
		a.focusTaskID60 = todo.ID
		a.requestRebuild()
	})
	row.Children(func() {
		h := h - 2
		a.todoCheck60(t, todo, 10, (h-16)/2, done, selected)
		ink, weight := t.text, 400
		if done {
			ink = t.muted
		} else if selected {
			weight = 500
		}
		when, whenInk := todo.Time, t.muted
		if when == "" {
			when = tr(i18n.KeyUiOverview60574cd4fb)
		}
		if selected && !done {
			when, whenInk = tr(i18n.KeyUiOverview60E94d4252), t.focus
			if timer, ok := a.currentGoTimer60(); ok && (timer.TodoID == todo.ID || timer.TodoID == "") {
				when = boolText(timer.Running, tr(i18n.KeyIslandTimerRunning), tr(i18n.KeyWidgetFocusPaused))
			}
		}
		label60(todo.Title, 36, (h-18)/2, 13, ink, weight, w-110).Tooltip(todo.Title)
		rightLabel60(when, w-72, (h-16)/2, 60, 12, whenInk, false)
	})
}

// todoCheck60 is the round check in front of a todo; the one being timed is
// drawn as a dot.
func (a *App) todoCheck60(t *tokens60, todo goTodo, x, y float32, done, active bool) {
	const size float32 = 16
	check := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size), style.Radius(size/2), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiOverview60955c3bc6) + todo.Title)
	switch {
	case done:
		check.Style(style.Background(Col(t.blue)))
	case active:
		check.Style(style.BorderWidth(1.6), style.BorderColor(Col(t.focus)))
	default:
		check.Style(style.BorderWidth(1.5), style.BorderColor(Col(t.spec.BorderControl)), style.Hover(style.BorderColor(Col(t.blue))))
	}
	check.OnClick(func() {
		a.command("todoComplete", map[string]any{"id": todo.ID, "completed": !done})
	})
	check.Children(func() {
		if done {
			icon60("check", 2, 2, 12, t.onBlue)
		} else if active {
			ui.Box().Style(style.Position(style.Absolute), style.Left(3.4), style.Top(3.4), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.focus))).IgnoreInput(true)
		}
	})
}

func (a *App) sendQuickTodo60() {
	title := strings.TrimSpace(a.overviewTodoDraft)
	if title == "" {
		return
	}
	date, _ := a.todoNow()
	payload := map[string]any{"id": "", "title": title, "date": date, "time": "", "content": "", "daily": false, "color": "#0088FF"}
	a.overviewTodoDraft = ""
	a.startAsync(func() {
		reply, err := island.Request("todoSave", payload)
		a.applyAsync(func() {
			a.applyCommandReply("todoSave", reply, err)
			a.Refresh()
		})
	})
}

// ---------------------------------------------------------------------------
// Focus timer

func (a *App) todoByID60(id string) (goTodo, bool) {
	if id == "" {
		return goTodo{}, false
	}
	for _, todo := range a.todoItems() {
		if todo.ID == id {
			return todo, true
		}
	}
	return goTodo{}, false
}

// ---------------------------------------------------------------------------
// Calendar and live status

func (a *App) statusRow60(t *tokens60, x, y, w, h float32, kind string) {
	textTop := y + (h-18)/2
	iconTop := y + (h-16)/2
	switch kind {
	case "system":
		m := a.widgetSystemMetrics()
		cpu, ram := "—", "—"
		if m.hasCPU {
			cpu = fmt.Sprintf("%.0f%%", m.cpu)
		}
		if m.hasMemory {
			ram = fmt.Sprintf("%.0f%%", m.memory)
		}
		icon60("memory", x+16, iconTop, 16, t.blue)
		label60("CPU  "+cpu, x+44, textTop, 13, t.text, 500, w/2-38)
		rightLabel60(tr(i18n.KeyIslandResidentMemPrefix)+ram, x+w/2, textTop, w/2-16, 13, t.text, false)
	case "weather":
		weather, _ := a.State["weather"].(map[string]any)
		city := stateString(weather, "", "city")
		temp, tok := stateFloat(weather, "temperature")
		edit := ui.ButtonBase().Key("overview-weather-city").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiIsland20415b8fb6)).Disabled(!a.Connected)
		// TODO(mygo 1.0): this handler changes a.cityPromptAsked, a.cityPrompt, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
		edit.OnClick(func() {
			a.cityPromptAsked = true
			a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		})
		icon60("light_mode", x+16, iconTop, 16, t.orange)
		if city == "" || !tok {
			label, action := tr(i18n.KeyUiOverview6098f5f28f), tr(i18n.KeyWidgetEditSetCity)
			if configured := a.configuredWeatherCity(); configured != "" {
				label, action = configured+tr(i18n.KeyUiOverview601dd050a1), tr(i18n.KeyUiOverview60Bcac1366)
				if stateString(weather, "", "error") != "" {
					label, action = tr(i18n.KeyUiOverview6014869e23), tr(i18n.KeyUiOverview600cda6a5e)
				}
			}
			label60(label, x+44, textTop, 13, t.secondary, 400, w-122).IgnoreInput(true)
			rightLabel60(action, x+w-100, textTop, 84, 12, t.blue, false).IgnoreInput(true)
			return
		}
		label60(fmt.Sprintf("%s %d° %s", city, int(math.Round(temp)), weatherLabel60(weather)), x+44, textTop, 13, t.text, 400, w-122).IgnoreInput(true)
		high, hok := stateFloat(weather, "high")
		low, lok := stateFloat(weather, "low")
		right := tr(i18n.KeyWidgetStatusLive)
		if hok && lok {
			right = fmt.Sprintf("%d° / %d°", int(math.Round(high)), int(math.Round(low)))
		}
		if stateBool(weather, "stale") {
			right = tr(i18n.KeyUiOverview6030e81c81)
		}
		rightLabel60(right, x+w-92, textTop+1, 76, 12, t.secondary, false).IgnoreInput(true)
	case "hardware":
		// 第二行：GPU / 实时网络或内存用量，保持纯正硬件监控信息
		raw, _ := a.State["systemMetrics"].(map[string]any)
		gpu, hasGPU := stateFloat(raw, "gpuPercent")
		rx, hasRx := stateFloat(raw, "netRxKbps")
		tx, hasTx := stateFloat(raw, "netTxKbps")
		m := a.widgetSystemMetrics()
		icon60("speed", x+16, iconTop, 16, t.green)
		leftLabel := "GPU  —"
		if hasGPU && gpu >= 0 {
			leftLabel = fmt.Sprintf("GPU  %.0f%%", gpu)
		} else if m.hasSizes && m.totalGiB > 0 {
			leftLabel = fmt.Sprintf(tr(i18n.KeyUiOverview60Fbf800c6), m.usedGiB, m.totalGiB)
		}
		rightLabel := tr(i18n.KeyUiOverview606b2679e7)
		if hasRx && hasTx && (rx > 0 || tx > 0) {
			fmtRate := func(kbps float64) string {
				if kbps >= 1024 {
					return fmt.Sprintf("%.1f MB/s", kbps/1024)
				}
				return fmt.Sprintf("%.0f KB/s", kbps)
			}
			rightLabel = "↓ " + fmtRate(rx) + "  ↑ " + fmtRate(tx)
		} else if m.hasSizes && m.totalGiB > 0 && hasGPU && gpu >= 0 {
			rightLabel = fmt.Sprintf("%.1f / %.0f GB", m.usedGiB, m.totalGiB)
		}
		label60(leftLabel, x+44, textTop, 13, t.text, 500, w*0.44)
		rightLabel60(rightLabel, x+w*0.45, textTop, w*0.55-16, 12, t.secondary, false)
	case "device":
		devices := a.wirelessBatteries()
		m := a.widgetSystemMetrics()
		icon := "headphones"
		name := tr(i18n.KeyUiOverview60Abe4148d)
		pct := float64(0)
		known := false
		ink := t.muted
		rightText := tr(i18n.KeyUiOverview60D929a14b)
		if len(devices) > 0 {
			device := devices[0]
			name = device.name
			if device.kind == "mouse" {
				icon = "mouse"
			}
			if device.known {
				known = true
				pct = device.percent
				ink = t.green
				if device.percent < 20 {
					ink = t.orange
				}
			}
		} else if m.hasBattery && m.battery >= 0 {
			icon = "battery_full"
			name = boolText(m.power, tr(i18n.KeyUiOverview60E58e24a3), tr(i18n.KeyUiOverview607a8325cb))
			known = true
			pct = m.battery
			ink = t.green
			if m.battery < 20 {
				ink = t.orange
			}
		}
		devBtn := ui.ButtonBase().Key("overview-device-row").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiOverview602f9d700b))
		devBtn.OnClick(func() { a.openSettings(5) })
		icon60(icon, x+16, iconTop, 16, t.text).IgnoreInput(true)
		label60(name, x+44, textTop, 13, t.text, 400, w-128).IgnoreInput(true)
		if known {
			ring60(x+w-34, y+(h-18)/2, 18, 2.2, pct/100, ink, t.inset)
			rightLabel60(fmt.Sprintf("%.0f%%", pct), x+w-88, textTop, 46, 13, ink, true).IgnoreInput(true)
		} else {
			rightLabel60(rightText, x+w-96, textTop, 80, 12, t.blue, false).IgnoreInput(true)
		}
	}
}

func weatherLabel60(weather map[string]any) string {
	code, _ := stateFloat(weather, "code")
	switch {
	case code == 0:
		return tr(i18n.KeyWidgetWeatherSunny)
	case code >= 1 && code <= 3:
		return tr(i18n.KeyWidgetWeatherCloudy)
	case code == 45 || code == 48:
		return tr(i18n.KeyWidgetWeatherFoggy)
	case code >= 51 && code <= 67:
		return tr(i18n.KeyUiOverview60690a2e1a)
	case code >= 71 && code <= 77:
		return tr(i18n.KeyUiOverview60Feb98917)
	case code >= 80 && code <= 86:
		return tr(i18n.KeyWidgetWeatherShowers)
	case code >= 95 && code <= 99:
		return tr(i18n.KeyWidgetWeatherThunderstorm)
	}
	return tr(i18n.KeyUiOverview607f083d67)
}

func (a *App) layoutEditor60(t *tokens60, w, h float32) {
	const width float32 = 480
	height := min(float32(550), h-32)
	listH := height - 155
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep a.layoutEdit60 in a *ui.Signal and pass it
	dialogBaseCompat(&a.layoutEdit60, a.requestRebuild, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .30)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(width)).Style(style.Height(height))
		modalSurface60(&panel, t)
		panel.Children(func() {
			heading60(tr(i18n.KeyUiOverview6099555c2f), 26, 22, 20, t.text, 300)
			label60(tr(i18n.KeyUiOverview60D13f45fc), 26, 54, 12, t.secondary, 400, 400)
			options := a.overviewOptions60()
			// TODO(mygo 1.0): .Height(listH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.ScrollView().Key("overview-visibility-list").Style(style.Position(style.Absolute), style.Left(24), style.Top(80), style.Width(width-48), style.Height(listH)).Children(func() {
				// TODO(mygo 1.0): .Height(float32(len(options)) * 42) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Width(style.Fill), style.Height(float32(len(options))*42)).Children(func() {
					for i, key := range options {
						rowY := float32(i) * 42
						label := overviewLabel60(key)
						label60(label, 6, rowY+10, 13, t.text, 400, 322)
						on := containsString(a.layoutDraft60, key)
						// TODO(mygo 1.0): toggle60 no longer takes a context: give the key to the element it makes with .Key
						toggle60(t, width-104, rowY+6, on, func() {
							if on {
								a.layoutDraft60 = removeString(a.layoutDraft60, key)
							} else {
								a.layoutDraft60 = append(a.layoutDraft60, key)
							}
						}).Label(tr(i18n.KeyWidgetShortcutDisplay) + label).Role(ui.RoleCheckBox).Checked(on)
					}
				})
			})
			footer := height - 58
			Button60(t, tr(i18n.KeyUiCoui20A191935b), 26, footer, 100, 36, tr(i18n.KeyUiCoui20A191935b), "", 1, true, func() {
				a.layoutDraft60 = append([]string{}, defaultCards60...)
			})
			Button60(t, tr(i18n.KeyUiBackupPanel4d0b4688), 260, footer, 88, 36, tr(i18n.KeyUiBackupPanel4d0b4688), "", 1, true, func() { a.layoutEdit60 = false })
			Button60(t, tr(i18n.KeyUiCalendarSyncFadf24db), 358, footer, 96, 36, tr(i18n.KeyUiCalendarSyncFadf24db), "", 0, true, func() {
				saved := make([]string, 0, len(a.layoutDraft60))
				for _, key := range options {
					if containsString(a.layoutDraft60, key) {
						saved = append(saved, key)
					}
				}
				for _, key := range a.layout.OverviewCards {
					if prefs.ValidPluginKey(key) && !containsString(options, key) {
						saved = append(saved, key)
					}
				}
				a.layout.OverviewCards = saved
				a.saveCenterLayout60()
				a.layoutEdit60 = false
			})
		})
	})
}

func removeString(items []string, value string) []string {
	out := []string{}
	for _, item := range items {
		if item != value {
			out = append(out, item)
		}
	}
	return out
}
