// B — DotIsle 1.0 overview: layered music card, live screen-time chart,
// today's todos, focus timer and the dynamic seven-column calendar.
package ui

import (
	"fmt"
	"math"
	"path/filepath"
	"time"

	"dotisle/settings/prefs"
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

func containsString(items []string, value string) bool {
	for _, item := range items {
		if item == value {
			return true
		}
	}
	return false
}

func (a *App) saveCenterLayout60() {
	if a.Data == "" || a.PrefsReadOnly {
		return
	}
	if prefs.IsCorrupt(filepath.Join(a.Data, "settings.json")) || prefs.IsCorrupt(filepath.Join(a.Data, "center-layout.json")) {
		return
	}
	if err := prefs.SaveCenterLayout(filepath.Join(a.Data, "center-layout.json"), a.layout); err != nil {
		a.pushToast("布局保存失败：" + err.Error())
	}
}

func boolText(cond bool, a, b string) string {
	if cond {
		return a
	}
	return b
}

// ---------------------------------------------------------------------------
// Music

func (a *App) musicStatus60() (string, string) {
	if !a.hasTrack() {
		return "等待播放器", "岛上无歌曲"
	}
	if a.playing() {
		return "正在播放", "岛上播放中"
	}
	return "已暂停", "岛上已暂停"
}

// overviewSeekbar60 uses the shared slider gesture (click, drag preview and one
// release commit) while preserving the B card's 4 DIP rail geometry. Disabled
// bars fall back to a plain box with no input and no pointer affordance.
func (a *App) overviewSeekbar60(t *tokens60, x, y, w, h float32, fraction float64, enabled bool, onCommit func(float64)) {
	control := sliderControl(&a.Palette, "概览播放进度", x, y, w, h, fraction, enabled, onCommit,
		func(_ *Palette, w, h float32, fracSig *ui.Signal[float64], _ *ui.Signal[bool], enabled bool) {
			railX, railW := float32(4), w-8
			railY := (h - 4) / 2
			var track, fill style.Color
			if enabled {
				track, fill = Col(t.inset), Col(t.blue)
			} else {
				track, fill = AlphaCol(t.muted, .22), AlphaCol(t.muted, .40)
			}
			readFrac := func() float32 {
				if fracSig == nil {
					return 0
				}
				return float32(clamp01(fracSig.Get()))
			}
			ui.Box().Style(style.Position(style.Absolute), style.Left(railX), style.Top(railY), style.Width(railW), style.Height(4), style.Radius(2), style.Background(track)).IgnoreInput(true)
			ui.Box().Style(
				style.Position(style.Absolute), style.Left(railX), style.Top(railY),
				style.Width(func() float32 { return railW * readFrac() }),
				style.Height(4), style.Radius(2), style.Background(fill),
			).IgnoreInput(true)
			if enabled {
				knob := ui.Box().Style(
					style.Position(style.Absolute),
					style.Left(func() float32 { return railX + readFrac()*(railW-10) }),
					style.Top((h-10)/2), style.Width(10), style.Height(10), style.Radius(5), style.Background(Col(t.onBlue)),
				).IgnoreInput(true)
				knob.Style(style.BorderWidth(1), style.BorderColor(Col(t.blue)))
				if !t.dark && !t.highContrast {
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
			text = fmt.Sprintf("%.0f 分", maxMs*float64(frac)/60000)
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
		return "0 分钟"
	}
	if ms < 60000 {
		return "不到 1 分钟"
	}
	minutes := int(math.Round(ms / 60000))
	if minutes >= 60 {
		if minutes%60 == 0 {
			return fmt.Sprintf("%d 小时", minutes/60)
		}
		return fmt.Sprintf("%d 小时 %d 分", minutes/60, minutes%60)
	}
	return fmt.Sprintf("%d 分钟", minutes)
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

// todoCheck60 is the round check in front of a todo; the one being timed is
// drawn as a dot.
func (a *App) todoCheck60(t *tokens60, todo goTodo, x, y float32, done, active bool) {
	const size float32 = 16
	check := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(size), style.Height(size), style.Radius(size/2), style.Cursor(style.CursorPointer)).Label("完成：" + todo.Title)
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
		rightLabel60("内存  "+ram, x+w/2, textTop, w/2-16, 13, t.text, false)
	case "weather":
		weather, _ := a.State["weather"].(map[string]any)
		city := stateString(weather, "", "city")
		temp, tok := stateFloat(weather, "temperature")
		edit := ui.ButtonBase().Key("overview-weather-city").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Cursor(style.CursorPointer)).Label("设置天气城市").Disabled(!a.Connected)
		// TODO(mygo 1.0): this handler changes a.cityPromptAsked, a.cityPrompt, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
		edit.OnClick(func() {
			a.cityPromptAsked = true
			a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		})
		icon60("light_mode", x+16, iconTop, 16, t.orange)
		if city == "" || !tok {
			label, action := "当地天气", "设置城市"
			if configured := a.configuredWeatherCity(); configured != "" {
				label, action = configured+" · 更新中", "更改城市"
				if stateString(weather, "", "error") != "" {
					label, action = "天气获取失败", "重新设置"
				}
			}
			label60(label, x+44, textTop, 13, t.secondary, 400, w-122).IgnoreInput(true)
			rightLabel60(action, x+w-100, textTop, 84, 12, t.blue, false).IgnoreInput(true)
			return
		}
		label60(fmt.Sprintf("%s %d° %s", city, int(math.Round(temp)), weatherLabel60(weather)), x+44, textTop, 13, t.text, 400, w-122).IgnoreInput(true)
		high, hok := stateFloat(weather, "high")
		low, lok := stateFloat(weather, "low")
		right := "实时"
		if hok && lok {
			right = fmt.Sprintf("%d° / %d°", int(math.Round(high)), int(math.Round(low)))
		}
		if stateBool(weather, "stale") {
			right = "待更新"
		}
		rightLabel60(right, x+w-92, textTop+1, 76, 12, t.secondary, false).IgnoreInput(true)
	case "hardware":
		// 第二行：GPU / 实时网络或内存用量，保持纯正硬件监控信息
		raw, _ := a.State["systemMetrics"].(map[string]any)
		gpu, hasGPU := stateFloat(raw, "gpuPercent")
		rx, hasRx := stateFloat(raw, "rxKiB")
		tx, hasTx := stateFloat(raw, "txKiB")
		m := a.widgetSystemMetrics()
		hwIcon := "ram"
		leftLabel := "GPU  —"
		if hasGPU && gpu >= 0 {
			hwIcon = "gauge"
			leftLabel = fmt.Sprintf("GPU  %.0f%%", gpu)
		} else if m.hasSizes && m.totalGiB > 0 {
			hwIcon = "ram"
			leftLabel = fmt.Sprintf("内存  %.1f / %.0f GB", m.usedGiB, m.totalGiB)
		}
		icon60(hwIcon, x+16, iconTop, 16, t.green)
		rightLabel := "运行平稳"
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
		name := "未连接无线外设"
		pct := float64(0)
		known := false
		ink := t.muted
		rightText := "外设设置"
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
			icon = boolText(m.power, "bolt", "battery")
			name = boolText(m.power, "本机电源（充电中）", "本机电池")
			known = true
			pct = m.battery
			ink = t.green
			if m.battery < 20 {
				ink = t.orange
			}
		}
		devBtn := ui.ButtonBase().Key("overview-device-row").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Cursor(style.CursorPointer)).Label("蓝牙与外设设置")
		devBtn.OnClick(func() { a.openSettings(5) })
		iconCol := t.text
		if known {
			iconCol = ink
		}
		icon60(icon, x+16, iconTop, 16, iconCol).IgnoreInput(true)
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
		return "晴朗"
	case code >= 1 && code <= 3:
		return "多云"
	case code == 45 || code == 48:
		return "有雾"
	case code >= 51 && code <= 67:
		return "有雨"
	case code >= 71 && code <= 77:
		return "有雪"
	case code >= 80 && code <= 86:
		return "阵雨"
	case code >= 95 && code <= 99:
		return "雷雨"
	}
	return "天气更新中"
}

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
		out = append(out, wirelessBattery{id, stateString(v, "无线设备", "name"), stateString(v, "device", "kind"), percent, known})
	}
	return out
}
