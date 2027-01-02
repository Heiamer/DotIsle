// AI 额度的用量时间轴与 AI 会话卡片；剩余额度与来源见 quota_now60.go、quota_sources60.go。
package ui

import (
	"fmt"
	"strings"
	"time"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type quotaTimelinePoint struct {
	at        int64
	provider  string
	label     string
	remaining float64
	resetAt   int64
}

func quotaSpanDurationSec60(span int) int64 {
	switch span {
	case 0:
		return 6 * 3600
	case 1:
		return 24 * 3600
	case 3:
		return 30 * 24 * 3600
	default:
		return 7 * 24 * 3600
	}
}

func quotaSpanLabel60(span int) string {
	switch span {
	case 0:
		return "近 6 小时"
	case 1:
		return "近 24 小时"
	case 3:
		return "近 30 天"
	default:
		return "近 7 天"
	}
}

func quotaFormatResetCountdown60(resetAt int64, now int64) string {
	if resetAt <= now {
		return ""
	}
	diff := resetAt - now
	if diff >= 86400 {
		days := diff / 86400
		hours := (diff % 86400) / 3600
		if hours > 0 {
			return fmt.Sprintf("%d 天 %d 小时", days, hours)
		}
		return fmt.Sprintf("%d 天", days)
	}
	if diff >= 3600 {
		hours := diff / 3600
		mins := (diff % 3600) / 60
		if mins > 0 {
			return fmt.Sprintf("%d 小时 %d 分", hours, mins)
		}
		return fmt.Sprintf("%d 小时", hours)
	}
	return fmt.Sprintf("%d 分钟", max(1, int(diff/60)))
}

// quotaFormatResetShort60 根据与当前日期的关系格式化简明重置时刻（当天显示 今日 21:24，跨天显示 01/03 11:57）。
func quotaFormatResetShort60(resetAt int64, nowSec int64) string {
	if resetAt <= 0 {
		return ""
	}
	rt := time.Unix(resetAt, 0)
	nt := time.Unix(nowSec, 0)
	if rt.Year() == nt.Year() && rt.YearDay() == nt.YearDay() {
		return "今日 " + rt.Format("15:04")
	}
	if rt.Year() == nt.Year() {
		return rt.Format("01/02 15:04")
	}
	return rt.Format("2006/01/02 15:04")
}

// quotaShortMetricLabel60 将过长的模型分组名精简为清晰紧凑的中文轨道名，避免左侧信息槽截断。
func quotaShortMetricLabel60(raw string) string {
	s := strings.ReplaceAll(raw, "Gemini Models", "Gemini")
	s = strings.ReplaceAll(s, "Claude and GPT models", "Claude & GPT")
	s = strings.ReplaceAll(s, " · 5 小时", " · 5小时")
	return s
}

func quotaShortPinLabel60(label string) string {
	r := []rune(strings.TrimSpace(label))
	if len(r) > 10 {
		return string(r[:9]) + "…"
	}
	return string(r)
}

func quotaHistoryFromState60(state map[string]any) []quotaTimelinePoint {
	raw, _ := state["history"].([]any)
	if len(raw) == 0 {
		return nil
	}
	out := make([]quotaTimelinePoint, 0, len(raw))
	for _, item := range raw {
		m, ok := item.(map[string]any)
		if !ok {
			continue
		}
		atF, okAt := stateFloat(m, "at")
		remF, okRem := stateFloat(m, "remaining")
		if !okAt || !okRem {
			continue
		}
		resetF, _ := stateFloat(m, "resetAt")
		out = append(out, quotaTimelinePoint{
			at:        int64(atF),
			provider:  stateString(m, "", "provider"),
			label:     stateString(m, "", "label"),
			remaining: clampF64(remF, 0, 100),
			resetAt:   int64(resetF),
		})
	}
	return out
}

func quotaProviderAccent60(t *tokens60, provider string) uint32 {
	switch strings.ToLower(provider) {
	case "antigravity":
		return 0x0EA5E9
	case "codex":
		return 0x2563EB
	case "cursor":
		return 0xD97706
	case "claude":
		return 0xEA580C
	default:
		return t.blue
	}
}

// quotaSeriesPalette60 为同一服务商下的多条模型额度曲线分配高区分度纯色。
var quotaSeriesPalette60 = [...]uint32{
	0x2563EB, 0x10B981, 0xF59E0B, 0x8B5CF6, 0xEC4899, 0x06B6D4,
}

type quotaMetricSeries60 struct {
	rawLabel   string
	shortLabel string
	remaining  float64
	resetAt    int64
	accent     uint32
	points     []quotaTimelinePoint
}

// quotaTimelineBoard60 以「3 联关键指标摘要 + 大画幅平滑面积折线图 + 重置倒计时排期」重构 AI 额度趋势看板。
func (a *App) quotaTimelineBoard60(t *tokens60, readings []map[string]any, history []quotaTimelinePoint, x, y, w float32) float32 {
	const gap = themes.CardGap60
	nowSec := time.Now().Unix()
	spanSec := quotaSpanDurationSec60(a.quotaSpan60)
	winStart := nowSec - spanSec
	winEnd := nowSec

	// 1. 汇总关键指标（最近重置、最低余量、轨道数与有效采样点数）
	var (
		nextResetAt    int64
		nextResetLabel string
		lowestRem      = 101.0
		lowestLabel    string
		trackCount     int
		sampleCount    int
	)
	for _, r := range readings {
		provider := stateString(r, "", "provider")
		provName := stateString(r, "AI 来源", "name")
		metrics, _ := r["metrics"].([]any)
		for _, item := range metrics {
			m, ok := item.(map[string]any)
			if !ok {
				continue
			}
			rem, hasRem := stateFloat(m, "remaining")
			if !hasRem {
				continue
			}
			trackCount++
			mLabel := stateString(m, "额度", "label")
			shortLabel := quotaShortMetricLabel60(mLabel)
			if rem < lowestRem {
				lowestRem = rem
				lowestLabel = provName + " · " + shortLabel
			}
			if rf, okR := stateFloat(m, "resetAt"); okR {
				rt := int64(rf)
				if rt > nowSec && (nextResetAt == 0 || rt < nextResetAt) {
					nextResetAt = rt
					nextResetLabel = provName + " · " + quotaFormatResetShort60(rt, nowSec)
				}
			}
			for _, hp := range history {
				if hp.provider == provider && hp.label == mLabel && hp.at >= winStart && hp.at <= winEnd {
					sampleCount++
				}
			}
		}
	}

	// 2. 顶部 3 联 KPI 摘要卡
	cursor := y
	const kpiH float32 = 82
	cols := 3
	if w < 640 {
		cols = 1
	}
	kpiW := (w - gap*float32(cols-1)) / float32(cols)

	resetVal := "暂无重置计划"
	resetSub := "当前来源未提供重置时间"
	resetTone := t.blue
	if nextResetAt > nowSec {
		resetVal = quotaFormatResetCountdown60(nextResetAt, nowSec)
		resetSub = nextResetLabel + " 重置"
	}

	lowVal := "—"
	lowSub := "等待读取剩余额度"
	lowTone := t.green
	if lowestRem <= 100 {
		lowVal = fmt.Sprintf("%.0f%%", lowestRem)
		lowSub = lowestLabel
		if lowestRem <= 15 {
			lowTone = t.red
		} else if lowestRem <= 35 {
			lowTone = t.orange
		}
	}

	sampleVal := fmt.Sprintf("%d 条轨道", trackCount)
	sampleSub := fmt.Sprintf("%s 共记录 %d 个采样点", quotaSpanLabel60(a.quotaSpan60), sampleCount)

	kpis := [3]struct {
		icon, title, val, sub string
		tone                  uint32
	}{
		{"timer", "最近即将重置", resetVal, resetSub, resetTone},
		{"gauge", "当前最低余量", lowVal, lowSub, lowTone},
		{"bolt", "趋势采样概览", sampleVal, sampleSub, t.focus},
	}
	for i, kpi := range kpis {
		kx := x + float32(i%cols)*(kpiW+gap)
		ky := cursor + float32(i/cols)*(kpiH+gap)
		card60(t, kx, ky, kpiW, kpiH, themes.RadiusCard60)
		iconTile60(t, kpi.icon, kx+14, ky+22, 38, kpi.tone)
		label60(kpi.title, kx+64, ky+11, 11.5, t.secondary, 500, kpiW-78).Style(style.Overflow(style.Clip))
		heading60(kpi.val, kx+64, ky+29, 18, boolColor(i == 1 && lowestRem <= 35, kpi.tone, t.text), kpiW-78)
		label60(kpi.sub, kx+64, ky+56, 11.5, t.muted, 400, kpiW-78).Style(style.Overflow(style.Clip))
	}
	cursor += float32((3+cols-1)/cols) * (kpiH + gap)

	// 3. 每个 AI 服务商一张大画幅「平滑面积折线趋势 + 重置倒计时」卡片
	for rIdx, r := range readings {
		provider := stateString(r, "", "provider")
		name := stateString(r, "AI 来源", "name")
		plan := stateString(r, "", "plan")
		baseAccent := quotaProviderAccent60(t, provider)
		metrics, _ := r["metrics"].([]any)
		var series []quotaMetricSeries60
		for mIdx, item := range metrics {
			m, ok := item.(map[string]any)
			if !ok {
				continue
			}
			rem, hasRem := stateFloat(m, "remaining")
			if !hasRem {
				continue
			}
			mLabel := stateString(m, "额度", "label")
			resetF, _ := stateFloat(m, "resetAt")
			acc := quotaSeriesPalette60[mIdx%len(quotaSeriesPalette60)]
			if mIdx == 0 {
				acc = baseAccent
			}
			pts := make([]quotaTimelinePoint, 0, 16)
			for _, hp := range history {
				if hp.provider == provider && hp.label == mLabel && hp.at >= winStart && hp.at <= winEnd {
					pts = append(pts, hp)
				}
			}
			series = append(series, quotaMetricSeries60{
				rawLabel:   mLabel,
				shortLabel: quotaShortMetricLabel60(mLabel),
				remaining:  clampF64(rem, 0, 100),
				resetAt:    int64(resetF),
				accent:     acc,
				points:     pts,
			})
		}
		if len(series) == 0 {
			continue
		}
		cursor = a.quotaProviderTrendCard60(t, rIdx, provider, name, plan, baseAccent, series, winStart, winEnd, nowSec, x, cursor, w) + gap
	}
	return cursor
}

func (a *App) quotaProviderTrendCard60(
	t *tokens60,
	rIdx int,
	provider, name, plan string,
	baseAccent uint32,
	series []quotaMetricSeries60,
	winStart, winEnd, nowSec int64,
	x, y, w float32,
) float32 {
	const (
		pad       float32 = themes.CardPad60
		headH     float32 = 52
		chartH    float32 = 188
		rowH      float32 = 46
		footPad   float32 = 10
		yAxisW    float32 = 42
		xAxisH    float32 = 24
		chartPadR float32 = 14
		chartPadT float32 = 16
	)

	// 汇总有明确重置时间的轨道，用于绘制「未来重置排期时间轴」
	type resetMilestone struct {
		label   string
		resetAt int64
		accent  uint32
	}
	var milestones []resetMilestone
	var maxResetAt int64
	for _, sr := range series {
		if sr.resetAt > nowSec {
			milestones = append(milestones, resetMilestone{sr.shortLabel, sr.resetAt, sr.accent})
			if sr.resetAt > maxResetAt {
				maxResetAt = sr.resetAt
			}
		}
	}
	resetRailH := float32(0)
	if len(milestones) > 0 {
		resetRailH = 62
	}

	totalH := headH + chartH + 10 + resetRailH + float32(len(series))*rowH + footPad
	card60(t, x, y, w, totalH, themes.RadiusCard60)

	// 卡片头部：服务商 Logo + 名称 + Plan 徽章 + 右侧曲线图例
	quotaLogo(t.dark, x+pad, y+14, 24, provider)
	heading60(name, x+pad+34, y+16, 15, t.text, 160)
	if plan != "" {
		px := x + pad + 34 + min(float32(130), textWidth60(name, 15)+10)
		chip60(t, plan, px, y+15, min(float32(110), badgeWidth60(plan)), 22, baseAccent, false)
	}
	lx := x + w - pad
	for i := len(series) - 1; i >= 0; i-- {
		sr := series[i]
		txt := fmt.Sprintf("%s %.0f%%", sr.shortLabel, sr.remaining)
		tw := textWidth60(txt, 11.5) + 16
		if lx-tw < x+pad+230 {
			break
		}
		lx -= tw
		ui.Box().Style(style.Position(style.Absolute), style.Left(lx), style.Top(y+22), style.Width(8), style.Height(8), style.Radius(4), style.Background(Col(sr.accent))).IgnoreInput(true)
		label60(txt, lx+12, y+18, 11.5, t.secondary, 500, tw-12).IgnoreInput(true)
		lx -= 12
	}
	rule60(t, x+pad, y+headH-1, w-2*pad)

	// 智能自适应时间轴：当所选窗口内实际采样跨度远短于窗口（如刚启动几分钟内看 24 小时），
	// 自动平滑聚焦到真实活跃时间段，绝不把所有点挤在最右端形成 98% 留白的“竖棍”。
	fullSpan := max(int64(60), winEnd-winStart)
	var earliestAt int64
	hasCurve := false
	for _, sr := range series {
		if len(sr.points) >= 2 {
			hasCurve = true
		}
		for _, pt := range sr.points {
			if earliestAt == 0 || pt.at < earliestAt {
				earliestAt = pt.at
			}
		}
	}
	effStart := winStart
	autoZoomed := false
	if earliestAt > winStart && earliestAt <= winEnd {
		observed := max(int64(0), winEnd-earliestAt)
		if observed < fullSpan/3 {
			// 自动取舒适刻度（至少 10 分钟，并预留约 25% 左侧观察余量）
			zoomSpan := max(int64(600), observed*5/4+120)
			if zoomSpan < fullSpan {
				effStart = winEnd - zoomSpan
				autoZoomed = true
			}
		}
	}
	effSpan := max(int64(60), winEnd-effStart)

	chartX := x + pad
	chartY := y + headH + 8
	chartW := w - 2*pad
	plotX := chartX + yAxisW
	plotY := chartY + chartPadT
	plotW := max(120, chartW-yAxisW-chartPadR)
	plotH := chartH - chartPadT - xAxisH

	// 左侧 Y 轴刻度（100% / 50% / 0%）
	for _, tick := range []struct {
		label string
		frac  float32
	}{{"100%", 0}, {"50%", 0.5}, {"0%", 1}} {
		ty := plotY + plotH*tick.frac
		rightLabel60(tick.label, chartX, ty-7, yAxisW-8, 10.5, t.muted, false).IgnoreInput(true)
	}

	// 底部 X 轴自适应时间刻度（5 个均匀时间点）
	const xTicks = 5
	for i := 0; i < xTicks; i++ {
		frac := float32(i) / float32(xTicks-1)
		ts := effStart + int64(float64(effSpan)*float64(frac))
		var lbl string
		switch {
		case i == xTicks-1:
			lbl = "现在"
		case effSpan > 48*3600:
			lbl = time.Unix(ts, 0).Format("01/02")
		default:
			lbl = time.Unix(ts, 0).Format("15:04")
		}
		tx := plotX + plotW*frac
		tw := float32(52)
		if i == 0 {
			label60(lbl, tx, plotY+plotH+6, 10.5, t.muted, 400, tw).IgnoreInput(true)
		} else if i == xTicks-1 {
			rightLabel60(lbl, tx-tw, plotY+plotH+6, tw, 10.5, t.blue, true).IgnoreInput(true)
		} else {
			centered60(lbl, tx-tw/2, plotY+plotH+6, tw, 16, 10.5, t.muted, 400).IgnoreInput(true)
		}
	}

	// 矢量绘制平滑阶梯/折线 + 柔和面积填充 + 首次采样前水平基线延展 + 采样节点
	seriesCopy := append([]quotaMetricSeries60(nil), series...)
	dark := t.dark
	textCol := t.text
	redCol := t.red
	ui.Box().Key(fmt.Sprintf("quota-chart-%d", rIdx)).Style(
		style.Position(style.Absolute), style.Left(plotX), style.Top(plotY), style.Width(plotW), style.Height(plotH),
	).IgnoreInput(true).Draw(func(pc *ui.Painter, rect ui.Rect) {
		gridAlpha := 0.06
		if dark {
			gridAlpha = 0.09
		}
		for _, frac := range []float32{0, 0.5, 1} {
			gy := rect.Y + rect.H*frac
			pc.Fill(ui.Rect{X: rect.X, Y: gy, W: rect.W, H: 1}, AlphaCol(textCol, gridAlpha), 0)
		}
		warnY := rect.Y + rect.H*0.80
		for dx := float32(0); dx < rect.W; dx += 8 {
			pc.Fill(ui.Rect{X: rect.X + dx, Y: warnY, W: 4, H: 1}, AlphaCol(redCol, 0.22), 0)
		}
		for i := 1; i < xTicks-1; i++ {
			gx := rect.X + rect.W*float32(i)/float32(xTicks-1)
			pc.Fill(ui.Rect{X: gx, Y: rect.Y, W: 1, H: rect.H}, AlphaCol(textCol, gridAlpha*0.75), 0)
		}

		yOf := func(pct float64) float32 {
			return rect.Y + rect.H*float32(1.0-clampF64(pct/100.0, 0, 1))
		}
		xOf := func(ts int64) float32 {
			frac := clampF64(float64(ts-effStart)/float64(effSpan), 0, 1)
			return rect.X + rect.W*float32(frac)
		}

		for _, sr := range seriesCopy {
			col := Col(sr.accent)
			curY := yOf(sr.remaining)
			endX := rect.X + rect.W

			// 若采样时间跨度足够（>= 2 点且首尾水平距离 >= 10px），绘制真实折线 + 面积 + 首点前参考基线
			if len(sr.points) >= 2 && (endX-xOf(sr.points[0].at)) >= 10 {
				firstX := xOf(sr.points[0].at)
				firstY := yOf(sr.points[0].remaining)
				// 首次采样之前的柔和参考虚线，让整个横向画幅有连贯视觉锚点
				if firstX > rect.X+6 {
					for dx := rect.X; dx < firstX-4; dx += 8 {
						pc.Fill(ui.Rect{X: dx, Y: firstY - 0.75, W: 4, H: 1.5}, AlphaCol(sr.accent, 0.28), 0.75)
					}
				}
				var linePath, areaPath ui.Path
				linePath.MoveTo(firstX, firstY)
				areaPath.MoveTo(firstX, rect.Y+rect.H)
				areaPath.LineTo(firstX, firstY)
				for _, pt := range sr.points[1:] {
					px, py := xOf(pt.at), yOf(pt.remaining)
					linePath.LineTo(px, py)
					areaPath.LineTo(px, py)
				}
				linePath.LineTo(endX, curY)
				areaPath.LineTo(endX, curY)
				areaPath.LineTo(endX, rect.Y+rect.H)
				areaPath.Close()

				pc.FillPath(&areaPath, AlphaCol(sr.accent, boolFloat(dark, 0.16, 0.11)))
				pc.StrokePath(&linePath, 2.2, col)

				// 轻量采样节点标记（避免过密，最多抽样显示 8 个点）
				step := max(1, len(sr.points)/8)
				for i := 0; i < len(sr.points); i += step {
					px, py := xOf(sr.points[i].at), yOf(sr.points[i].remaining)
					pc.Fill(ui.Rect{X: px - 2.5, Y: py - 2.5, W: 5, H: 5}, col, 2.5)
				}
			} else {
				// 刚启动或采样跨度极短时：绘制清晰的全宽当前余量基线 + 柔和淡面积，直观呈现当前余量水位
				var baseArea ui.Path
				baseArea.MoveTo(rect.X, rect.Y+rect.H)
				baseArea.LineTo(rect.X, curY)
				baseArea.LineTo(endX, curY)
				baseArea.LineTo(endX, rect.Y+rect.H)
				baseArea.Close()
				pc.FillPath(&baseArea, AlphaCol(sr.accent, boolFloat(dark, 0.08, 0.05)))
				for dx := float32(0); dx < rect.W-6; dx += 9 {
					pc.Fill(ui.Rect{X: rect.X + dx, Y: curY - 0.9, W: 5, H: 1.8}, AlphaCol(sr.accent, 0.55), 0.9)
				}
			}
			// 右端「现在」光点
			pc.Fill(ui.Rect{X: endX - 6.5, Y: curY - 6.5, W: 13, H: 13}, AlphaCol(sr.accent, 0.22), 6.5)
			pc.Fill(ui.Rect{X: endX - 3.5, Y: curY - 3.5, W: 7, H: 7}, col, 3.5)
		}
	})

	// 右上角轻量状态胶囊（告知自动聚焦窗口或持续采样提示）
	var chartHint string
	if autoZoomed {
		mins := max(1, int(effSpan/60))
		if mins >= 60 {
			chartHint = fmt.Sprintf("自动聚焦近 %d 小时 · 随采样展开", mins/60)
		} else {
			chartHint = fmt.Sprintf("自动聚焦近 %d 分钟 · 随采样展开", mins)
		}
	} else if !hasCurve {
		chartHint = "实时水位基线 · 持续采样绘制曲线"
	}
	if chartHint != "" {
		hw := textWidth60(chartHint, 11) + 18
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(plotX+plotW-hw-4), style.Top(plotY+4), style.Width(hw), style.Height(22),
			style.Radius(11), style.Background(Col(t.inset)),
		).IgnoreInput(true).Children(func() {
			centered60(chartHint, 0, 0, hw, 22, 11, t.secondary, 500).IgnoreInput(true)
		})
	}

	// 未来重置排期时间轴（从「现在」向右展开至最远重置时刻，一眼看清各模型何时刷新额度）
	rowsY := chartY + chartH + 4
	if len(milestones) > 0 {
		railCardY := rowsY
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(x+pad), style.Top(railCardY), style.Width(w-2*pad), style.Height(52),
			style.Radius(themes.RadiusInset60), style.Background(Col(t.inset)),
		).IgnoreInput(true)
		label60("重置排期", x+pad+12, railCardY+17, 11.5, t.secondary, 600, 62).IgnoreInput(true)

		trackX := x + pad + 78
		trackW := max(float32(120), w-2*pad-98)
		trackMidY := railCardY + 26
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(trackX), style.Top(trackMidY-1.5), style.Width(trackW), style.Height(3),
			style.Radius(1.5), style.Background(Col(t.control)),
		).IgnoreInput(true)
		// 起点「现在」锚点
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(trackX-4), style.Top(trackMidY-4), style.Width(8), style.Height(8),
			style.Radius(4), style.Background(Col(t.blue)),
		).IgnoreInput(true)
		label60("现在", trackX-4, railCardY+33, 10, t.blue, 600, 32).IgnoreInput(true)

		spanFuture := max(int64(3600), maxResetAt-nowSec)
		for idx, ms := range milestones {
			frac := clampF64(float64(ms.resetAt-nowSec)/float64(spanFuture), 0.14, 0.96)
			px := trackX + trackW*float32(frac)
			// 竖直刻度针 + 彩色圆点
			ui.Box().Style(
				style.Position(style.Absolute), style.Left(px-1), style.Top(trackMidY-9), style.Width(2), style.Height(18),
				style.Radius(1), style.Background(AlphaCol(ms.accent, 0.45)),
			).IgnoreInput(true)
			ui.Box().Style(
				style.Position(style.Absolute), style.Left(px-4.5), style.Top(trackMidY-4.5), style.Width(9), style.Height(9),
				style.Radius(4.5), style.Background(Col(ms.accent)),
			).IgnoreInput(true)
			tag := quotaShortPinLabel60(ms.label) + " " + quotaFormatResetCountdown60(ms.resetAt, nowSec)
			tw := min(float32(148), textWidth60(tag, 10.5)+8)
			lxTag := clampF32(px-tw*0.5, trackX+28, trackX+trackW-tw)
			lyTag := railCardY + 5
			if idx%2 == 1 {
				lyTag = railCardY + 33
			}
			centered60(tag, lxTag, lyTag, tw, 15, 10.5, ms.accent, 600).IgnoreInput(true)
		}
		rowsY += resetRailH
	}

	// 底部各轨道余量进度条与重置倒计时排期
	for i, sr := range series {
		ry := rowsY + float32(i)*rowH
		rule60(t, x+pad, ry, w-2*pad)

		ui.Box().Style(style.Position(style.Absolute), style.Left(x+pad), style.Top(ry+19), style.Width(8), style.Height(8), style.Radius(4), style.Background(Col(sr.accent))).IgnoreInput(true)
		nameW := min(float32(180), w*0.26)
		label60(sr.shortLabel, x+pad+16, ry+14, 13, t.text, 500, nameW-16).Style(style.Overflow(style.Clip))

		resetTxt := "无固定重置周期"
		if sr.resetAt > nowSec {
			resetTxt = fmt.Sprintf("%s 重置 · 剩 %s", quotaFormatResetShort60(sr.resetAt, nowSec), quotaFormatResetCountdown60(sr.resetAt, nowSec))
		}
		resetW := min(float32(228), w*0.32)
		rightLabel60(resetTxt, x+w-pad-resetW, ry+15, resetW, 12, t.secondary, false)

		pctW := float32(46)
		barX := x + pad + nameW + 12
		barRight := x + w - pad - resetW - 14 - pctW
		barW := max(float32(60), barRight-barX)
		barCol := sr.accent
		if sr.remaining <= 15 {
			barCol = t.red
		} else if sr.remaining <= 35 {
			barCol = t.orange
		}
		ui.Box().Style(style.Position(style.Absolute), style.Left(barX), style.Top(ry+19), style.Width(barW), style.Height(8), style.Radius(4), style.Background(Col(t.control))).IgnoreInput(true)
		fillW := max(float32(6), barW*float32(sr.remaining/100.0))
		ui.Box().Style(style.Position(style.Absolute), style.Left(barX), style.Top(ry+19), style.Width(fillW), style.Height(8), style.Radius(4), style.Background(Col(barCol))).IgnoreInput(true)
		rightLabel60(fmt.Sprintf("%.0f%%", sr.remaining), barX+barW+6, ry+14, pctW-6, 13, boolColor(sr.remaining <= 35, barCol, t.text), true)
	}

	return y + totalH
}

// quotaSessions60 呈现本地 AI 编程会话追踪、实时状态与 HTTP Hook 交互审批控制。
func (a *App) quotaSessions60(t *tokens60, x, y, w float32) float32 {
	raw, _ := a.State["aiSessions"].(map[string]any)
	cfg, _ := raw["settings"].(map[string]any)
	if cfg == nil {
		cfg = map[string]any{
			"enabled":       false,
			"claude":        true,
			"codex":         true,
			"gemini":        true,
			"allowApproval": true,
			"jumpToWindow":  true,
		}
	}
	enabled := cfg["enabled"] == true
	claudeOn := cfg["claude"] != false
	codexOn := cfg["codex"] != false
	geminiOn := cfg["gemini"] != false
	allowApproval := cfg["allowApproval"] != false
	jumpToWindow := cfg["jumpToWindow"] != false

	var sessions []map[string]any
	if list, ok := raw["sessions"].([]any); ok {
		for _, item := range list {
			if m, ok := item.(map[string]any); ok {
				sessions = append(sessions, m)
			}
		}
	}

	const headerH float32 = 88
	const rowH float32 = 64
	const rowGap float32 = 8
	bodyH := float32(52)
	if enabled && len(sessions) > 0 {
		bodyH = float32(len(sessions))*rowH + float32(len(sessions)-1)*rowGap + 14
	} else if !enabled {
		bodyH = 48
	}
	totalH := headerH + bodyH
	card60(t, x, y, w, totalH, themes.RadiusCard60)

	heading60("AI 会话追踪", x+18, y+14, 14, t.text, 120)
	label60("查看正在运行的工具，并直接审批它的操作", x+118, y+16, 12, t.muted, 400, max(float32(120), w-296)).Style(style.Overflow(style.Clip))

	Button60(t, "刷新会话", x+w-146, y+12, 70, 26, "刷新", "", 1, a.Connected && enabled, func() {
		a.command("aiSessionRefresh", nil)
	})
	toggle60(t, x+w-58, y+13, enabled, func() {
		if a.Connected {
			a.command("aiSessionConfigure", map[string]any{"enabled": !enabled})
		}
	}).Disabled(!a.Connected)

	chipY := y + 48
	cx := x + 18
	renderSubtleToggle := func(keyLabel, text string, on bool, cw float32, onClick func()) {
		btn := ui.ButtonBase().Key("aisess-opt-"+keyLabel).Style(
			style.Position(style.Absolute), style.Left(cx), style.Top(chipY), style.Width(cw), style.Height(26),
			style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer),
			style.Background(Col(boolColor(on, t.inset, t.surface))),
			style.BorderWidth(1), style.BorderColor(Col(boolColor(on, t.blue, t.border))),
			style.Hover(style.Background(Col(t.inset))),
		).Label(keyLabel)
		if !a.Connected {
			btn.Disabled(true).DimDisabled(false)
		} else {
			btn.OnClick(onClick)
		}
		btn.Children(func() {
			dotCol := t.muted
			if on {
				dotCol = t.blue
			}
			ui.Box().Style(style.Position(style.Absolute), style.Left(9), style.Top(10), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(dotCol))).IgnoreInput(true)
			label60(text, 20, 4, 12, boolColor(on, t.text, t.secondary), boolWeight(on, 500, 400), cw-24).IgnoreInput(true)
		})
		cx += cw + 8
	}
	renderSubtleToggle("追踪 Claude", "Claude", claudeOn, 76, func() { a.command("aiSessionConfigure", map[string]any{"claude": !claudeOn}) })
	renderSubtleToggle("追踪 Codex", "Codex", codexOn, 72, func() { a.command("aiSessionConfigure", map[string]any{"codex": !codexOn}) })
	renderSubtleToggle("追踪 Gemini", "Gemini", geminiOn, 76, func() { a.command("aiSessionConfigure", map[string]any{"gemini": !geminiOn}) })
	if w >= 540 {
		cx += 8
		renderSubtleToggle("上岛交互审批", "交互审批", allowApproval, 88, func() { a.command("aiSessionConfigure", map[string]any{"allowApproval": !allowApproval}) })
		renderSubtleToggle("允许跳回窗口", "跳回窗口", jumpToWindow, 88, func() { a.command("aiSessionConfigure", map[string]any{"jumpToWindow": !jumpToWindow}) })
	}

	rule60(t, x+18, y+headerH-2, w-36)

	bodyY := y + headerH + 6
	if !enabled {
		label60("开启后，工具运行时会显示在灵动岛和这里。", x+18, bodyY+10, 12, t.muted, 400, w-36).Style(style.Overflow(style.Clip))
		return y + totalH
	}
	if len(sessions) == 0 {
		label60("未检测到运行中的本地 AI 编码 Agent", x+18, bodyY+12, 12.5, t.secondary, 500, w-36).Style(style.Overflow(style.Clip))
		return y + totalH
	}

	for i, s := range sessions {
		ry := bodyY + float32(i)*(rowH+rowGap)
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+16), style.Top(ry), style.Width(w-32), style.Height(rowH), style.Radius(themes.RadiusInset60), style.Background(Col(t.inset)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)))

		sid := stateString(s, "", "id")
		name := stateString(s, "AI Agent", "name")
		proj := stateString(s, "", "project")
		title := name
		if proj != "" {
			title = name + " · " + proj
		}
		status := stateString(s, "running", "status")
		promptKind := stateString(s, "", "promptKind")
		pendingToken := stateString(s, "", "pendingToken")
		tool := stateString(s, "", "currentTool")
		prompt := stateString(s, "", "approvalPrompt")
		feedback := stateString(s, "", "lastFeedback")
		canApprove := s["canApprove"] == true
		canFocus := s["canFocus"] == true

		statusLabel := "运行中"
		statusCol := t.green
		switch status {
		case "waiting_approval":
			if promptKind == "question" {
				statusLabel = "等待回复"
			} else {
				statusLabel = "等待审批"
			}
			statusCol = t.orange
		case "compacting":
			statusLabel = "压缩上下文"
			statusCol = t.blue
		case "stale":
			statusLabel = "运行超时"
			statusCol = t.orange
		case "tool_use":
			statusLabel = "执行工具"
			statusCol = t.blue
		case "thinking":
			statusLabel = "思考中"
			statusCol = t.focus
		}

		btnRight := x + w - 30
		if canFocus {
			btnRight -= 66
			Button60(t, "跳回 "+title, btnRight, ry+16, 66, 32, "跳回", "", 1, a.Connected, func() {
				a.command("aiSessionFocus", map[string]any{"sessionId": sid})
			})
			btnRight -= 8
		}
		if canApprove {
			makeRespondArgs := func(act string) map[string]any {
				m := map[string]any{"sessionId": sid, "action": act}
				if pendingToken != "" {
					m["pendingToken"] = pendingToken
				}
				return m
			}
			btnRight -= 66
			Button60(t, "交还终端 "+title, btnRight, ry+16, 66, 32, "交还", "", 1, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("handoff"))
			})
			btnRight -= 8
			btnRight -= 60
			Button60(t, "拒绝 "+title, btnRight, ry+16, 60, 32, "拒绝", "", 1, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("reject"))
			})
			btnRight -= 8
			btnRight -= 60
			Button60(t, "批准 "+title, btnRight, ry+16, 60, 32, "批准", "", 0, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("approve"))
			})
			btnRight -= 10
		}

		textMaxW := max(float32(100), btnRight-(x+34))
		titleW := min(textWidth60(title, 14)+8, max(float32(80), textMaxW-82))
		heading60(title, x+32, ry+11, 14, t.text, max(float32(80), textMaxW-82)).Style(style.Overflow(style.Clip))
		chip60(t, statusLabel, x+32+titleW, ry+10, badgeWidth60(statusLabel), 22, statusCol, false)

		detail := "活跃会话监听中"
		if feedback != "" {
			detail = feedback
		} else if status == "waiting_approval" && prompt != "" {
			detail = prompt
		} else if tool != "" {
			detail = "当前工具：" + tool
		}
		label60(detail, x+32, ry+36, 12, t.secondary, 400, textMaxW).Style(style.Overflow(style.Clip))
	}

	return y + totalH
}
