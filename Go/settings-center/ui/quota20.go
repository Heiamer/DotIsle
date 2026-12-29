// DotIsle 6.0 高标准 AI 额度工作台（主时间轴轨道 + 二级数据源与 Hook 一键接入）。
// - 一级主视图：时间轴轨道总览（1h / 1d / 7d / 30d 时间跨度、按服务商分组的多窗口剩余轨道、历史消耗折线与未来自动重置虚线标尺）+ AI 会话追踪。
// - 二级子视图：数据源与 Hook 接入（2 列连接检测卡片，覆盖 Antigravity / Codex / Cursor / Claude Code / OpenCode / Qoder / TRAE / CodeBuddy 本机一键检测、每五分钟采集开关与 Hook 一键写入，以及全部 41 个扩展来源目录）。
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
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

type quotaCoreToolSpec struct {
	id       string
	name     string
	desc     string
	localKey string
	hookTool string // 支持一键配置本地 Hook 的工具键（claude / cursor / gemini）
	collects bool
}

var quotaCoreTools60 = [...]quotaCoreToolSpec{
	{"antigravity", "Antigravity", tr(i18n.KeyUiQuota20158a7f6b), "antigravity", "gemini", true},
	{"codex", "Codex", tr(i18n.KeyUiQuota2043151b04), "codex", "", true},
	{"cursor", "Cursor", tr(i18n.KeyUiQuota2099884665), "cursor", "cursor", true},
	{"claude", "Claude Code", tr(i18n.KeyUiQuota20082fce50), "claude", "claude", true},
	{"opencode", "OpenCode", tr(i18n.KeyUiQuota200a32d568), "", "", false},
	{"qoder", "Qoder", tr(i18n.KeyUiQuota200b8244f5), "", "", false},
	{"trae", "TRAE", tr(i18n.KeyUiQuota20E3455446), "", "", false},
	{"codebuddy", "CodeBuddy", tr(i18n.KeyUiQuota202f038585), "", "", false},
}

func (a *App) quota20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	state, settings := a.quotaState60()
	if a.quotaSubPage60 == 1 {
		return a.quotaDataSourcesSubPage60(&t, state, settings, x, y, w)
	}
	return a.quotaTimelineMainPage60(&t, state, settings, x, y, w)
}

func quotaSpanDurationSec60(span int) int64 {
	switch span {
	case 0:
		return 3600
	case 1:
		return 24 * 3600
	case 3:
		return 30 * 24 * 3600
	default:
		return 7 * 24 * 3600
	}
}

func quotaFormatResetCountdown60(resetAt int64, now int64) string {
	if resetAt <= now {
		return ""
	}
	diff := resetAt - now
	if diff >= 86400 {
		return fmt.Sprintf(tr(i18n.KeyUiQuota203daa2c48), float64(diff)/86400.0)
	}
	if diff >= 3600 {
		return fmt.Sprintf(tr(i18n.KeyUiQuota20F8789237), float64(diff)/3600.0)
	}
	return fmt.Sprintf(tr(i18n.KeyUiQuota2041ef889d), max(1, int(diff/60)))
}

func quotaFormatResetDate60(resetAt int64) string {
	if resetAt <= 0 {
		return ""
	}
	return time.Unix(resetAt, 0).Format("2006/1/2 15:04")
}

// quotaFormatResetShort60 根据与当前日期的关系格式化简明重置时刻（当天显示 21:24，跨天显示 12/31 11:57）。
func quotaFormatResetShort60(resetAt int64, nowSec int64) string {
	if resetAt <= 0 {
		return ""
	}
	rt := time.Unix(resetAt, 0)
	nt := time.Unix(nowSec, 0)
	if rt.Year() == nt.Year() && rt.YearDay() == nt.YearDay() {
		return rt.Format("15:04")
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
	s = strings.ReplaceAll(s, tr(i18n.KeyUiQuota20B11522e1), tr(i18n.KeyUiQuota205be4a7c6))
	return s
}

func quotaClampOffset60(off int64) int64 {
	const maxOff = 30 * 24 * 3600
	if off < -maxOff {
		return -maxOff
	}
	if off > maxOff {
		return maxOff
	}
	return off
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
		return 0x38BDF8
	case "codex":
		return 0x60A5FA
	case "cursor":
		return 0xF59E0B
	case "claude":
		return 0xFB923C
	default:
		return t.blue
	}
}

// =============================================================================
// 一级主视图：可拖动时间轴轨道仪表台（含重置节点精确标注）
// =============================================================================

func (a *App) quotaTimelineMainPage60(t *tokens60, state, settings map[string]any, x, y, w float32) float32 {
	allReadings := quotaReadings60(state)
	history := quotaHistoryFromState60(state)
	pending := state["pending"] == true
	enabled := settings["enabled"] == true
	const gap float32 = 14
	cursor := y

	// 1) 顶部时间轴工具栏（跨度分段 + 回到现在 + 状态徽标 + 刷新 + 进入二级数据源按钮）
	const barH float32 = 52
	card60(t, x, cursor, w, barH, themes.RadiusCard60)
	if a.quotaSpan60 < 0 || a.quotaSpan60 > 3 {
		a.quotaSpan60 = 2
	}
	spanLabels := []string{tr(i18n.KeyUiQuota20C8fb1c7a), tr(i18n.KeyUiQuota2011f478b6), tr(i18n.KeyUiQuota20E45a8107), tr(i18n.KeyUiQuota209401eee7)}
	segmented60(t, spanLabels, x+14, cursor+10, 232, 32, a.quotaSpan60, func(i int) {
		a.quotaSpan60 = i
		a.quotaOffsetSec60 = 0
		a.requestRebuild()
	})

	infoX := x + 258
	if a.quotaOffsetSec60 != 0 {
		Button60(t, tr(i18n.KeyUiQuota2035d23e45), infoX, cursor+11, 78, 30, tr(i18n.KeyUiQuota208fb8eeb3), "", ButtonKindInset, true, func() {
			a.quotaOffsetSec60 = 0
			a.requestRebuild()
		})
		infoX += 88
	}

	statusText := tr(i18n.KeyUiQuota208da4ee68)
	statusCol := t.muted
	if pending {
		statusText = tr(i18n.KeyUiQuota20A64bf4e3)
		statusCol = t.blue
	} else if enabled {
		statusText = fmt.Sprintf(tr(i18n.KeyUiQuota20D059f540), len(allReadings))
		statusCol = t.green
	}
	if w >= 760 && infoX+176 < x+w-282 {
		ui.Box().Style(style.Position(style.Absolute), style.Left(infoX+4), style.Top(cursor+22), style.Width(7), style.Height(7), style.Radius(3.5), style.Background(Col(statusCol))).IgnoreInput(true)
		label60(statusText, infoX+17, cursor+17, 12, t.secondary, 500, x+w-282-infoX-20).Style(style.Overflow(style.Clip))
	}

	// 右侧操作组：刷新全部 + 二级「数据源与 Hook 接入」入口
	Button60(t, tr(i18n.KeyUiQuota20F8a7f71b), x+w-178, cursor+10, 164, 32, tr(i18n.KeyUiQuota204bb16307), "tune", ButtonKindPrimary, true, func() {
		a.quotaSubPage60 = 1
		a.requestRebuild()
	})
	Button60(t, tr(i18n.KeyUiQuota20Ee119b7f), x+w-274, cursor+10, 88, 32, tr(i18n.KeyUiExtensions20B914633a), "refresh", ButtonKindSecondary, a.Connected, func() {
		a.command("aiQuotaRefresh", nil)
	})
	cursor += barH + gap

	// 2) 轨道时间轴主画布
	cursor = a.quotaTimelineBoard60(t, state, settings, allReadings, history, x, cursor, w) + gap

	// 3) 底部保留本机 AI 会话实时追踪与上岛审批控制
	cursor = a.quotaSessions60(t, x, cursor, w)
	return cursor
}

func (a *App) quotaTimelineBoard60(t *tokens60, state, settings map[string]any, readings []map[string]any, history []quotaTimelinePoint, x, y, w float32) float32 {
	// 无已接入来源时：渲染高质感一键扫描引导板
	if len(readings) == 0 {
		const emptyH float32 = 176
		card60(t, x, y, w, emptyH, themes.RadiusCard60)
		detected, _ := state["detectedTools"].(map[string]any)
		foundNames := make([]string, 0, 4)
		for _, spec := range quotaCoreTools60[:4] {
			if info, ok := detected[spec.id].(map[string]any); ok && info["installed"] == true {
				foundNames = append(foundNames, spec.name)
			}
		}
		heading60(tr(i18n.KeyUiQuota2025daaa48), x+24, y+22, 16, t.text, 220)
		desc := tr(i18n.KeyUiQuota2064d52cf4)
		if len(foundNames) > 0 {
			desc = tr(i18n.KeyUiQuota201988002f) + strings.Join(foundNames, "、") + tr(i18n.KeyUiQuota2045346cd5)
		}
		label60(desc, x+24, y+50, 13, t.secondary, 400, w-48)

		Button60(t, tr(i18n.KeyUiQuota20D72a6764), x+24, y+104, 196, 38, tr(i18n.KeyUiQuota2037bf8a33), "bolt", ButtonKindPrimary, a.Connected, func() {
			a.sendQuotaConfig60(settings, map[string]any{
				"enabled":     true,
				"antigravity": true,
				"codex":       true,
				"cursor":      true,
				"claude":      true,
			})
			a.command("aiQuotaRefresh", nil)
			a.pushToast(tr(i18n.KeyUiQuota209f0d7cf1))
		})
		Button60(t, tr(i18n.KeyUiQuota20Ed1d016a), x+232, y+104, 168, 38, tr(i18n.KeyUiQuota20C899f617), "", ButtonKindSecondary, true, func() {
			a.quotaSubPage60 = 1
			a.requestRebuild()
		})
		return y + emptyH
	}

	const overviewH float32 = 58
	const rulerH float32 = 30
	const groupHeadH float32 = 40
	const trackRowH float32 = 58
	leftColW := min(float32(256), max(float32(204), w*0.28))

	// 计算总高度与所有重置时间节点（供顶部总览条标注与一键跳转）
	type resetMarker struct {
		at     int64
		accent uint32
	}
	var allResets []resetMarker
	var maxResetAt int64
	totalH := overviewH + rulerH + 8
	for _, r := range readings {
		prov := stateString(r, "", "provider")
		acc := quotaProviderAccent60(t, prov)
		metrics, _ := r["metrics"].([]any)
		rows := len(metrics)
		if rows == 0 {
			rows = 1
		}
		totalH += groupHeadH + float32(rows)*trackRowH
		for _, item := range metrics {
			if m, ok := item.(map[string]any); ok {
				if rf, okR := stateFloat(m, "resetAt"); okR && int64(rf) > 0 {
					rt := int64(rf)
					allResets = append(allResets, resetMarker{at: rt, accent: acc})
					if rt > maxResetAt {
						maxResetAt = rt
					}
				}
			}
		}
	}
	card60(t, x, y, w, totalH, themes.RadiusCard60)

	nowSec := time.Now().Unix()
	spanSec := quotaSpanDurationSec60(a.quotaSpan60)
	// 时间轴窗口：左侧默认占 32% 显示过去消耗，右侧占 68% 展示未来自动重置标尺，并叠加水平拖动偏移量
	pastSec := int64(float64(spanSec) * 0.32)
	winStart := nowSec - pastSec + a.quotaOffsetSec60
	winEnd := winStart + spanSec

	// 顶部总览迷你时间轴条（覆盖过去 1 个跨度到最远重置节点之后，支持点击/拖动定位）
	ovStart := min(nowSec-spanSec, winStart-spanSec/4)
	ovEnd := max(nowSec+spanSec*2, winEnd+spanSec/4)
	if maxResetAt > nowSec && maxResetAt+spanSec/3 > ovEnd {
		ovEnd = maxResetAt + spanSec/3
	}
	ovSpan := max(int64(3600), ovEnd-ovStart)

	label60(tr(i18n.KeyUiQuota20C122e175), x+16, y+10, 12, t.secondary, 600, 38)
	spanTitle := []string{tr(i18n.KeyUiQuota203f1a4c9c), tr(i18n.KeyUiQuota20883fdb27), tr(i18n.KeyUiQuota208e43513e), tr(i18n.KeyUiQuota206bec2313)}[a.quotaSpan60]
	label60(spanTitle+tr(i18n.KeyUiQuota208a656424), x+52, y+10, 11.5, t.muted, 400, max(float32(140), w-330)).Style(style.Overflow(style.Clip))
	rangeText := fmt.Sprintf("%s — %s", time.Unix(winStart, 0).Format(tr(i18n.KeyUiDailyWidgets1bbcf9d6)), time.Unix(winEnd, 0).Format(tr(i18n.KeyUiDailyWidgets1bbcf9d6)))
	rightLabel60(rangeText, x+w-264, y+10, 248, 11.5, t.secondary, false)

	ovBarW := w - 32
	// 使用 ui.ButtonBase 接管底层鼠标捕获，保证按下拖动与点击定位均可流畅触发 PointerMove
	ovBar := ui.ButtonBase().Key("quota-overview-bar").Style(
		style.Position(style.Absolute), style.Left(x+16), style.Top(y+31), style.Width(ovBarW), style.Height(18),
		style.Radius(5), style.Background(Col(t.inset)), style.Cursor(style.CursorPointer),
		style.BorderWidth(0),
	).Label(tr(i18n.KeyUiQuota201248611c))
	ovBar.Draw(func(pc *ui.Painter, rect ui.Rect) {
		ticks := 24
		for i := 0; i <= ticks; i++ {
			tx := rect.X + rect.W*float32(i)/float32(ticks)
			h := float32(4)
			if i%4 == 0 {
				h = 8
			}
			pc.Fill(ui.Rect{X: tx, Y: rect.Y + rect.H - h, W: 1, H: h}, AlphaCol(t.text, 0.14), 0)
		}
		// 绘制各模型未来重置节点标记
		for _, rm := range allResets {
			if rm.at >= ovStart && rm.at <= ovEnd {
				rx := rect.X + rect.W*float32(rm.at-ovStart)/float32(ovSpan)
				pc.Fill(ui.Rect{X: rx - 1, Y: rect.Y + 2, W: 2, H: rect.H - 4}, AlphaCol(rm.accent, 0.85), 1)
			}
		}
		// 当前时刻竖线
		if nowSec >= ovStart && nowSec <= ovEnd {
			nx := rect.X + rect.W*float32(nowSec-ovStart)/float32(ovSpan)
			pc.Fill(ui.Rect{X: nx - 1, Y: rect.Y + 1, W: 2, H: rect.H - 2}, Col(t.blue), 1)
		}
		// 当前视口高亮选框
		vx0 := clampF32(float32(winStart-ovStart)/float32(ovSpan), 0, 1)
		vx1 := clampF32(float32(winEnd-ovStart)/float32(ovSpan), 0, 1)
		vw := max(float32(12), (vx1-vx0)*rect.W)
		vx := min(rect.X+rect.W-vw, rect.X+vx0*rect.W)
		pc.Fill(ui.Rect{X: vx, Y: rect.Y + 1, W: vw, H: rect.H - 2}, AlphaCol(t.blue, 0.18), 4)
		pc.Fill(ui.Rect{X: vx, Y: rect.Y + 1, W: vw, H: 2}, AlphaCol(t.blue, 0.78), 1)
		pc.Fill(ui.Rect{X: vx, Y: rect.Y + rect.H - 2, W: vw, H: 1}, AlphaCol(t.blue, 0.45), 0)
		pc.Fill(ui.Rect{X: vx, Y: rect.Y + 1, W: 1, H: rect.H - 2}, AlphaCol(t.blue, 0.55), 0)
		pc.Fill(ui.Rect{X: vx + vw - 1, Y: rect.Y + 1, W: 1, H: rect.H - 2}, AlphaCol(t.blue, 0.55), 0)
	})
	ovSeek := func(localX float32) {
		frac := clampF64(float64(localX)/float64(max(float32(1), ovBarW)), 0, 1)
		targetCenter := ovStart + int64(frac*float64(ovSpan))
		targetStart := targetCenter - spanSec/2
		a.quotaOffsetSec60 = quotaClampOffset60(targetStart - (nowSec - pastSec))
		a.requestRebuild()
	}
	ovBar.OnPointer(func(ev ui.PointerEvent) {
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button == 0 {
				a.quotaOvDrag60 = true
				ovSeek(ev.X)
			}
		case ui.PointerMove:
			if a.quotaOvDrag60 {
				ovSeek(ev.X)
			}
		case ui.PointerRelease, ui.PointerCancel:
			a.quotaOvDrag60 = false
		}
	})
	rule60(t, x, y+overviewH, w)

	// 轨道表头 + 时间刻度尺
	rulerY := y + overviewH
	label60(tr(i18n.KeyUiQuota207e917b93), x+16, rulerY+7, 11.5, t.muted, 600, leftColW-80)
	rightLabel60("UTC+08:00", x+leftColW-76, rulerY+7, 64, 10.5, t.muted, false)
	trackX := x + leftColW
	trackW := w - leftColW
	ui.Box().Style(style.Position(style.Absolute), style.Left(trackX), style.Top(rulerY), style.Width(1), style.Height(totalH-overviewH), style.Background(AlphaCol(t.text, 0.08))).IgnoreInput(true)
	const gridCols = 6
	for i := 0; i < gridCols; i++ {
		ts := winStart + spanSec*int64(i)/int64(gridCols)
		lbl := time.Unix(ts, 0).Format("15:04")
		if a.quotaSpan60 == 1 {
			lbl = time.Unix(ts, 0).Format("01/02 15:04")
		} else if a.quotaSpan60 >= 2 {
			lbl = time.Unix(ts, 0).Format("01/02 15h")
		}
		gx := trackX + trackW*float32(i)/float32(gridCols)
		label60(lbl, gx+6, rulerY+8, 10.5, t.muted, 400, trackW/float32(gridCols)-8).Style(style.Overflow(style.Clip))
	}
	rule60(t, x, rulerY+rulerH, w)

	// 绑定整个右侧时间轴轨道区的水平拖拽平移交互
	bindTrackDrag := func(el ui.Element) {
		el.OnPointer(func(ev ui.PointerEvent) {
			switch ev.Kind {
			case ui.PointerPress:
				if ev.Button == 0 {
					a.quotaDragActive60 = true
					a.quotaDragStartX60 = ev.Window.X
					a.quotaDragBaseOff60 = a.quotaOffsetSec60
				}
			case ui.PointerMove:
				if a.quotaDragActive60 {
					dx := ev.Window.X - a.quotaDragStartX60
					deltaSec := -int64(float64(dx) / float64(max(float32(1), trackW)) * float64(spanSec))
					nextOff := quotaClampOffset60(a.quotaDragBaseOff60 + deltaSec)
					if nextOff != a.quotaOffsetSec60 {
						a.quotaOffsetSec60 = nextOff
						a.requestRebuild()
					}
				}
			case ui.PointerRelease, ui.PointerCancel:
				a.quotaDragActive60 = false
			}
		})
	}

	curY := rulerY + rulerH
	for rIdx, r := range readings {
		provider := stateString(r, "", "provider")
		name := stateString(r, tr(i18n.KeyUiQuota203a2339df), "name")
		plan := stateString(r, "", "plan")
		status := stateString(r, "", "status")
		accent := quotaProviderAccent60(t, provider)

		// 服务商分组行
		ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(curY), style.Width(w), style.Height(groupHeadH), style.Background(AlphaCol(t.text, 0.025))).IgnoreInput(true)
		quotaLogo(t.dark, x+16, curY+10, 20, provider)
		heading60(name, x+44, curY+11, 13.5, t.text, 120)
		if plan != "" {
			pw := min(float32(92), textWidth60(plan, 11)+16)
			chip60(t, plan, x+44+min(float32(106), textWidth60(name, 13.5)+10), curY+10, pw, 20, accent, false)
		}
		// 分组右侧快捷上岛开关与单源刷新
		if _, hasToggle := quotaIslandSettingKeyFromState60(state, provider); hasToggle {
			label60(tr(i18n.KeyUiQuota20F60bb469), x+w-156, curY+12, 11.5, t.muted, 400, 32)
			a.quotaIslandToggle60(t, provider, settings, x+w-124, curY+8)
		}
		provCopy := provider
		Button60(t, tr(i18n.KeyUiQuota209f7de658)+name, x+w-78, curY+7, 64, 26, tr(i18n.KeyUiQuota20B3ff0c73), "", ButtonKindSecondary, a.Connected, func() {
			a.command("aiQuotaRefresh", map[string]any{"provider": provCopy})
		})
		rule60(t, x, curY+groupHeadH-1, w)
		curY += groupHeadH

		metrics, _ := r["metrics"].([]any)
		if len(metrics) == 0 {
			label60(tr(i18n.KeyUiQuota2062e951a6), x+20, curY+12, 12.5, t.text, 500, leftColW-32)
			label60(status, x+20, curY+32, 11.5, t.secondary, 400, leftColW-32).Style(style.Overflow(style.Clip))
			label60(tr(i18n.KeyUiQuota209b01da30), trackX+16, curY+21, 12, t.muted, 400, trackW-32)
			rule60(t, x, curY+trackRowH-1, w)
			curY += trackRowH
			continue
		}

		for mIdx, item := range metrics {
			m, ok := item.(map[string]any)
			if !ok {
				continue
			}
			mLabel := stateString(m, tr(i18n.KeyUiQuota203fa9a9d3), "label")
			shortLabel := quotaShortMetricLabel60(mLabel)
			mVal := stateString(m, "—", "value")
			rem, hasRem := stateFloat(m, "remaining")
			resetF, _ := stateFloat(m, "resetAt")
			resetAt := int64(resetF)

			// 左侧轨道信息槽（含比例填充底色 + 精简名 + 精确重置时间）
			if hasRem {
				fillW := (leftColW - 12) * float32(clampF64(rem/100.0, 0, 1))
				if fillW > 2 {
					ui.Box().Style(style.Position(style.Absolute), style.Left(x+6), style.Top(curY+5), style.Width(fillW), style.Height(trackRowH-10), style.Radius(6), style.Background(AlphaCol(accent, 0.14))).IgnoreInput(true)
				}
			}
			label60(shortLabel, x+16, curY+9, 12.5, t.text, 600, leftColW-82).Style(style.Overflow(style.Clip))
			if cd := quotaFormatResetCountdown60(resetAt, nowSec); cd != "" {
				rightLabel60(cd, x+leftColW-76, curY+10, 66, 11, t.secondary, false)
			}
			subVal := mVal
			if hasRem {
				subVal = fmt.Sprintf(tr(i18n.KeyUiQuota20F15e6392), rem)
			}
			if resetShort := quotaFormatResetShort60(resetAt, nowSec); resetShort != "" {
				subVal += " · " + resetShort + tr(i18n.KeyUiQuota20C5f940ce)
			}
			valCol := t.secondary
			if hasRem && rem <= 15 {
				valCol = t.red
			} else if hasRem && rem <= 35 {
				valCol = t.orange
			}
			label60(subVal, x+16, curY+32, 11.5, valCol, 500, leftColW-26).Style(style.Overflow(style.Clip))

			// 右侧可拖动时间轴画布（网格 + 历史折线 + 当前时刻线 + 未来自动重置虚线）
			pts := make([]quotaTimelinePoint, 0, 8)
			for _, hp := range history {
				if hp.provider == provider && hp.label == mLabel && hp.at >= winStart && hp.at <= min(nowSec, winEnd) {
					pts = append(pts, hp)
				}
			}
			rowAccent := accent
			rowRem := rem
			rowHasRem := hasRem
			rowReset := resetAt
			canvasBox := ui.ButtonBase().Key(fmt.Sprintf("quota-track-%d-%d", rIdx, mIdx)).Style(
				style.Position(style.Absolute), style.Left(trackX), style.Top(curY), style.Width(trackW), style.Height(trackRowH),
				style.Overflow(style.Clip), style.Cursor(style.CursorGrab),
				style.Background(style.Transparent), style.BorderWidth(0),
			).Label(tr(i18n.KeyUiQuota209277dce1))
			bindTrackDrag(canvasBox)
			canvasBox.Draw(func(pc *ui.Painter, rect ui.Rect) {
				for i := 1; i < gridCols; i++ {
					gx := rect.X + rect.W*float32(i)/float32(gridCols)
					pc.Fill(ui.Rect{X: gx, Y: rect.Y, W: 1, H: rect.H}, AlphaCol(t.text, 0.05), 0)
				}
				pc.Fill(ui.Rect{X: rect.X, Y: rect.Y + 8, W: rect.W, H: 1}, AlphaCol(t.text, 0.04), 0)

				// 当前时刻竖线（当 now 在当前视口内时绘制）
				nowInView := nowSec >= winStart && nowSec <= winEnd
				nowX := rect.X + rect.W*float32(nowSec-winStart)/float32(spanSec)
				if nowInView {
					pc.Fill(ui.Rect{X: nowX, Y: rect.Y, W: 1, H: rect.H}, AlphaCol(t.text, 0.24), 0)
				}

				// 余量折线与当前实心圆点
				if rowHasRem {
					yOf := func(pct float64) float32 {
						return rect.Y + 9 + (rect.H-18)*float32(1.0-clampF64(pct/100.0, 0, 1))
					}
					if len(pts) >= 2 {
						var path ui.Path
						for i, pt := range pts {
							px := rect.X + rect.W*float32(pt.at-winStart)/float32(spanSec)
							py := yOf(pt.remaining)
							if i == 0 {
								path.MoveTo(px, py)
							} else {
								path.LineTo(px, py)
							}
						}
						if nowInView {
							path.LineTo(nowX, yOf(rowRem))
						}
						pc.StrokePath(&path, 2.0, Col(rowAccent))
					} else if nowInView {
						var path ui.Path
						curYPos := yOf(rowRem)
						path.MoveTo(max(rect.X+4, nowX-56), curYPos)
						path.LineTo(nowX, curYPos)
						pc.StrokePath(&path, 2.0, Col(rowAccent))
					}
					if nowInView {
						curYPos := yOf(rowRem)
						pc.Fill(ui.Rect{X: nowX - 3.5, Y: curYPos - 3.5, W: 7, H: 7}, Col(rowAccent), 3.5)
					}
				}

				// 未来自动重置竖向虚线与底部圆点标尺
				if rowReset > 0 && rowReset >= winStart && rowReset <= winEnd {
					rx := rect.X + rect.W*float32(rowReset-winStart)/float32(spanSec)
					for dy := float32(6); dy < rect.H-8; dy += 7 {
						pc.Fill(ui.Rect{X: rx - 0.7, Y: rect.Y + dy, W: 1.5, H: 4}, AlphaCol(rowAccent, 0.85), 0.7)
					}
					pc.Fill(ui.Rect{X: rx - 3, Y: rect.Y + rect.H - 8, W: 6, H: 6}, Col(rowAccent), 3)
					// 若重置后预期回满 100%，向右画一条浅虚线提示重置后满额
					if rx+8 < rect.X+rect.W {
						for dx := rx + 6; dx < min(rect.X+rect.W-4, rx+48); dx += 8 {
							pc.Fill(ui.Rect{X: dx, Y: rect.Y + 9, W: 4, H: 1.5}, AlphaCol(rowAccent, 0.35), 0.7)
						}
					}
				}
			})

			// 重置时刻醒目标注（视口内贴线标注具体时间；视口外在左/右侧提供一键跳转定位胶囊）
			if rowReset > 0 {
				resetShort := quotaFormatResetShort60(rowReset, nowSec)
				if rowReset >= winStart && rowReset <= winEnd {
					rx := trackX + trackW*float32(rowReset-winStart)/float32(spanSec)
					tagTxt := "↻ " + resetShort + tr(i18n.KeyUiQuota20C5f940ce)
					tagW := min(float32(154), textWidth60(tagTxt, 10.5)+14)
					tagX := rx + 6
					if tagX+tagW > trackX+trackW-44 {
						tagX = max(trackX+4, rx-tagW-6)
					}
					ui.Box().Style(
						style.Position(style.Absolute), style.Left(tagX), style.Top(curY+18), style.Width(tagW), style.Height(20),
						style.Radius(5), style.Background(AlphaCol(rowAccent, 0.14)),
						style.BorderWidth(1), style.BorderColor(AlphaCol(rowAccent, 0.38)),
					).IgnoreInput(true).Children(func() {
						label60(tagTxt, 7, 2.5, 10.5, t.text, 600, tagW-10).IgnoreInput(true)
					})
				} else if rowReset > winEnd {
					tagTxt := "↻ " + resetShort + " →"
					tagW := min(float32(210), textWidth60(tagTxt, 10.5)+26)
					targetReset := rowReset
					jumpBtn := ui.ButtonBase().Key(fmt.Sprintf("quota-jump-r-%d-%d", rIdx, mIdx)).Style(
						style.Position(style.Absolute), style.Left(trackX+trackW-tagW-8), style.Top(curY+29), style.Width(tagW), style.Height(22),
						style.Radius(6), style.Background(AlphaCol(rowAccent, 0.14)), style.Cursor(style.CursorPointer),
						style.BorderWidth(1), style.BorderColor(AlphaCol(rowAccent, 0.38)),
						style.Hover(style.Background(AlphaCol(rowAccent, 0.24))),
					).Label(tr(i18n.KeyUiQuota2031d54e9f) + resetShort)
					jumpBtn.OnClick(func() {
						// 将目标重置时间定位在视口 68% 处，直接看到完整重置虚线
						desiredStart := targetReset - int64(float64(spanSec)*0.68)
						a.quotaOffsetSec60 = quotaClampOffset60(desiredStart - (nowSec - pastSec))
						a.requestRebuild()
					})
					jumpBtn.Children(func() {
						centered60(tagTxt, 4, 0, tagW-8, 22, 10.5, t.text, 500).IgnoreInput(true)
					})
				} else if rowReset < winStart {
					tagTxt := "← ↻ " + resetShort
					tagW := min(float32(210), textWidth60(tagTxt, 10.5)+26)
					targetReset := rowReset
					jumpBtn := ui.ButtonBase().Key(fmt.Sprintf("quota-jump-l-%d-%d", rIdx, mIdx)).Style(
						style.Position(style.Absolute), style.Left(trackX+8), style.Top(curY+29), style.Width(tagW), style.Height(22),
						style.Radius(6), style.Background(AlphaCol(rowAccent, 0.14)), style.Cursor(style.CursorPointer),
						style.BorderWidth(1), style.BorderColor(AlphaCol(rowAccent, 0.38)),
						style.Hover(style.Background(AlphaCol(rowAccent, 0.24))),
					).Label(tr(i18n.KeyUiQuota207613039c) + resetShort)
					jumpBtn.OnClick(func() {
						desiredStart := targetReset - int64(float64(spanSec)*0.50)
						a.quotaOffsetSec60 = quotaClampOffset60(desiredStart - (nowSec - pastSec))
						a.requestRebuild()
					})
					jumpBtn.Children(func() {
						centered60(tagTxt, 4, 0, tagW-8, 22, 10.5, t.text, 500).IgnoreInput(true)
					})
				}
			}

			rightLabel60("100 %", trackX+trackW-46, curY+5, 38, 10, t.muted, false)
			rule60(t, x, curY+trackRowH-1, w)
			curY += trackRowH
		}
	}

	return y + totalH
}

// =============================================================================
// 二级子视图：数据源连接检测 & Hook 一键接入
// =============================================================================

func (a *App) quotaDataSourcesSubPage60(t *tokens60, state, settings map[string]any, x, y, w float32) float32 {
	catalog := quotaList60(state, "catalog")
	allReadings := quotaReadings60(state)
	detected, _ := state["detectedTools"].(map[string]any)
	pending := state["pending"] == true
	sessionsRaw, _ := a.State["aiSessions"].(map[string]any)
	hookStatus, _ := sessionsRaw["hookStatus"].(map[string]any)

	const gap float32 = 14
	cursor := y

	// 1) 二级页顶部导航栏（返回时间轴 + 标题 + 一键配置全部 Hook + 重新检测安装）
	const headH float32 = 54
	card60(t, x, cursor, w, headH, themes.RadiusCard60)
	Button60(t, tr(i18n.KeyUiQuota20A9afe573), x+12, cursor+11, 104, 32, tr(i18n.KeyUiQuota20A9afe573), "arrow_back", ButtonKindSecondary, true, func() {
		a.quotaSubPage60 = 0
		a.requestRebuild()
	})
	heading60(tr(i18n.KeyUiQuota204bb16307), x+128, cursor+16, 15, t.text, 180)

	Button60(t, tr(i18n.KeyUiQuota20Ca47aca7), x+w-128, cursor+11, 114, 32, tr(i18n.KeyUiQuota20Ca47aca7), "refresh", ButtonKindSecondary, a.Connected, func() {
		a.command("aiQuotaRefresh", nil)
		a.pushToast(tr(i18n.KeyUiQuota203b804e1e))
	})
	Button60(t, tr(i18n.KeyUiQuota201eba5f6a), x+w-274, cursor+11, 138, 32, tr(i18n.KeyUiQuota20E9f5bfa7), "bolt", ButtonKindPrimary, a.Connected, func() {
		a.command("aiSessionInstallHook", map[string]any{"tool": "all"})
		a.pushToast(tr(i18n.KeyUiQuota20C058c2e4))
	})
	cursor += headH + gap

	// 2) 预警阈值与总开关精简控制行
	cursor = a.quotaThresholdRow60(t, settings, x, cursor, w) + gap

	// 3) 核心 8 大本机 AI 工具 2 列工业连接检测卡片（严格对标图四）
	cursor = couiCategory60(t, tr(i18n.KeyUiQuota20610d4742), x, cursor, w)
	readingByProv := make(map[string]map[string]any, len(allReadings))
	for _, r := range allReadings {
		if p := stateString(r, "", "provider"); p != "" {
			readingByProv[p] = r
		}
	}

	cols := 2
	if w < 680 {
		cols = 1
	}
	cardW := (w - gap*float32(cols-1)) / float32(cols)

	// 按行计算动态高度，保证有 4 条模型的 Antigravity 卡片完整展现不裁剪
	rowCount := (len(quotaCoreTools60) + cols - 1) / cols
	for rowIdx := 0; rowIdx < rowCount; rowIdx++ {
		rowH := float32(146)
		for c := 0; c < cols; c++ {
			idx := rowIdx*cols + c
			if idx >= len(quotaCoreTools60) {
				break
			}
			spec := quotaCoreTools60[idx]
			if r, ok := readingByProv[spec.id]; ok {
				metrics, _ := r["metrics"].([]any)
				if len(metrics) > 0 {
					needH := float32(138 + min(5, len(metrics))*24)
					if needH > rowH {
						rowH = needH
					}
				}
			}
		}

		for c := 0; c < cols; c++ {
			idx := rowIdx*cols + c
			if idx >= len(quotaCoreTools60) {
				break
			}
			spec := quotaCoreTools60[idx]
			cx := x + float32(c)*(cardW+gap)
			cy := cursor
			a.renderCoreSourceCard60(t, spec, settings, readingByProv[spec.id], detected, hookStatus, pending, cx, cy, cardW, rowH)
		}
		cursor += rowH + gap
	}

	// 4) 其余 41 个全目录来源（支持分类与关键词搜索，点卡片打开配置弹窗）
	cursor = a.quotaCatalogFilterBar60(t, len(catalog), x, cursor, w) + 10
	filteredCatalog := a.filteredQuotaCatalog20(catalog, allReadings)
	cursor = a.quotaCatalogGrid20(t, settings, filteredCatalog, allReadings, x, cursor, w)
	return cursor
}

func (a *App) renderCoreSourceCard60(t *tokens60, spec quotaCoreToolSpec, settings, reading, detected, hookStatus map[string]any, pending bool, x, y, w, h float32) {
	card60(t, x, y, w, h, themes.RadiusCard60)

	found := false
	if info, ok := detected[spec.id].(map[string]any); ok {
		found = info["installed"] == true
	}
	metrics, _ := reading["metrics"].([]any)
	hasData := len(metrics) > 0
	hooked := spec.hookTool != "" && hookStatus != nil && hookStatus[spec.hookTool] == true

	// 顶部：Logo + 标题 + 状态胶囊（对标图四右上角「可获取 / 待配置 / 未验证 / 仅检测安装」）
	quotaLogo(t.dark, x+16, y+15, 22, spec.id)
	heading60(spec.name, x+46, y+16, 14.5, t.text, w-156)

	badgeTxt, badgeCol := tr(i18n.KeyUiQuota2068158967), t.secondary
	switch {
	case pending && spec.localKey != "" && settings[spec.localKey] == true:
		badgeTxt, badgeCol = tr(i18n.KeyUiAboutNeoswiss769ff6f5), t.blue
	case hasData:
		badgeTxt, badgeCol = tr(i18n.KeyUiQuota2091d9253d), t.green
	case !spec.collects:
		if found {
			badgeTxt, badgeCol = tr(i18n.KeyUiQuota2065d44752), t.blue
		} else {
			badgeTxt, badgeCol = tr(i18n.KeyWidgetStatusUnconfigured), t.orange
		}
	case !found:
		badgeTxt, badgeCol = tr(i18n.KeyUiQuota20425dc043), t.orange
	}
	bw := textWidth60(badgeTxt, 11.5) + 20
	chip60(t, badgeTxt, x+w-16-bw, y+14, bw, 22, badgeCol, false)

	// 描述行 + 安装检测结果
	installStr := tr(i18n.KeyUiQuota20343102c3)
	if found {
		if spec.id == "antigravity" {
			installStr = tr(i18n.KeyUiQuota204d38a812)
		} else {
			installStr = tr(i18n.KeyUiQuota2065d44752)
		}
	}
	descLine := spec.desc + " · " + installStr
	if hooked {
		descLine += tr(i18n.KeyUiQuota207a68e5be)
	}
	label60(descLine, x+16, y+46, 12, t.secondary, 400, w-32).Style(style.Overflow(style.Clip))

	// 中部：多窗口实测额度列表（完全复刻图四 Antigravity 卡片清晰两列对齐！）
	midY := y + 72
	if hasData {
		shown := min(5, len(metrics))
		for i := 0; i < shown; i++ {
			m, ok := metrics[i].(map[string]any)
			if !ok {
				continue
			}
			mLabel := stateString(m, tr(i18n.KeyUiQuota203fa9a9d3), "label")
			rem, okRem := stateFloat(m, "remaining")
			resetF, _ := stateFloat(m, "resetAt")
			valStr := stateString(m, "—", "value")
			if okRem {
				valStr = fmt.Sprintf("%.1f%%", rem)
				if resetF > 0 {
					valStr += " · " + quotaFormatResetDate60(int64(resetF)) + tr(i18n.KeyUiQuota20C5f940ce)
				}
			}
			ry := midY + float32(i)*23
			label60(mLabel, x+16, ry, 12, t.secondary, 500, w*0.44).Style(style.Overflow(style.Clip))
			rightLabel60(valStr, x+w*0.44, ry, w*0.56-16, 12, t.text, true)
		}
	} else {
		hint := tr(i18n.KeyUiQuota20B63361da)
		if !spec.collects {
			hint = tr(i18n.KeyUiQuota20479c9399)
		} else if !found {
			hint = tr(i18n.KeyUiQuota20Dc607e04)
		}
		if reading != nil {
			if st := stateString(reading, "", "status"); st != "" && st != tr(i18n.KeyUiQuota2091d9253d) {
				hint = tr(i18n.KeyUiQuota20D5b19141) + st
			}
		}
		label60(hint, x+16, midY+4, 11.5, t.muted, 400, w-32).Style(style.Overflow(style.Clip))
	}

	// 底部操作栏：左「每五分钟采集」+ 右「一键配 Hook」+「立即检测」
	footY := y + h - 42
	rule60(t, x+16, footY-6, w-32)
	if spec.localKey != "" {
		enabled5m := settings["enabled"] == true && settings[spec.localKey] == true
		toggle60(t, x+16, footY+3, enabled5m, func() {
			a.sendQuotaConfig60(settings, map[string]any{
				"enabled":     true,
				spec.localKey: !enabled5m,
			})
		}).Label(spec.name + tr(i18n.KeyUiQuota202b872767)).Disabled(!a.Connected)
		label60(tr(i18n.KeyUiQuota2021135f17), x+58, footY+7, 11.5, t.secondary, 500, 88)
	} else {
		label60(tr(i18n.KeyUiQuota20D32abd88), x+16, footY+7, 11.5, t.muted, 400, 96)
	}

	btnRight := x + w - 16
	if spec.collects {
		btnRight -= 82
		provId := spec.id
		Button60(t, tr(i18n.KeyUiQuota2034fe96f6)+spec.name, btnRight, footY+1, 82, 28, tr(i18n.KeyUiQuota201a118735), "refresh", ButtonKindSecondary, a.Connected, func() {
			a.command("aiQuotaRefresh", map[string]any{"provider": provId})
			a.pushToast(tr(i18n.KeyUiQuota2089d5a5a7) + spec.name + tr(i18n.KeyUiQuota20C17dc801))
		})
		btnRight -= 8
	}
	if spec.hookTool != "" {
		hookLbl := tr(i18n.KeyUiQuota2006d60be7)
		hookKind := ButtonKindInset
		if hooked {
			hookLbl = tr(i18n.KeyUiQuota20Ed5f402b)
			hookKind = ButtonKindText
		}
		hw := float32(88)
		btnRight -= hw
		hkTool := spec.hookTool
		Button60(t, tr(i18n.KeyUiQuota20A7fe55ba)+spec.name, btnRight, footY+1, hw, 28, hookLbl, "", hookKind, a.Connected, func() {
			a.command("aiSessionInstallHook", map[string]any{"tool": hkTool})
			a.pushToast(tr(i18n.KeyUiQuota209e95db2d) + spec.name + tr(i18n.KeyUiQuota2093beaa2a))
		})
	}
}

func (a *App) quotaThresholdRow60(t *tokens60, settings map[string]any, x, y, w float32) float32 {
	const h float32 = 54
	card60(t, x, y, w, h, themes.RadiusCard60)
	enabled := settings["enabled"] == true
	label60(tr(i18n.KeyUiQuota20151245ff), x+16, y+17, 13, t.text, 600, 108)
	toggle60(t, x+126, y+15, enabled, func() {
		a.sendQuotaConfig60(settings, map[string]any{"enabled": !enabled})
	}).Label(tr(i18n.KeyWidgetQuotaMonitorTitle)).Disabled(!a.Connected)

	fh := 20
	if v, ok := stateFloat(settings, "fiveHour"); ok {
		fh = int(math.Round(v))
	}
	wk := 10
	if v, ok := stateFloat(settings, "weekly"); ok {
		wk = int(math.Round(v))
	}
	if w >= 680 {
		rx := x + w - 16
		// 每周低额阈值
		Button60(t, tr(i18n.KeyUiQuota201be0efe5), rx-26, y+13, 26, 28, "+", "", ButtonKindSecondary, a.Connected && wk < 95, func() {
			a.sendQuotaConfig60(settings, map[string]any{"weekly": min(95, wk+5)})
		})
		centered60(fmt.Sprintf("%d%%", wk), rx-64, y+13, 38, 28, 12.5, t.text, 500)
		Button60(t, tr(i18n.KeyUiQuota20Ab35d979), rx-90, y+13, 26, 28, "−", "", ButtonKindSecondary, a.Connected && wk > 5, func() {
			a.sendQuotaConfig60(settings, map[string]any{"weekly": max(5, wk-5)})
		})
		label60(tr(i18n.KeyUiQuota205f6199b7), rx-162, y+18, 12, t.secondary, 400, 68)

		rx -= 184
		Button60(t, tr(i18n.KeyUiQuota20A40d7a2d), rx-26, y+13, 26, 28, "+", "", ButtonKindSecondary, a.Connected && fh < 95, func() {
			a.sendQuotaConfig60(settings, map[string]any{"fiveHour": min(95, fh+5)})
		})
		centered60(fmt.Sprintf("%d%%", fh), rx-64, y+13, 38, 28, 12.5, t.text, 500)
		Button60(t, tr(i18n.KeyUiQuota20F3180126), rx-90, y+13, 26, 28, "−", "", ButtonKindSecondary, a.Connected && fh > 5, func() {
			a.sendQuotaConfig60(settings, map[string]any{"fiveHour": max(5, fh-5)})
		})
		label60(tr(i18n.KeyUiQuota2065b46f70), rx-162, y+18, 12, t.secondary, 400, 68)
	}
	return y + h
}

func (a *App) quotaCatalogFilterBar60(t *tokens60, totalCatalog int, x, y, w float32) float32 {
	const h float32 = 44
	card60(t, x, y, w, h, themes.RadiusCard60)
	filters := []string{fmt.Sprintf(tr(i18n.KeyUiQuota20182272a8), totalCatalog), tr(i18n.KeyUiQuota20D475d63a), tr(i18n.KeyUiQuota200181a371), tr(i18n.KeyUiQuota20C46ab0c1)}
	tabX := x + 12
	for i, label := range filters {
		i, label := i, label
		tw := max(float32(76), textWidth60(label, 12.5)+20)
		tabItem60(t, fmt.Sprintf("quota-tab-%d", i), label, label, tabX, y+5, tw, 34, a.quotaTab60 == i, func() {
			a.quotaTab60 = i
		})
		tabX += tw + 4
	}
	if w >= 640 {
		const searchW float32 = 176
		sx := x + w - searchW - 12
		ui.Box().Style(style.Position(style.Absolute), style.Left(sx), style.Top(y+8), style.Width(searchW), style.Height(28), style.Radius(themes.RadiusControl60), style.Background(Col(t.inset)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).
			Children(func() {
				icon60("search", 8, 6.5, 14, t.muted)
				qSig := ui.NewSignal(a.quotaSearch60)
				ui.Effect(func() {
					v := qSig.Get()
					if v != a.quotaSearch60 {
						a.quotaSearch60 = v
						a.requestRebuild()
					}
				})
				ui.TextInputBase(qSig).
					Placeholder(tr(i18n.KeyUiQuota209624e450)).
					Style(style.Position(style.Absolute), style.Left(26), style.Top(5), style.Width(searchW-32), style.Height(18), style.FixedLineHeight(18), style.Font(UIFont), style.FontSize(12), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
					Label(tr(i18n.KeyUiQuota209dda9e2e))
			})
	}
	return y + h
}

// filteredQuotaCatalog20 根据顶部搜索框与当前分类分段筛选全部 41 个来源模板。
func (a *App) filteredQuotaCatalog20(catalog, allReadings []map[string]any) []map[string]any {
	q := strings.ToLower(strings.TrimSpace(a.quotaSearch60))
	out := make([]map[string]any, 0, len(catalog))
	for _, entry := range catalog {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		mode := stateString(entry, "", "mode")
		_, hasAgent := entry["suggestedAgent"]
		suggested := hasAgent && entry["suggestedAgent"] != nil

		if q != "" {
			hay := strings.ToLower(id + " " + name + " " + mode)
			if !strings.Contains(hay, q) {
				continue
			}
		}
		switch a.quotaTab60 {
		case 1: // 本机 Agent
			if mode != "local" && !suggested {
				continue
			}
		case 2: // 聚合中转
			if mode != "relay" && id != "openrouter" {
				continue
			}
		case 3: // 官方 / 网页
			if mode != "key" && mode != "cloud-ak" && mode != "browser" && mode != "custom" {
				continue
			}
		}
		out = append(out, entry)
	}
	return out
}

func quotaModeBadge20(t *tokens60, mode string, suggested bool) (string, uint32) {
	switch mode {
	case "local":
		return tr(i18n.KeyUiQuota206f1cde16), t.green
	case "browser":
		return tr(i18n.KeyUiQuota20E16cc8bc), t.blue
	case "relay":
		return tr(i18n.KeyUiQuota200181a371), t.orange
	case "cloud-ak":
		return tr(i18n.KeyUiQuota202d975c76), t.water
	case "custom":
		return tr(i18n.KeyUiFocusSession60C493338e), t.secondary
	default:
		if suggested {
			return tr(i18n.KeyUiQuota203cdf8356), t.focus
		}
		return tr(i18n.KeyUiQuota205df1d83e), t.focus
	}
}

// quotaCatalogGrid20 将全部 41 个 AI 与 Agent 来源平铺为 4 列卡片，点击任意卡片直接打开对应配置页。
func (a *App) quotaCatalogGrid20(t *tokens60, settings map[string]any, catalog, allReadings []map[string]any, x, y, w float32) float32 {
	if len(catalog) == 0 {
		const h float32 = 96
		card60(t, x, y, w, h, themes.RadiusCard60)
		centered60(tr(i18n.KeyUiQuota20A5a95d64), x, y+34, w, 24, 14, t.secondary, 500)
		return y + h
	}

	readingByProvider := make(map[string]map[string]any, len(allReadings))
	for _, r := range allReadings {
		if p := stateString(r, "", "provider"); p != "" {
			readingByProvider[p] = r
		}
	}

	const gap float32 = 12
	cols := 4
	if w < 760 {
		cols = 2
	} else if w < 940 {
		cols = 3
	}
	cardW := (w - gap*float32(cols-1)) / float32(cols)
	const cardH float32 = 104

	for i, entry := range catalog {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		mode := stateString(entry, "", "mode")
		suggested := stateString(entry, "", "suggestedAgent")
		col, row := i%cols, i/cols
		cx := x + float32(col)*(cardW+gap)
		cy := y + float32(row)*(cardH+gap)

		btn := ui.ButtonBase().Key("quota-cat-"+id).Style(
			style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cardW), style.Height(cardH),
			style.Radius(themes.RadiusCard60), style.Background(Col(t.surface)), style.Cursor(style.CursorPointer),
			style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
			style.Hover(style.Background(Col(t.inset))),
		).Label(tr(i18n.KeyUiQuota2017c7e5f4) + name)
		btn.OnClick(func() {
			v := &a.quotaSources
			v.open = true
			cap := parseQuotaProviderCap(entry)
			if cap.SupportsLocalToggle || !cap.SamplerImplemented {
				v.selected = ""
			} else {
				v.selected = id
				v.mode = mode
				v.title = name
				v.suggestedAgent = suggested
				v.trigger = suggested
				v.triggerPage = quotaAgentPage(suggested)
				v.name, v.site, v.secret, v.accessKey, v.code, v.status = "", "", "", "", "", ""
			}
			a.Refresh()
		})

		badgeText, badgeCol := quotaModeBadge20(t, mode, suggested != "")
		r, connected := readingByProvider[id]

		btn.Children(func() {
			quotaLogo(t.dark, 14, 14, 26, id)
			chip60(t, badgeText, cardW-76, 15, 62, 22, badgeCol, false)
			heading60(name, 14, 48, 13.5, t.text, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
			if connected {
				if pct, ok := quotaPercentValue60(r); ok {
					label60(fmt.Sprintf(tr(i18n.KeyUiQuota2016ce2711), pct), 14, 72, 12, t.green, 500, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
				} else {
					label60(tr(i18n.KeyUiQuota20E8238e10), 14, 72, 12, t.green, 500, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
				}
			} else {
				label60(tr(i18n.KeyUiQuota204583205c), 14, 72, 12, t.blue, 500, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
			}
		})
	}

	rows := (len(catalog) + cols - 1) / cols
	return y + float32(rows)*cardH + float32(rows-1)*gap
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
	const rowH float32 = 60
	const rowGap float32 = 8
	bodyH := float32(52)
	if enabled && len(sessions) > 0 {
		bodyH = float32(len(sessions))*rowH + float32(len(sessions)-1)*rowGap + 14
	} else if !enabled {
		bodyH = 48
	}
	totalH := headerH + bodyH
	card60(t, x, y, w, totalH, themes.RadiusCard60)

	heading60(tr(i18n.KeyUiQuota20D33a2543), x+18, y+14, 14, t.text, 120)
	label60(tr(i18n.KeyUiQuota201ca94474), x+118, y+16, 12, t.muted, 400, max(float32(120), w-296)).Style(style.Overflow(style.Clip))

	Button60(t, tr(i18n.KeyUiQuota200b2c00ff), x+w-146, y+12, 70, 26, tr(i18n.KeyUiExtensions2038108eaa), "", 1, a.Connected && enabled, func() {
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
	renderSubtleToggle(tr(i18n.KeyUiQuota201a5b0f59), "Claude", claudeOn, 76, func() { a.command("aiSessionConfigure", map[string]any{"claude": !claudeOn}) })
	renderSubtleToggle(tr(i18n.KeyUiQuota209df6bfc9), "Codex", codexOn, 72, func() { a.command("aiSessionConfigure", map[string]any{"codex": !codexOn}) })
	renderSubtleToggle(tr(i18n.KeyUiQuota20C623d658), "Gemini", geminiOn, 76, func() { a.command("aiSessionConfigure", map[string]any{"gemini": !geminiOn}) })
	if w >= 540 {
		cx += 8
		renderSubtleToggle(tr(i18n.KeyUiQuota20Ea3bb360), tr(i18n.KeyUiQuota20B3f1ab1a), allowApproval, 88, func() { a.command("aiSessionConfigure", map[string]any{"allowApproval": !allowApproval}) })
		renderSubtleToggle(tr(i18n.KeyUiQuota20C956abae), tr(i18n.KeyUiQuota203682c49e), jumpToWindow, 88, func() { a.command("aiSessionConfigure", map[string]any{"jumpToWindow": !jumpToWindow}) })
	}

	rule60(t, x+18, y+headerH-2, w-36)

	bodyY := y + headerH + 6
	if !enabled {
		label60(tr(i18n.KeyUiQuota20262e81c0), x+18, bodyY+10, 12, t.muted, 400, w-36).Style(style.Overflow(style.Clip))
		return y + totalH
	}
	if len(sessions) == 0 {
		label60(tr(i18n.KeyUiQuota209a4cd67a), x+18, bodyY+12, 12.5, t.secondary, 500, w-36).Style(style.Overflow(style.Clip))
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

		statusLabel := tr(i18n.KeyUiQuota2059424970)
		statusCol := t.green
		switch status {
		case "waiting_approval":
			if promptKind == "question" {
				statusLabel = tr(i18n.KeyIslandAiWaitingReply)
			} else {
				statusLabel = tr(i18n.KeyIslandAiWaitingApproval)
			}
			statusCol = t.orange
		case "compacting":
			statusLabel = tr(i18n.KeyUiQuota2014a84866)
			statusCol = t.blue
		case "stale":
			statusLabel = tr(i18n.KeyIslandAiTimeout)
			statusCol = t.orange
		case "tool_use":
			statusLabel = tr(i18n.KeyIslandAiBadgeToolExec)
			statusCol = t.blue
		case "thinking":
			statusLabel = tr(i18n.KeyUiQuota20138d5364)
			statusCol = t.focus
		}

		btnRight := x + w - 30
		if canFocus {
			btnRight -= 66
			Button60(t, tr(i18n.KeyUiQuota20039baaa2)+title, btnRight, ry+22, 66, 32, tr(i18n.KeyUiQuota20Fccfe0af), "", 1, a.Connected, func() {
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
			Button60(t, tr(i18n.KeyUiQuota20C8500be0)+title, btnRight, ry+22, 66, 32, tr(i18n.KeyUiQuota20Ff9f850d), "", 1, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("handoff"))
			})
			btnRight -= 8
			btnRight -= 60
			Button60(t, tr(i18n.KeyUiQuota20A27fef3d)+title, btnRight, ry+22, 60, 32, tr(i18n.KeyIslandAiDeny), "", 1, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("reject"))
			})
			btnRight -= 8
			btnRight -= 60
			Button60(t, tr(i18n.KeyUiQuota20682701cf)+title, btnRight, ry+22, 60, 32, tr(i18n.KeyUiQuota2062e26d21), "", 0, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("approve"))
			})
			btnRight -= 10
		}

		textMaxW := max(float32(100), btnRight-(x+34))
		heading60(title, x+32, ry+14, 14, t.text, max(float32(80), textMaxW-82)).Style(style.Overflow(style.Clip))
		chip60(t, statusLabel, x+32+min(float32(220), max(float32(80), textMaxW-82)), ry+12, 72, 22, statusCol, false)

		detail := tr(i18n.KeyUiQuota20D3c862d4)
		if feedback != "" {
			detail = feedback
		} else if status == "waiting_approval" && prompt != "" {
			detail = prompt
		} else if tool != "" {
			detail = tr(i18n.KeyUiQuota20162bc5ec) + tool
		}
		label60(detail, x+32, ry+42, 12, t.secondary, 400, textMaxW).Style(style.Overflow(style.Clip))
	}

	return y + totalH
}
