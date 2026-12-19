package ui

import (
	"fmt"
	"strings"
	"time"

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

func (a *App) overviewWidget(c *ui.Context, r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	kind := strings.TrimPrefix(r.key, "widget:")
	src := a.overviewWidgetSource(kind)
	config := src.config
	if config == nil {
		config = map[string]any{}
	}
	data := src.data
	if overviewConfigurable(kind) {
		IconButton(c, p, "设置"+overviewName(r.key), r.x+r.w-50, r.y+10, 32, 32, "more_horiz", false, true, func() { a.openOverviewEditor(kind) })
	}
	x, y, w := r.x+20, r.y+54, r.w-40
	empty := func(title, detail, action string) {
		Label(c, title, x, y+25, 17, s.OnSurface, true, w)
		Label(c, detail, x, y+64, 11, s.OnSurfaceVariant, false, w)
		if action != "" {
			widgetTextAction(c, p, "设置"+overviewName(r.key)+"内容", action, x, r.y+r.h-44, w, func() { a.openOverviewEditor(kind) })
		}
	}
	value := func(text, detail string) {
		Label(c, text, x, y+8, 42, s.OnSurface, true, w)
		Label(c, detail, x, y+66, 12, s.OnSurfaceVariant, false, w)
	}
	switch kind {
	case "schedule":
		a.scheduleCard(c, config, x, y, w, r.h-70, false)
		if stateString(config, "", "deadline") == "" {
			widgetTextAction(c, p, "设置日程时间", "设置日期与时间", x, r.y+r.h-44, w, func() { a.openOverviewEditor("schedule") })
		}
	case "screenTime":
		a.screenTimeCard(c, x, y, w, r.h-70, false)
	case "calendar":
		now := time.Now()
		c.After(time.Minute)
		weekdayName := []string{"周日", "周一", "周二", "周三", "周四", "周五", "周六"}[now.Weekday()]
		Label(c, now.Format("2006年1月"), x, y-2, 15, s.OnSurface, true, w-70)
		cardBadge(c, &a.Palette, weekdayName, x+w-52, y-4, 52, true)
		cell := w / 7
		for i, name := range []string{"一", "二", "三", "四", "五", "六", "日"} {
			fg := s.OnSurfaceVariant
			if i >= 5 {
				fg = mix(s.OnSurfaceVariant, s.Primary, 0.25)
			}
			CenteredText(c, name, x+float32(i)*cell, y+25, cell, 18, 10, fg, i >= 5)
		}
		ui.Box(c).Absolute().Left(x + 2).Top(y + 45).Width(w - 4).Height(1).Background(AlphaCol(s.OnSurface, 0.06)).IgnoreInput(true)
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
				ui.Box(c).Absolute().Left(xx + (cell-26)/2).Top(yy - 2).Width(26).Height(26).Radius(13).Background(haloCol).IgnoreInput(true)
				ui.Box(c).Absolute().Left(xx + (cell-20)/2).Top(yy + 1).Width(20).Height(20).Radius(10).Background(Col(dotCol)).IgnoreInput(true)
			}
			CenteredText(c, itoa(day), xx, yy, cell, 22, 11, fg, day == now.Day())
		}
		return
	case "system":
		m := a.widgetSystemMetrics()
		for i, entry := range []struct {
			name      string
			amount    float64
			available bool
		}{{"CPU", m.cpu, m.hasCPU}, {"内存", m.memory, m.hasMemory}} {
			text := "暂时无读数"
			if entry.available {
				text = fmt.Sprintf("%.0f%%", entry.amount)
			}
			tw := (w - 12) / 2
			xx := x + float32(i)*(tw+12)
			if i == 1 {
				ui.Box(c).Absolute().Left(xx - 6).Top(y + 4).Width(1).Height(120).Background(AlphaCol(s.OnSurface, .07)).IgnoreInput(true)
			}
			Label(c, entry.name, xx, y+4, 12, s.OnSurfaceVariant, false, tw-8)
			if !entry.available {
				text = "—"
			}
			Label(c, text, xx, y+36, 32, s.OnSurface, true, tw-8)
			if entry.available {
				progressLine(c, p, xx, y+100, tw-12, entry.amount/100)
			} else {
				Label(c, "等待读数", xx, y+96, 10, s.OnSurfaceVariant, false, tw-8)
			}
		}
	case "battery":
		raw, _ := a.State["systemMetrics"].(map[string]any)
		if percent, ok := stateFloat(raw, "batteryPercent"); ok && percent >= 0 && percent <= 100 {
			status := "正在使用电池"
			if stateBool(raw, "externalPower") {
				status = "已连接电源"
			}
			value(fmt.Sprintf("%.0f%%", percent), status)
			progressLine(c, p, x, y+112, w, percent/100)
		} else {
			empty("未检测到电池", "等待设备提供电量读数", "")
		}
	case "today":
		for i, entry := range []struct {
			count int
			label string
		}{{a.pendingTodos(), "待办事项"}, {a.runningTimers(), "运行中计时"}} {
			tw := (w - 12) / 2
			xx := x + float32(i)*(tw+12)
			Label(c, itoa(entry.count), xx, y+15, 42, s.Primary, true, tw-12)
			Label(c, entry.label, xx+2, y+80, 11, s.OnSurfaceVariant, false, tw-12)
		}
		widgetTextAction(c, p, "今日安排打开待办", "查看待办事项", x, r.y+r.h-44, w, func() { a.navigate(PageTodos) })
		return
	case "focusStats":
		root, _ := a.State["widgetData"].(map[string]any)
		stats, _ := root["focusStats"].(map[string]any)
		if ms, ok := stateFloat(stats, "todayMs"); ok {
			Label(c, itoa(int(ms/60000)), x, y, 36, s.OnSurface, true, w)
			Label(c, "今日专注 · 分钟", x, y+48, 11, s.OnSurfaceVariant, false, w)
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
				ui.Box(c).Absolute().Left(x + float32(i)*(barW+6)).Top(y + 115 - barH).Width(barW).Height(barH).Radius(3).Background(Col(mix(s.High, s.Primary, .3+.7*clamp01(v/maximum)))).IgnoreInput(true)
			}
		} else {
			empty("暂无专注记录", "完成专注计时后在这里查看", "")
		}
	case "note":
		if text := stateString(config, "", "text"); text != "" {
			for i, line := range strings.Split(text, "\n") {
				if i == 4 {
					break
				}
				Label(c, line, x, y+float32(i)*28, 14, s.OnSurface, false, w)
			}
		} else {
			empty("还没有便签", "点击右上角写下内容", "编辑内容")
		}
	case "anniversary":
		date, days, err := calendarDateDistance(stateString(config, "", "date"), time.Now())
		if err != nil {
			empty("设置一个重要日期", "点击右上角选择日期", "设置日期")
		} else {
			detail := stateString(config, date.Format("2006-01-02"), "title")
			prefix := "还有 "
			if days < 0 {
				prefix = "已经 "
				days = -days
			}
			value(itoa(days)+" 天", prefix+detail)
			Label(c, date.Format("2006年1月2日"), x, y+107, 11, s.OnSurfaceVariant, false, w)
		}
	case "weather":
		if temperature, ok := stateFloat(data, "temperature"); ok {
			detail := stateString(data, "", "city")
			if stateBool(data, "stale") {
				detail += " · 数据待更新"
			}
			Label(c, detail, x, y-2, 14, s.OnSurface, true, w)
			Label(c, fmt.Sprintf("%.0f°", temperature), x-2, y+22, 52, s.OnSurface, false, w)
			high, hok := stateFloat(data, "high")
			low, lok := stateFloat(data, "low")
			if hok && lok {
				label := fmt.Sprintf("最高 %.0f° · 最低 %.0f°", high, low)
				if stateString(data, "", "dailyRangeKind") == "available-hourly-samples" {
					label = fmt.Sprintf("预报范围 %.0f°–%.0f°", low, high)
				}
				Label(c, label, x, y+115, 11, s.OnSurfaceVariant, false, w)
			}
		} else {
			draft := &a.inlineWeather
			if draft.text == "" {
				if configured := a.configuredWeatherCity(); configured != "" {
					draft.text = configured
				}
			}
			Label(c, "设置所在城市", x, y-2, 13, s.OnSurface, true, w-96)
			Label(c, "等待天气数据", x+w-88, y, 11, s.OnSurfaceVariant, false, 88)
			saveW := float32(64)
			inputW := max(float32(100), w-saveW-8)
			const inputH float32 = 34
			inputY := y + 24
			ui.Box(c).Absolute().Left(x).Top(inputY).Width(inputW).Height(inputH).Radius(8).
				Background(Col(s.High)).Border(1, Col(s.OutlineVariant)).IgnoreInput(true)
			input := ui.TextInputBase(c.Key("inline-weather-city-input"), &draft.text).Absolute().
				Left(x+10).Top(inputY+6).Width(inputW-20).Height(22).FixedLineHeight(22).
				Font(textFamily("城市")).FontSize(13).Placeholder("例如 上海 / Beijing").
				TextColor(Col(s.OnSurface)).Background(ui.Transparent).Border(0, ui.Transparent).
				MaxLength(64).Label("天气城市 · 例如 上海 / Beijing").Disabled(draft.saving)
			FieldOutline(c, x, inputY, inputW, inputH, 8, input.Focused() && !draft.saving, s.Primary)

			saveLabel := "保存"
			if draft.saving {
				saveLabel = "保存中…"
			}
			Button(c, p, "保存天气城市", x+inputW+8, inputY, saveW, inputH, saveLabel, "", false, !draft.saving && a.Connected, func() {
				a.saveCityDraft(draft)
			})

			locY := inputY + inputH + 10
			locLabel := "定位当前城市"
			if draft.locating {
				locLabel = "正在定位…"
			}
			Button(c, p, "定位天气城市", x, locY, 114, 30, locLabel, "", true, !draft.locating && !draft.saving, func() {
				a.requestWeatherLocation(draft)
			})

			hint := "按网络 IP 估算，不上传 GPS"
			hintCol := s.OnSurfaceVariant
			if msg := stateString(data, "", "error"); msg != "" && draft.error == "" {
				hint = msg
				hintCol = s.Error
			}
			if draft.location != "" {
				hint = "已定位：" + draft.location
			}
			if draft.error != "" {
				hint = draft.error
				hintCol = s.Error
			}
			Label(c, hint, x, locY+36, 11, hintCol, false, w)
		}
	case "storage":
		free, fok := stateFloat(data, "free")
		total, tok := stateFloat(data, "total")
		if fok && tok && total > 0 && free >= 0 && free <= total {
			value(fmt.Sprintf("%.0f GB", free/1e9), stateString(data, "", "drive")+" 可用 · 共 "+fmt.Sprintf("%.0f GB", total/1e9))
			progressLine(c, p, x, y+112, w, 1-free/total)
		} else {
			empty("暂无磁盘读数", "点击右上角选择磁盘", "选择磁盘")
		}
	case "worldClock":
		if clock := stateString(data, "", "clock"); clock != "" {
			value(clock, stateString(data, "", "date"))
			Label(c, stateString(config, stateString(data, "", "city"), "city"), x, y+107, 12, s.OnSurfaceVariant, false, w)
		} else {
			empty("等待世界时钟", "点击右上角选择城市", "选择城市")
		}
	case "launcher":
		target := stateString(config, "", "target")
		if target == "" {
			empty(stateString(config, "添加常用入口", "title"), "点击右上角设置目标", "设置目标")
			return
		}
		empty(stateString(config, "添加常用入口", "title"), target, "")
		Button(c, p, "打开概览快捷入口", x, r.y+r.h-46, w, 32, "打开", "", false, a.Connected, func() { a.command("widgetLaunch", map[string]any{"id": src.id}) })
		return
	}
}
