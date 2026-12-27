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

	cursor = a.quotaControlCard20(&t, settings, len(catalog), len(allReadings), allReadings, x, cursor, w) + gap

	if len(readings) > 0 {
		cursor = couiCategory60(&t, fmt.Sprintf("已接入的额度 · %d", len(readings)), x, cursor, w)
		cursor = a.quotaActiveDashboard20(&t, settings, readings, x, cursor, w) + gap
	} else if len(allReadings) == 0 {
		cursor = a.quotaEmptyBanner20(&t, settings, x, cursor, w) + gap
	}

	cursor = a.quotaSessions60(&t, x, cursor, w) + gap

	filteredCatalog := a.filteredQuotaCatalog20(catalog, allReadings)
	cursor = couiCategory60(&t, fmt.Sprintf("可接入的来源 · %d / %d", len(filteredCatalog), len(catalog)), x, cursor, w)
	cursor = a.quotaCatalogGrid20(&t, settings, filteredCatalog, allReadings, x, cursor, w)
	return cursor
}

func (a *App) quotaControlCard20(t *tokens60, settings map[string]any, totalCatalog, totalConnected int, all []map[string]any, x, y, w float32) float32 {
	const rowH = themes.RowHeight56
	const h = 2*rowH + 48
	const pad = themes.CardPad60
	card60(t, x, y, w, h, themes.RadiusCard60)

	enabled := settings["enabled"] == true
	codexQ := settings["codexQuestions"] == true
	half := w / 2
	for i, row := range [...]struct {
		title, detail, key string
		on                 bool
	}{
		{"AI 额度监控", "余量偏低时在灵动岛提醒", "enabled", enabled},
		{"Agent 问答上岛", "在灵动岛直接回复 Agent 的提问", "codexQuestions", codexQ},
	} {
		left := x + float32(i)*half
		label60(row.title, left+pad, y+10, 13.5, t.text, 500, half-90)
		label60(row.detail, left+pad, y+31, 12, t.muted, 400, half-90)
		toggle60(t, left+half-pad-36, y+(rowH-24)/2, row.on, func() {
			a.sendQuotaConfig60(settings, map[string]any{row.key: !row.on})
		}).Label(row.title).Disabled(!a.Connected)
	}
	rule60(t, x+pad, y+rowH, w-2*pad)

	for i, row := range [...]struct {
		title, key, more, less string
		value                  int
	}{
		{"5 小时余量低于", "fiveHour", "5h加", "5h减", 20},
		{"每周余量低于", "weekly", "周加", "周减", 10},
	} {
		left, top := x+float32(i)*half, y+rowH
		value := row.value
		if v, ok := stateFloat(settings, row.key); ok {
			value = int(math.Round(v))
		}
		label60(row.title, left+pad, top+20, 13, t.secondary, 400, 120)
		right, by := left+half-pad, top+(rowH-28)/2
		Button60(t, row.less, right-104, by, 28, 28, "−", "", ButtonKindSecondary, a.Connected && value > 5, func() {
			a.sendQuotaConfig60(settings, map[string]any{row.key: max(5, value-5)})
		}).Label(row.title + "，减少")
		centered60(fmt.Sprintf("%d%%", value), right-76, by, 48, 28, 13, t.text, 500)
		Button60(t, row.more, right-28, by, 28, 28, "+", "", ButtonKindSecondary, a.Connected && value < 95, func() {
			a.sendQuotaConfig60(settings, map[string]any{row.key: min(95, value+5)})
		}).Label(row.title + "，增加")
	}
	rule60(t, x+pad, y+2*rowH, w-2*pad)
	// The filter row below was laid out for a 96-high card.
	y += h - 96

	filters := []string{fmt.Sprintf("全部 %d", totalCatalog), "本机 Agent", "聚合中转", "官方 / 网页"}
	tabX := x + 18
	for i, label := range filters {
		i, label := i, label
		tw := max(float32(74), textWidth60(label, 13)+24)
		tabItem60(t, fmt.Sprintf("quota-tab-%d", i), label, label, tabX, y+56, tw, 34, a.quotaTab60 == i, func() {
			a.quotaTab60 = i
		})
		tabX += tw + 4
	}
	needsAuth := 0
	for _, row := range all {
		if quotaNeedsAuth60(stateString(row, "", "status")) {
			needsAuth++
		}
	}
	// 内容区内置精简来源过滤输入（替代原顶栏双搜索框）
	searchW := float32(168)
	if w >= 780 {
		sx := x + w - 108 - searchW - 10
		ui.Box().Style(style.Position(style.Absolute), style.Left(sx), style.Top(y+59), style.Width(searchW), style.Height(28), style.Radius(themes.RadiusControl60), style.Background(Col(t.inset)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).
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
					Placeholder(fmt.Sprintf("筛选 %d 个来源…", totalCatalog)).
					Style(style.Position(style.Absolute), style.Left(26), style.Top(5), style.Width(searchW-32), style.Height(18), style.FixedLineHeight(18), style.Font(UIFont), style.FontSize(12), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
					Label("搜索 AI 额度来源")
			})
	} else if needsAuth > 0 {
		chip60(t, fmt.Sprintf("%d 个需重连", needsAuth), x+w-208, y+63, 88, 22, t.red, false)
	} else {
		rightLabel60(fmt.Sprintf("已连 %d / %d", totalConnected, totalCatalog), x+w-208, y+66, 88, 12, t.secondary, false)
	}
	Button60(t, "立即刷新全部", x+w-108, y+59, 90, 28, "刷新全部", "", 1, true, func() {
		a.command("aiQuotaRefresh", nil)
	})
	return y + 96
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

// quotaActiveDashboard20 以精密 3 列工业数据卡展示已接入来源：左上品牌图标+名、右上极细状态药丸、中间等宽数字行+4px 精密进度条、底部 1px 分隔线与操作行。
func (a *App) quotaActiveDashboard20(t *tokens60, settings map[string]any, readings []map[string]any, x, y, w float32) float32 {
	const gap float32 = 12
	cols := 3
	if w < 720 {
		cols = 1
	} else if w < 940 {
		cols = 2
	}
	cardW := (w - gap*float32(cols-1)) / float32(cols)
	const cardH float32 = 152
	state, _ := a.quotaState60()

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

		// 顶部：24px 品牌标 + 名称 + 右上角低饱和状态药丸
		quotaLogo(t.dark, cx+14, cy+14, 24, provider)
		heading60(name, cx+46, cy+15, 14, t.text, cardW-128).Style(style.Overflow(style.Clip))
		pillText := "正常"
		pillCol := t.green
		if bad {
			pillText = "需重连"
			pillCol = t.red
		}
		pillW := textWidth60(pillText, 12) + 20
		chip60(t, pillText, cx+cardW-14-pillW, cy+15, pillW, 21, pillCol, false)

		// 中间 Key-Value 等宽数据行 + 4px 精密进度条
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
			label60("可用余量", cx+14, cy+50, 12, t.muted, 400, 76)
			rightLabel60(fmt.Sprintf("%d%%", pct), cx+cardW-96, cy+48, 82, 15, barColor, true)
			label60(detail, cx+14, cy+72, 12, t.secondary, 400, cardW-28).Style(style.Overflow(style.Clip))
			progressBar60(t, cx+14, cy+96, cardW-28, 4, float64(pct)/100, barColor, t.inset)
		} else {
			label60("当前状态", cx+14, cy+50, 12, t.muted, 400, 76)
			rightLabel60(status, cx+96, cy+50, cardW-110, 12, boolColor(bad, t.red, t.secondary), false)
			label60(detail, cx+14, cy+72, 12, t.secondary, 400, cardW-28).Style(style.Overflow(style.Clip))
			progressBar60(t, cx+14, cy+96, cardW-28, 4, 0, t.muted, t.inset)
		}

		// 底部 1px 发丝分隔线 + 自动上岛开关 / 细框配置按钮
		rule60(t, cx+14, cy+108, cardW-28)
		if _, hasToggle := quotaIslandSettingKeyFromState60(state, provider); hasToggle {
			label60("自动上岛", cx+14, cy+121, 12, t.secondary, 400, 72)
			a.quotaIslandToggle60(t, provider, settings, cx+cardW-50, cy+117)
		} else {
			label60("仅在此查看", cx+14, cy+121, 12, t.muted, 400, 80)
			btnLabel := "立即检测"
			btnKind := 1
			if bad {
				btnLabel = "去授权"
				btnKind = 0
			}
			Button60(t, btnLabel+" "+name, cx+cardW-84, cy+116, 70, 26, btnLabel, "", btnKind, true, func() {
				a.quotaSources.open = true
				a.Refresh()
			})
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

		btn := ui.ButtonBase().Key("quota-cat-"+id).Style(
			style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cardW), style.Height(cardH),
			style.Radius(themes.RadiusCard60), style.Background(Col(t.surface)), style.Cursor(style.CursorPointer),
			style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
			style.Hover(style.Background(Col(t.inset))),
		).Label("接入 " + name)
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

	// 顶部标题与总开关
	heading60("AI 会话追踪", x+18, y+14, 14, t.text, 120)
	label60("实时追踪本机 Claude / Codex / Gemini 会话与 HTTP Hook 交互审批", x+118, y+16, 12, t.muted, 400, max(float32(120), w-296)).Style(style.Overflow(style.Clip))

	Button60(t, "刷新会话", x+w-146, y+12, 70, 26, "刷新", "", 1, a.Connected && enabled, func() {
		a.command("aiSessionRefresh", nil)
	})
	toggle60(t, x+w-58, y+13, enabled, func() {
		if a.Connected {
			a.command("aiSessionConfigure", map[string]any{"enabled": !enabled})
		}
	}).Disabled(!a.Connected)

	// 克制发丝细框小开关标签（告别 5 块刺眼大黄砖！）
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
		label60("开启后将仅在检测到真实运行中的本地 AI 编码 Agent 进程与活跃会话时上岛展示", x+18, bodyY+10, 12, t.muted, 400, w-36).Style(style.Overflow(style.Clip))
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
