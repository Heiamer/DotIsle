// DotIsle 2.0 × COUI 17 AI 额度与 Agent 全家桶工作台（借鉴 QuotaView / CodexBar 先进设计）。
// 彻底改变“只露 4 个 Agent、其余 37 个藏在弹窗里”的体验：
//  1. 顶部总控卡：监控总开关、Agent 问答上岛、5h/周低额阈值、5 维分类筛选分段、一键刷新。
//  2. 已接入来源实时仪表盘：QuotaView 风格双列大卡，突出大号余量百分比、细分指标、饱满进度条、独立上岛开关与异常重连。
//  3. 全部 41 个 AI & Agent 来源市场：4 列 COUI 17 卡片平铺（支持顶部搜索框与分类分段实时过滤），
//     展示全部本机 Agent、网页扫码、官方 API、聚合中转与自定义来源，点任意卡片直接进入该来源专属配置框。
package ui

import (
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func (a *App) quota20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	state, settings := a.quotaState60()
	catalog := quotaList60(state, "catalog")
	allReadings := quotaReadings60(state)
	readings := a.filteredQuotaReadings60(state)
	const gap float32 = 16
	cursor := y

	// 1. 顶部总控与筛选条
	cursor = a.quotaControlCard20(&t, settings, len(catalog), len(allReadings), allReadings, x, cursor, w) + gap

	// 1.5 AI 编程会话追踪与交互审批（Claude Code / Codex CLI / Gemini CLI）
	cursor = a.quotaSessions60(&t, x, cursor, w) + gap

	// 2. 已接入来源实时监控仪表盘（QuotaView 级大卡）
	if len(readings) > 0 {
		cursor = couiCategory60(&t, fmt.Sprintf("实时额度监控（已接入 %d 个）", len(readings)), x, cursor, w)
		cursor = a.quotaActiveDashboard20(&t, settings, readings, x, cursor, w) + gap
	} else if len(allReadings) == 0 {
		cursor = a.quotaEmptyBanner20(&t, settings, x, cursor, w) + gap
	}

	// 3. 全部 41 个 AI & Agent 来源市场（支持顶部搜索框与分类实时过滤，点击一键直达接入）
	filteredCatalog := a.filteredQuotaCatalog20(catalog, allReadings)
	cursor = couiCategory60(&t, fmt.Sprintf("全部支持的 AI 与 Agent 来源（%d / %d · 点击一键接入）", len(filteredCatalog), len(catalog)), x, cursor, w)
	cursor = a.quotaCatalogGrid20(&t, settings, filteredCatalog, allReadings, x, cursor, w)
	return cursor
}

func (a *App) quotaControlCard20(t *tokens60, settings map[string]any, totalCatalog, totalConnected int, all []map[string]any, x, y, w float32) float32 {
	const h float32 = 112
	card60(t, x, y, w, h, themes.RadiusCard60)

	enabled := settings["enabled"] == true
	codexQ := settings["codexQuestions"] == true
	label60("AI 额度监控", x+22, y+20, 14, t.text, 500, 96)
	toggle60(t, x+118, y+18, enabled, func() {
		if a.Connected {
			a.sendQuotaConfig60(settings, map[string]any{"enabled": !enabled})
		}
	}).Disabled(!a.Connected)

	label60("Agent 问答上岛", x+184, y+20, 14, t.text, 500, 114)
	toggle60(t, x+298, y+18, codexQ, func() {
		if a.Connected {
			a.sendQuotaConfig60(settings, map[string]any{"codexQuestions": !codexQ})
		}
	}).Disabled(!a.Connected)

	soon := 20
	if v, ok := stateFloat(settings, "fiveHour"); ok {
		soon = int(math.Round(v))
	}
	week := 10
	if v, ok := stateFloat(settings, "weekly"); ok {
		week = int(math.Round(v))
	}
	rightX := x + w - 22
	Button60(t, "周加", rightX-28, y+16, 28, 26, "+", "", 1, a.Connected && week < 95, func() {
		a.sendQuotaConfig60(settings, map[string]any{"weekly": min(95, week+5)})
	})
	Button60(t, "周减", rightX-60, y+16, 28, 26, "-", "", 1, a.Connected && week > 5, func() {
		a.sendQuotaConfig60(settings, map[string]any{"weekly": max(5, week-5)})
	})
	rightLabel60(fmt.Sprintf("周≤%d%%", week), rightX-136, y+20, 70, 12, t.secondary, false)

	Button60(t, "5h加", rightX-176, y+16, 28, 26, "+", "", 1, a.Connected && soon < 95, func() {
		a.sendQuotaConfig60(settings, map[string]any{"fiveHour": min(95, soon+5)})
	})
	Button60(t, "5h减", rightX-208, y+16, 28, 26, "-", "", 1, a.Connected && soon > 5, func() {
		a.sendQuotaConfig60(settings, map[string]any{"fiveHour": max(5, soon-5)})
	})
	rightLabel60(fmt.Sprintf("5h≤%d%%", soon), rightX-284, y+20, 70, 12, t.secondary, false)

	rule60(t, x+22, y+56, w-44)

	// 4 维真实筛选（与既有 quotaTab60 语义兼容：0=全部, 1=本机 Agent, 2=聚合中转, 3=官方 API/网页）
	filters := []string{fmt.Sprintf("全部 %d", totalCatalog), "本机 Agent", "聚合中转", "官方 / 网页"}
	segmented60(t, filters, x+22, y+68, min(float32(360), w-260), 32, a.quotaTab60, func(i int) {
		a.quotaTab60 = i
	})
	needsAuth := 0
	for _, row := range all {
		if quotaNeedsAuth60(stateString(row, "", "status")) {
			needsAuth++
		}
	}
	if needsAuth > 0 {
		chip60(t, fmt.Sprintf("%d 个需重连", needsAuth), x+w-224, y+72, 92, 24, t.red, false)
	} else {
		rightLabel60(fmt.Sprintf("已连 %d / %d", totalConnected, totalCatalog), x+w-224, y+76, 92, 12, t.secondary, false)
	}
	Button60(t, "立即刷新全部", x+w-122, y+68, 100, 32, "刷新全部", "", 1, true, func() {
		a.command("aiQuotaRefresh", nil)
	})
	return y + h
}

func (a *App) quotaEmptyBanner20(t *tokens60, settings map[string]any, x, y, w float32) float32 {
	const h float32 = 88
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60("尚未接入任何 AI 额度来源", x+22, y+18, 15, t.text, 260)
	label60("在下方 41 个来源卡片中点击任意 Agent、官方 API 或中转站即可一键配置上岛", x+22, y+44, 12, t.secondary, 400, w-200).Style(style.Overflow(style.Clip))
	if settings["enabled"] != true {
		Button60(t, "启用监控", x+w-146, y+26, 124, 36, "启用额度监控", "", 0, true, func() {
			a.sendQuotaConfig60(settings, map[string]any{"enabled": true})
		})
	}
	return y + h
}

// quotaActiveDashboard20 以 QuotaView 风格双列实时大卡展示已接入来源（大号百分比 + 进度条 + 上岛开关 + 重连）。
func (a *App) quotaActiveDashboard20(t *tokens60, settings map[string]any, readings []map[string]any, x, y, w float32) float32 {
	const gap float32 = 14
	cols := 2
	if w >= 980 && len(readings) >= 3 {
		cols = 3
	} else if w < 640 {
		cols = 1
	}
	cardW := (w - gap*float32(cols-1)) / float32(cols)
	const cardH float32 = 136

	for i, row := range readings {
		col, r := i%cols, i/cols
		cx := x + float32(col)*(cardW+gap)
		cy := y + float32(r)*(cardH+gap)
		card60(t, cx, cy, cardW, cardH, themes.RadiusCard60)

		provider := stateString(row, "", "provider")
		name := stateString(row, "未命名来源", "name")
		plan := stateString(row, "", "plan")
		status := stateString(row, "等待更新", "status")
		bad := quotaNeedsAuth60(status)
		detail := quotaDetailText60(row)
		if bad {
			detail = status
		} else if plan != "" && detail != plan {
			detail = plan + " · " + detail
		}

		// 顶部：Logo + 名称 + 右上角独立上岛开关或配置按钮
		quotaLogo(t.dark, cx+18, cy+16, 32, provider)
		heading60(name, cx+60, cy+14, 15, t.text, cardW-148).Style(style.Overflow(style.Clip))
		subColor := t.secondary
		if bad {
			subColor = t.red
		}
		label60(detail, cx+60, cy+36, 12, subColor, 400, cardW-148).Style(style.Overflow(style.Clip))

		if _, hasToggle := quotaIslandSettingKey60(provider); hasToggle {
			a.quotaIslandToggle60(t, provider, settings, cx+cardW-58, cy+18)
		} else {
			btnLabel := "配置"
			btnKind := 1
			if bad {
				btnLabel = "重连"
				btnKind = 0
			}
			Button60(t, btnLabel+" "+name, cx+cardW-84, cy+16, 66, 28, btnLabel, "", btnKind, true, func() {
				a.quotaSources.open = true
				a.Refresh()
			})
		}

		// 下半：大号余量百分比 + 饱满 COUI 17 进度条
		pct, known := quotaPercentValue60(row)
		if bad {
			known = false
		}
		barColor := t.blue
		if known {
			if pct < 10 {
				barColor = t.red
			} else if pct < 30 {
				barColor = t.orange
			}
			heading60(fmt.Sprintf("%d%%", pct), cx+18, cy+68, 22, barColor, 88)
			rightLabel60("剩余可用额度", cx+cardW-118, cy+76, 100, 12, t.muted, false)
			progressBar60(t, cx+18, cy+104, cardW-36, 10, float64(pct)/100, barColor, t.inset)
		} else {
			label60(status, cx+18, cy+76, 13, subColor, 500, cardW-120).Style(style.Overflow(style.Clip))
			if bad {
				Button60(t, "立即重连 "+name, cx+cardW-96, cy+72, 78, 30, "去授权", "", 0, true, func() {
					a.quotaSources.open = true
					a.Refresh()
				})
			}
			progressBar60(t, cx+18, cy+106, cardW-36, 8, 0, t.muted, t.inset)
		}
	}

	rows := (len(readings) + cols - 1) / cols
	return y + float32(rows)*cardH + float32(rows-1)*gap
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
		return "本机免配", t.green
	case "browser":
		return "网页登录", t.blue
	case "relay":
		return "聚合中转", t.orange
	case "cloud-ak":
		return "云账单", t.water
	case "custom":
		return "自定义", t.secondary
	default:
		if suggested {
			return "Agent 联动", t.focus
		}
		return "API 密钥", t.focus
	}
}

// quotaCatalogGrid20 将全部 41 个 AI 与 Agent 来源平铺为 4 列 COUI 17 卡片，点击任意卡片直接打开对应配置页。
func (a *App) quotaCatalogGrid20(t *tokens60, settings map[string]any, catalog, allReadings []map[string]any, x, y, w float32) float32 {
	if len(catalog) == 0 {
		const h float32 = 104
		card60(t, x, y, w, h, themes.RadiusCard60)
		centered60("没有匹配的 AI 额度来源", x, y+38, w, 24, 14, t.secondary, 500)
		return y + h
	}

	// 索引已接入状态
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
	const cardH float32 = 106

	for i, entry := range catalog {
		id := stateString(entry, "", "id")
		name := stateString(entry, id, "name")
		mode := stateString(entry, "", "mode")
		suggested := stateString(entry, "", "suggestedAgent")
		col, row := i%cols, i/cols
		cx := x + float32(col)*(cardW+gap)
		cy := y + float32(row)*(cardH+gap)

		// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(cardW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.surface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		btn := ui.ButtonBase().Key("quota-cat-"+id).Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cardW), style.Height(cardH), style.Radius(20), style.Background(Col(t.surface)), style.Cursor(style.CursorPointer)).Label("接入 " + name)
		if !t.dark && t.spec.HasSurfaceShadow {
			// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
			btn.Style(style.Shadow(style.BoxShadow{X: 0, Y: 2, Blur: 8, Spread: 0, Color: AlphaCol(0x000000, 0.03)}))
		}
		btn.Style(style.Hover(style.Background(Col(t.rowActive))))
		btn.OnClick(func() {
			v := &a.quotaSources
			v.open = true
			cap := parseQuotaProviderCap(entry)
			if cap.SupportsLocalToggle || !cap.SamplerImplemented {
				// 本机来源与未完成原生转译的来源都不预选进入表单：
				// 后者提交必被 addQuotaSource 拦截，预选只会暴露死表单路径。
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
			quotaLogo(t.dark, 14, 14, 28, id)
			chip60(t, badgeText, cardW-76, 16, 62, 22, badgeCol, false)
			heading60(name, 14, 50, 14, t.text, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
			if connected {
				if pct, ok := quotaPercentValue60(r); ok {
					label60(fmt.Sprintf("● 已接入 · 剩 %d%%", pct), 14, 74, 12, t.green, 500, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
				} else {
					label60("● 已接入 · 点击管理 ›", 14, 74, 12, t.green, 500, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
				}
			} else {
				label60("点击一键接入 ›", 14, 74, 12, t.blue, 500, cardW-28).Style(style.Overflow(style.Clip)).IgnoreInput(true)
			}
		})
	}

	rows := (len(catalog) + cols - 1) / cols
	return y + float32(rows)*cardH + float32(rows-1)*gap
}

// quotaSessions60 以 COUI 17 桌面大卡呈现本地 AI 编程会话追踪、实时状态与交互审批控制。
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

	const headerH float32 = 104
	const rowH float32 = 76
	const rowGap float32 = 10
	bodyH := float32(64)
	if enabled && len(sessions) > 0 {
		bodyH = float32(len(sessions))*rowH + float32(len(sessions)-1)*rowGap + 16
	} else if !enabled {
		bodyH = 56
	}
	totalH := headerH + bodyH
	card60(t, x, y, w, totalH, themes.RadiusCard60)

	// 顶部标题与总开关
	heading60("AI 会话追踪", x+22, y+18, 15, t.text, 140)
	subText := "实时追踪本机 Claude Code / Codex CLI / Gemini CLI 会话，支持上岛交互审批与一键跳回终端"
	label60(subText, x+22, y+40, 12, t.secondary, 400, max(float32(120), w-220)).Style(style.Overflow(style.Clip))

	Button60(t, "刷新会话", x+w-158, y+16, 74, 30, "刷新", "", 1, a.Connected && enabled, func() {
		a.command("aiSessionRefresh", nil)
	})
	toggle60(t, x+w-66, y+18, enabled, func() {
		if a.Connected {
			a.command("aiSessionConfigure", map[string]any{"enabled": !enabled})
		}
	}).Disabled(!a.Connected)

	// 追踪 Agent 筛选胶囊 + 能力开关
	chipY := y + 66
	cx := x + 22
	agentChips := []struct {
		key   string
		label string
		text  string
		on    bool
		w     float32
	}{
		{"claude", "追踪 Claude", "Claude", claudeOn, 72},
		{"codex", "追踪 Codex", "Codex", codexOn, 68},
		{"gemini", "追踪 Gemini", "Gemini", geminiOn, 72},
	}
	for _, ac := range agentChips {
		kind := 1
		if ac.on {
			kind = 0
		}
		k, nextVal := ac.key, !ac.on
		Button60(t, ac.label, cx, chipY, ac.w, 26, ac.text, "", kind, a.Connected, func() {
			a.command("aiSessionConfigure", map[string]any{k: nextVal})
		})
		cx += ac.w + 8
	}
	if w >= 540 {
		Button60(t, "上岛交互审批", cx+4, chipY, 96, 26, "交互审批", "", map[bool]int{true: 0, false: 1}[allowApproval], a.Connected, func() {
			a.command("aiSessionConfigure", map[string]any{"allowApproval": !allowApproval})
		})
		Button60(t, "允许跳回窗口", cx+108, chipY, 96, 26, "跳回窗口", "", map[bool]int{true: 0, false: 1}[jumpToWindow], a.Connected, func() {
			a.command("aiSessionConfigure", map[string]any{"jumpToWindow": !jumpToWindow})
		})
	}

	rule60(t, x+22, y+headerH-2, w-44)

	bodyY := y + headerH + 8
	if !enabled {
		label60("开启后将仅在检测到真实运行中的本地 AI 编码 Agent 进程与活跃会话时上岛展示", x+22, bodyY+12, 12, t.muted, 400, w-44).Style(style.Overflow(style.Clip))
		return y + totalH
	}
	if len(sessions) == 0 {
		label60("未检测到运行中的本地 AI 编码 Agent", x+22, bodyY+16, 13, t.secondary, 500, w-44).Style(style.Overflow(style.Clip))
		return y + totalH
	}

	for i, s := range sessions {
		ry := bodyY + float32(i)*(rowH+rowGap)
		// TODO(mygo 1.0): .Top(ry) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+18), style.Top(ry), style.Width(w-36), style.Height(rowH), style.Radius(16), style.Background(Col(t.inset)))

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

		// 右侧操作按钮组
		btnRight := x + w - 30
		if canFocus {
			btnRight -= 66
			Button60(t, "跳回 "+title, btnRight, ry+22, 66, 32, "跳回", "", 1, a.Connected, func() {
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
			Button60(t, "交还终端 "+title, btnRight, ry+22, 66, 32, "交还", "", 1, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("handoff"))
			})
			btnRight -= 8
			btnRight -= 60
			Button60(t, "拒绝 "+title, btnRight, ry+22, 60, 32, "拒绝", "", 1, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("reject"))
			})
			btnRight -= 8
			btnRight -= 60
			Button60(t, "批准 "+title, btnRight, ry+22, 60, 32, "批准", "", 0, a.Connected, func() {
				a.command("aiSessionRespond", makeRespondArgs("approve"))
			})
			btnRight -= 10
		}

		textMaxW := max(float32(100), btnRight-(x+34))
		heading60(title, x+32, ry+14, 14, t.text, max(float32(80), textMaxW-82)).Style(style.Overflow(style.Clip))
		chip60(t, statusLabel, x+32+min(float32(220), max(float32(80), textMaxW-82)), ry+12, 72, 22, statusCol, false)

		detail := "活跃会话监听中"
		if feedback != "" {
			detail = feedback
		} else if status == "waiting_approval" && prompt != "" {
			detail = prompt
		} else if tool != "" {
			detail = "当前工具：" + tool
		}
		label60(detail, x+32, ry+42, 12, t.secondary, 400, textMaxW).Style(style.Overflow(style.Clip))
	}

	return y + totalH
}
