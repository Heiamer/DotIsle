package ui

import (
	"cmp"
	"fmt"
	"maps"
	"math"
	"slices"
	"strings"
	"time"

	"dotisle/settings/themes"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	quotaViewNow     = 0
	quotaViewSources = 1
	quotaViewTrend   = 2
)

func (a *App) quota20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	state, settings := a.quotaState60()
	const tabH float32 = 38
	left := x
	for _, tab := range []struct {
		view int
		name string
	}{{quotaViewNow, "剩余额度"}, {quotaViewTrend, "用量趋势"}, {quotaViewSources, "来源与接入"}} {
		tabW := textWidth60(tab.name, 13) + 28
		tabItem60(&t, fmt.Sprintf("quota-view-%d", tab.view), tab.name, tab.name, left, y, tabW, tabH, a.quotaSubPage60 == tab.view, func() {
			a.quotaSubPage60, a.quotaRemove60 = tab.view, ""
			ensureScroll(&a.Scroll[PageQuota60]).ScrollTo(0, 0)
		})
		left += tabW + 4
	}
	rule60(&t, x, y+tabH-1, w)
	y += tabH + themes.SpaceLG60

	switch a.quotaSubPage60 {
	case quotaViewSources:
		return a.quotaSourcesView60(&t, state, settings, x, y, w)
	case quotaViewTrend:
		return a.quotaTrendView60(&t, state, x, y, w)
	}
	return a.quotaNowView60(&t, state, settings, x, y, w)
}

func (a *App) quotaNowView60(t *tokens60, state, settings map[string]any, x, y, w float32) float32 {
	const gap = themes.CardGap60
	waiting := a.quotaWaitingSessions60()
	if waiting {
		y = a.quotaSessions60(t, x, y, w) + gap
	}
	readings := quotaReadings60(state)
	if len(readings) == 0 {
		y = a.quotaEmpty60(t, state, settings, x, y, w) + gap
	} else {
		y = a.quotaCards60(t, settings, readings, x, y, w)
	}
	if !waiting {
		y = a.quotaSessions60(t, x, y, w)
	}
	return y
}

func (a *App) quotaWaitingSessions60() bool {
	raw, _ := a.State["aiSessions"].(map[string]any)
	settings, _ := raw["settings"].(map[string]any)
	return settings["enabled"] == true && slices.ContainsFunc(quotaList60(raw, "sessions"), func(session map[string]any) bool {
		return session["canApprove"] == true || session["status"] == "waiting_approval"
	})
}

func (a *App) quotaEmpty60(t *tokens60, state, settings map[string]any, x, y, w float32) float32 {
	const h float32 = 200
	detected, _ := state["detectedTools"].(map[string]any)
	var found []string
	overrides := map[string]any{"enabled": true}
	for _, tool := range quotaTools60 {
		if info, _ := detected[tool.id].(map[string]any); info["installed"] == true {
			found = append(found, tool.name)
			overrides[tool.id] = true
		}
	}
	card60(t, x, y, w, h, themes.RadiusCard60)
	title, detail := "还没有额度来源", "读取本机已登录的 AI 工具，或添加密钥、中转站等来源。"
	switch {
	case state["pending"] == true:
		title, detail = "正在读取额度…", "通常需要几秒钟。"
	case len(found) > 0:
		title, detail = "在这台电脑上找到了 "+strings.Join(found, "、"), "可以直接读取它们的剩余额度，不需要填写密钥。"
	}
	centered60(title, x+20, y+40, w-40, 26, 16, t.text, 600)
	centered60(detail, x+20, y+72, w-40, 20, 13, t.secondary, 400)
	add := func(left float32, kind int) {
		Button60(t, "选择来源", left, y+120, 120, 36, "选择来源", "", kind, true, func() { a.quotaSubPage60 = quotaViewSources }).Label("选择来源")
	}
	if len(found) == 0 {
		add(x+w/2-60, ButtonKindPrimary)
		return y + h
	}
	Button60(t, "开始读取", x+w/2-126, y+120, 120, 36, "开始读取", "bolt", ButtonKindPrimary, a.Connected, func() {
		a.sendQuotaConfig60(settings, overrides)
		a.command("aiQuotaRefresh", nil)
	}).Label("开始读取")
	add(x+w/2+6, ButtonKindSecondary)
	return y + h
}

// quotaLine is one limit of a source; percent is negative when it has none.
type quotaLine struct {
	label, value string
	percent      float64
	resetAt      int64
	low          float64
}

func quotaLines60(reading, settings map[string]any) []quotaLine {
	limit := func(key string, fallback float64) float64 {
		if v, ok := stateFloat(settings, key); ok {
			return v
		}
		return fallback
	}
	short, weekly := limit("fiveHour", 20), limit("weekly", 10)
	var out []quotaLine
	measured := false
	for _, metric := range quotaList60(reading, "metrics") {
		line := quotaLine{label: quotaShortMetricLabel60(stateString(metric, "额度", "label")), value: stateString(metric, "—", "value"), percent: -1, low: short}
		if strings.Contains(line.label, "周") {
			line.low = weekly
		}
		if v, ok := stateFloat(metric, "remaining"); ok {
			line.percent = clampF64(v, 0, 100)
		} else if token, ok := metric["tokenQuota"].(map[string]any); ok {
			left, _ := stateFloat(token, "remaining")
			if total, _ := stateFloat(token, "total"); total > 0 {
				line.percent = clampF64(left/total*100, 0, 100)
			}
		}
		if at, ok := stateFloat(metric, "resetAt"); ok {
			line.resetAt = int64(at)
		}
		measured = measured || line.percent >= 0
		out = append(out, line)
	}
	if !measured {
		for _, window := range []struct {
			key, label string
			low        float64
		}{{"fiveHour", "5 小时", short}, {"weekly", "每周", weekly}} {
			if v, ok := stateFloat(reading, window.key); ok && v >= 0 {
				out = append(out, quotaLine{label: window.label, percent: clampF64(v, 0, 100), low: window.low})
			}
		}
	}
	return out
}

// quotaUrgency sorts what needs attention first: failures, then the least left.
func quotaUrgency60(reading, settings map[string]any) float64 {
	if quotaNeedsAuth60(stateString(reading, "", "status")) {
		return -1
	}
	least := 101.0
	for _, line := range quotaLines60(reading, settings) {
		if line.percent >= 0 {
			least = min(least, line.percent)
		}
	}
	return least
}

func (a *App) quotaCards60(t *tokens60, settings map[string]any, readings []map[string]any, x, y, w float32) float32 {
	const gap, headH, lineH = themes.CardGap60, float32(54), float32(62)
	readings = slices.Clone(readings)
	slices.SortStableFunc(readings, func(a, b map[string]any) int {
		return cmp.Compare(quotaUrgency60(a, settings), quotaUrgency60(b, settings))
	})
	cols := 1
	if w >= 640 {
		cols = 2
	}
	cardW := (w - gap*float32(cols-1)) / float32(cols)
	for row := range slices.Chunk(readings, cols) {
		lines := 1
		for _, reading := range row {
			lines = max(lines, len(quotaLines60(reading, settings)))
		}
		h := headH + float32(lines)*lineH + 8
		for i, reading := range row {
			a.quotaCard60(t, reading, settings, x+float32(i)*(cardW+gap), y, cardW, h, headH, lineH)
		}
		y += h + gap
	}
	return y
}

func (a *App) quotaCard60(t *tokens60, reading, settings map[string]any, x, y, w, h, headH, lineH float32) {
	const pad = themes.CardPad60
	provider := stateString(reading, "", "provider")
	name, status := stateString(reading, "AI 来源", "name"), stateString(reading, "", "status")
	card60(t, x, y, w, h, themes.RadiusCard60)
	quotaLogo(t.dark, x+pad, y+15, 24, provider)
	heading60(name, x+pad+34, y+17, 14, t.text, w-2*pad-34-130)
	if plan := stateString(reading, "", "plan"); plan != "" {
		rightLabel60(plan, x+w-pad-126, y+18, 126, 12, t.muted, false)
	}
	lines := quotaLines60(reading, settings)
	if quotaNeedsAuth60(status) || len(lines) == 0 {
		failed := quotaNeedsAuth60(status)
		if status == "" {
			status = "还没有读到额度"
		}
		label60(status, x+pad, y+headH+8, 13, boolColor(failed, t.red, t.secondary), 400, w-2*pad-96)
		Button60(t, "quota-fix-"+provider, x+w-pad-84, y+headH+2, 84, 30, boolText(failed, "去处理", "重新读取"), "", ButtonKindSecondary, failed || a.Connected, func() {
			if failed {
				a.quotaSubPage60 = quotaViewSources
				return
			}
			a.command("aiQuotaRefresh", map[string]any{"provider": provider})
		}).Label(boolText(failed, "处理 ", "重新读取 ") + name)
		return
	}
	now := time.Now().Unix()
	for i, line := range lines {
		top := y + headH + float32(i)*lineH
		label60(line.label, x+pad, top, 12.5, t.secondary, 400, w*.5)
		if line.percent < 0 {
			rightLabel60(line.value, x+w*.5, top-2, w*.5-pad, 14, t.text, true)
			continue
		}
		ink := t.blue
		if line.percent <= line.low {
			ink = t.red
		} else if line.percent <= line.low*2 {
			ink = t.orange
		}
		rightLabel60(fmt.Sprintf("剩 %.0f%%", math.Floor(line.percent)), x+w-pad-90, top-2, 90, 14, boolColor(ink == t.blue, t.text, ink), true)
		barW := w - 2*pad
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+pad), style.Top(top+22), style.Width(barW), style.Height(6), style.Radius(3), style.Background(Col(t.control))).IgnoreInput(true)
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+pad), style.Top(top+22), style.Width(max(6, barW*float32(line.percent/100))), style.Height(6), style.Radius(3), style.Background(Col(ink))).IgnoreInput(true)
		if text := quotaResetText60(line.resetAt, now); text != "" {
			label60(text, x+pad, top+31, 12, t.muted, 400, barW)
		}
	}
}

func quotaResetText60(at, now int64) string {
	left := at - now
	switch {
	case left <= 0:
		return ""
	case left < 3600:
		return fmt.Sprintf("%d 分钟后重置 · %s", max(1, left/60), quotaFormatResetShort60(at, now))
	case left < 86400:
		return fmt.Sprintf("%d 小时 %d 分后重置 · %s", left/3600, left%3600/60, quotaFormatResetShort60(at, now))
	}
	return fmt.Sprintf("%d 天 %d 小时后重置 · %s", left/86400, left%86400/3600, quotaFormatResetShort60(at, now))
}

// quotaTrendView60 is the draggable timeline of past use and coming resets.
func (a *App) quotaTrendView60(t *tokens60, state map[string]any, x, y, w float32) float32 {
	var readings []map[string]any
	for _, reading := range quotaReadings60(state) {
		var metrics []any
		for _, metric := range quotaList60(reading, "metrics") {
			if _, ok := stateFloat(metric, "remaining"); ok {
				metrics = append(metrics, metric)
			}
		}
		if len(metrics) > 0 {
			reading = maps.Clone(reading)
			reading["metrics"] = metrics
			readings = append(readings, reading)
		}
	}
	if len(readings) == 0 {
		EmptyState60(t, "gauge", "还没有用量记录", "读取到额度后，这里会显示消耗和重置时间。", x, y, w, 212, "选择来源", func() { a.quotaSubPage60 = quotaViewSources })
		return y + 212
	}
	if !a.quotaSpanPicked60 {
		a.quotaSpan60 = 2
	}
	segmented60(t, []string{"1 小时", "1 天", "7 天", "30 天"}, x, y, 260, 32, a.quotaSpan60, func(i int) {
		a.quotaSpan60, a.quotaSpanPicked60, a.quotaOffsetSec60 = i, true, 0
	})
	if a.quotaOffsetSec60 != 0 {
		Button60(t, "时间轴回到现在", x+272, y, 84, 32, "回到现在", "", ButtonKindSecondary, true, func() { a.quotaOffsetSec60 = 0 }).Label("回到现在")
	}
	return a.quotaTimelineBoard60(t, readings, quotaHistoryFromState60(state), x, y+46, w)
}
