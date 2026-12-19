// C — DotIsle 1.0 AI 额度扩展页（§6.2 合并单表）。
// 默认关闭，所有读数与来源模板来自原生快照；来源弹窗沿用既有 quotaSources，
// 页面不读取或展示明文密钥、Cookie 或令牌。
package ui

import (
	"fmt"
	"math"
	"sort"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

type quotaCatalogMeta60 struct {
	mode      string
	suggested bool
}

type quotaReadingRow60 struct {
	raw       map[string]any
	provider  string
	name      string
	plan      string
	status    string
	statusBad bool
	percent   int
	known     bool
	sortKey   int
	detail    string
}

type quotaViewCache60 struct {
	baseValid    bool
	baseRev      uint64
	catalogCount int
	catalogIndex map[string]quotaCatalogMeta60
	allRaw       []map[string]any
	allRows      []quotaReadingRow60
	needsAuth    int
	baseBuilds   int

	filterValid  bool
	filterRev    uint64
	filterQuery  string
	filterTab    int
	filteredRows []quotaReadingRow60
	filteredRaw  []map[string]any
	filterBuilds int
}

var providerBadgeColors60 = map[string]uint32{
	"antigravity": 0x1E88E5, "codex": 0x1C1C1E, "claude": 0xD97757, "cursor": 0x5B5B60,
	"gemini": 0x4285F4, "openrouter": 0x2F8F6B, "newapi": 0x7C4DFF, "deepseek": 0x4D6BFE,
}

var providerBadgePalette60 = [6]uint32{0x0A84FF, 0x30B0C7, 0xAF52DE, 0xFF9F0A, 0x34C759, 0xFF375F}

var providerBadgeLabels60 = map[string]string{
	"antigravity": "A", "claude": "C", "gemini": "G", "openrouter": "R",
	"newapi": "N", "deepseek": "D",
}

func (a *App) ensureQuotaBase60(state map[string]any) *quotaViewCache60 {
	if a.quotaCache60.baseValid && a.quotaCache60.baseRev == a.aiQuotaRev {
		return &a.quotaCache60
	}
	catalog := quotaList60(state, "catalog")
	catalogIndex := make(map[string]quotaCatalogMeta60, len(catalog))
	for _, entry := range catalog {
		id := stateString(entry, "", "id")
		if id == "" {
			continue
		}
		if _, exists := catalogIndex[id]; exists {
			continue
		}
		_, hasSuggested := entry["suggestedAgent"]
		suggested := hasSuggested && entry["suggestedAgent"] != nil
		catalogIndex[id] = quotaCatalogMeta60{
			mode:      stateString(entry, "", "mode"),
			suggested: suggested,
		}
	}
	allRaw := quotaReadings60(state)
	allRows := make([]quotaReadingRow60, len(allRaw))
	needsAuth := 0
	for i, row := range allRaw {
		status := stateString(row, "等待更新", "status")
		statusBad := quotaNeedsAuth60(stateString(row, "", "status"))
		if statusBad {
			needsAuth++
		}
		percent, known := quotaPercentValue60(row)
		sortKey := -1
		if known {
			sortKey = percent
		}
		allRows[i] = quotaReadingRow60{
			raw:       row,
			provider:  stateString(row, "", "provider"),
			name:      stateString(row, "未命名来源", "name"),
			plan:      stateString(row, "", "plan"),
			status:    status,
			statusBad: statusBad,
			percent:   percent,
			known:     known,
			sortKey:   sortKey,
			detail:    quotaDetailText60(row),
		}
	}
	a.quotaCache60.baseValid = true
	a.quotaCache60.baseRev = a.aiQuotaRev
	a.quotaCache60.catalogCount = len(catalog)
	a.quotaCache60.catalogIndex = catalogIndex
	a.quotaCache60.allRaw = allRaw
	a.quotaCache60.allRows = allRows
	a.quotaCache60.needsAuth = needsAuth
	a.quotaCache60.baseBuilds++
	a.quotaCache60.filterValid = false
	return &a.quotaCache60
}

func (a *App) ensureQuotaFiltered60(state map[string]any) *quotaViewCache60 {
	cache := a.ensureQuotaBase60(state)
	if cache.filterValid &&
		cache.filterRev == a.aiQuotaRev &&
		cache.filterQuery == a.quotaSearch60 &&
		cache.filterTab == a.quotaTab60 {
		return cache
	}
	query := strings.ToLower(strings.TrimSpace(a.quotaSearch60))
	filteredRows := make([]quotaReadingRow60, 0, len(cache.allRows))
	for _, row := range cache.allRows {
		if query != "" {
			name := strings.ToLower(stateString(row.raw, "", "name"))
			provider := strings.ToLower(row.provider)
			if !strings.Contains(name, query) && !strings.Contains(provider, query) {
				continue
			}
		}
		if !quotaTabMatchesMeta60(a.quotaTab60, cache.catalogIndex[row.provider]) {
			continue
		}
		filteredRows = append(filteredRows, row)
	}
	sort.SliceStable(filteredRows, func(i, j int) bool {
		return filteredRows[i].sortKey > filteredRows[j].sortKey
	})
	filteredRaw := make([]map[string]any, len(filteredRows))
	for i, row := range filteredRows {
		filteredRaw[i] = row.raw
	}
	cache.filterValid = true
	cache.filterRev = a.aiQuotaRev
	cache.filterQuery = a.quotaSearch60
	cache.filterTab = a.quotaTab60
	cache.filteredRows = filteredRows
	cache.filteredRaw = filteredRaw
	cache.filterBuilds++
	return cache
}

func quotaTabMatchesMeta60(tab int, meta quotaCatalogMeta60) bool {
	switch tab {
	case 0:
		return true
	case 1:
		return meta.mode == "local" || meta.suggested
	case 2:
		return meta.mode == "relay"
	case 3:
		return meta.mode == "key" || meta.mode == "cloud-ak" || meta.mode == "browser" || meta.mode == "custom"
	}
	return true
}

func (a *App) quotaState60() (map[string]any, map[string]any) {
	state, _ := a.State["aiQuota"].(map[string]any)
	settings, _ := state["settings"].(map[string]any)
	return state, settings
}

// quotaHeader60 保持空置，将搜索框与“添加来源”按钮下沉至工具栏行以避开窗口三键。
func (a *App) quotaHeader60(c *ui.Context, t *tokens60, right float32) {
	state, _ := a.quotaState60()
	base := a.ensureQuotaBase60(state)
	const addW, searchW = 95, 210
	sy := float32(19)
	sx := right - addW - 12 - searchW
	ui.Box(c).Absolute().Left(sx).Top(sy).Width(searchW).Height(30).Radius(8).
		Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).
		Children(func() {
			icon60(c, "search", 11, 7.5, 15, t.muted)
			placeholder := fmt.Sprintf("搜索 %d 个来源…", base.catalogCount)
			MinHitTarget(ui.TextInputBase(c, &a.quotaSearch60).Absolute().Left(32).Top(0).Width(searchW-42).Height(30).FixedLineHeight(18).
				Font(UIFont).FontSize(12).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).
				Placeholder(placeholder).Label("搜索 AI 额度来源"))
		})
	Button60(c, t, "添加来源", right-addW, sy, addW, 30, "添加来源", "add", 0, true, func() {
		a.quotaSources.open = true
		a.Refresh()
	}).Radius(15)
}

func (a *App) quota60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
	state, settings := a.quotaState60()
	cache := a.ensureQuotaFiltered60(state)
	readings := cache.filteredRows
	total := cache.catalogCount

	filters := []string{
		fmt.Sprintf("全部 %d", total),
		"本机 Agent",
		"聚合中转",
		"官方 API",
	}
	ts := textScale(c)
	segW := min(w, float32(317)*ts)
	segH := float32(32)
	if ts > 1.01 {
		segH = max(segH, LineHeight(13*ts)+10)
	}
	segmented60(c, &t, filters, x, y, segW, segH, a.quotaTab60, func(i int) {
		a.quotaTab60 = i
	})
	all := cache.allRaw
	tableY := y + segH + 14
	if cache.needsAuth > 0 {
		if w-segW >= 188*ts {
			rightLabel60(c, fmt.Sprintf("%d 个来源需重新授权", cache.needsAuth), x+w-176*ts, y+8, 176*ts, 12, t.red, false)
		} else {
			label60(c, fmt.Sprintf("%d 个来源需重新授权", cache.needsAuth), x, tableY, 12, t.red, 500, w)
			tableY += LineHeight(12*ts) + 8
		}
	}

	rowH := float32(52) * ts
	tableH := max(float32(628), float32(115)*ts+float32(len(readings))*rowH)
	showAgentCards := w/ts >= 840
	if showAgentCards {
		leftW := (w - 16) * 320 / 950
		a.quotaAgents60(c, &t, x, tableY, leftW, settings, all)
		a.quotaRules60(c, &t, x, tableY+299, leftW, settings)
		x, w = x+leftW+16, w-leftW-16
		a.quotaSourcesCard60(c, &t, x, tableY, w, tableH, state, total, settings, readings, false)
		return tableY + tableH
	}
	// Narrow or zoomed viewport: stack cards in a single vertical scroll flow.
	a.quotaAgents60(c, &t, x, tableY, w, settings, all)
	rulesY := tableY + 299
	a.quotaRules60(c, &t, x, rulesY, w, settings)
	sourcesY := rulesY + 264
	a.quotaSourcesCard60(c, &t, x, sourcesY, w, tableH, state, total, settings, readings, true)
	return sourcesY + tableH
}

func (a *App) quotaAgents60(c *ui.Context, t *tokens60, x, y, w float32, settings map[string]any, readings []map[string]any) {
	card60(c, t, x, y, w, 285, 14)
	heading60(c, "本机 Agent 自动上岛", x+20, y+18, 14, t.text, w-40)
	label60(c, "零配置读取本地认证与实时余量", x+20, y+39, 12, t.secondary, 400, w-40)
	agents := [][2]string{{"antigravity", "Antigravity"}, {"codex", "Codex CLI"}, {"claude", "Claude Code"}, {"cursor", "Cursor"}}
	for i, agent := range agents {
		rowY := y + 64 + float32(i)*52
		providerBadge60(c, t, x+20, rowY+9, 28, agent[0], agent[1])
		label60(c, agent[1], x+58, rowY+4, 13, t.text, 600, w-130)
		detail, ink := "等待连接", t.secondary
		for _, row := range readings {
			if stateString(row, "", "provider") != agent[0] {
				continue
			}
			detail = stateString(row, detail, "plan")
			if status := stateString(row, "", "status"); quotaNeedsAuth60(status) {
				detail, ink = status, t.red
			}
			break
		}
		label60(c, detail, x+58, rowY+25, 12, ink, 400, w-130).Clip()
		a.quotaIslandToggle60(c, t, agent[0], agent[1], settings, x+w-60, rowY+12)
		if i < len(agents)-1 {
			rule60(c, t, x+20, rowY+50, w-40)
		}
	}
}

func (a *App) quotaRules60(c *ui.Context, t *tokens60, x, y, w float32, settings map[string]any) {
	card60(c, t, x, y, w, 248, 14)
	heading60(c, "上岛状态", x+20, y+18, 14, t.text, w-40)
	rules := []struct{ title, detail, key string }{
		{"AI 额度监控", "统计已接入来源的余量并允许上岛", "enabled"},
		{"Agent 问答", "接收 Codex 的待确认请求", "codexQuestions"},
	}
	titleInk, detailInk := t.text, t.secondary
	if !a.Connected {
		titleInk, detailInk = t.muted, t.muted
	}
	for i, rule := range rules {
		rowY := y + 48 + float32(i)*55
		label60(c, rule.title, x+20, rowY, 13, titleInk, 500, w-88)
		label60(c, rule.detail, x+20, rowY+22, 12, detailInk, 400, w-88)
		on := settings[rule.key] == true
		key := rule.key
		toggle60Enabled(c, t, rule.title, x+w-60, rowY+8, on, a.Connected, func() {
			if !a.Connected {
				return
			}
			a.sendQuotaConfig60(settings, map[string]any{key: !on})
		})
	}
	label60(c, "低额提醒阈值", x+20, y+158, 13, titleInk, 500, w-40)
	soon := 20
	if v, ok := stateFloat(settings, "fiveHour"); ok {
		soon = int(math.Round(v))
	}
	week := 10
	if v, ok := stateFloat(settings, "weekly"); ok {
		week = int(math.Round(v))
	}
	// 5 小时阈值调节
	label60(c, fmt.Sprintf("5 小时 ≤ %d%%", soon), x+20, y+184, 12, detailInk, 400, 120)
	Button60(c, t, "5h减", x+w-88, y+179, 30, 24, "-", "", 0, a.Connected && soon > 5, func() {
		a.sendQuotaConfig60(settings, map[string]any{"fiveHour": max(5, soon-5)})
	})
	Button60(c, t, "5h加", x+w-52, y+179, 30, 24, "+", "", 0, a.Connected && soon < 95, func() {
		a.sendQuotaConfig60(settings, map[string]any{"fiveHour": min(95, soon+5)})
	})
	// 每周阈值调节
	label60(c, fmt.Sprintf("每周 ≤ %d%%", week), x+20, y+214, 12, detailInk, 400, 120)
	Button60(c, t, "周减", x+w-88, y+209, 30, 24, "-", "", 0, a.Connected && week > 5, func() {
		a.sendQuotaConfig60(settings, map[string]any{"weekly": max(5, week-5)})
	})
	Button60(c, t, "周加", x+w-52, y+209, 30, 24, "+", "", 0, a.Connected && week < 95, func() {
		a.sendQuotaConfig60(settings, map[string]any{"weekly": min(95, week+5)})
	})
}

func (a *App) sendQuotaConfig60(settings map[string]any, overrides map[string]any) {
	payload := map[string]any{"enabled": settings["enabled"] == true, "fiveHour": 20, "weekly": 10, "relayCurrency": "USD"}
	if v, ok := stateFloat(settings, "fiveHour"); ok {
		payload["fiveHour"] = int(v)
	}
	if v, ok := stateFloat(settings, "weekly"); ok {
		payload["weekly"] = int(v)
	}
	if currency := stateString(settings, "USD", "relayCurrency"); currency != "" {
		payload["relayCurrency"] = currency
	}
	for key, value := range overrides {
		payload[key] = value
	}
	a.command("aiQuotaConfigure", payload)
}

// ---------------------------------------------------------------------------
// 读数与排序辅助函数

func quotaReadings60(state map[string]any) []map[string]any {
	raw, _ := state["readings"].([]any)
	out := make([]map[string]any, 0, len(raw))
	for _, entry := range raw {
		if row, ok := entry.(map[string]any); ok {
			out = append(out, row)
		}
	}
	return out
}

func quotaList60(state map[string]any, key string) []map[string]any {
	raw, _ := state[key].([]any)
	out := make([]map[string]any, 0, len(raw))
	for _, entry := range raw {
		if row, ok := entry.(map[string]any); ok {
			out = append(out, row)
		}
	}
	return out
}

func quotaNeedsAuth60(status string) bool {
	for _, word := range []string{"授权", "过期", "失效", "失败", "错误"} {
		if strings.Contains(status, word) {
			return true
		}
	}
	return false
}

func quotaPercentValue60(row map[string]any) (int, bool) {
	for _, key := range []string{"fiveHour", "weekly"} {
		if value, ok := stateFloat(row, key); ok && value >= 0 && value <= 100 {
			return int(math.Round(value)), true
		}
	}
	if metrics, ok := row["metrics"].([]any); ok {
		for _, raw := range metrics {
			metric, _ := raw.(map[string]any)
			if token, ok := metric["tokenQuota"].(map[string]any); ok {
				remaining, rok := stateFloat(token, "remaining")
				total, tok := stateFloat(token, "total")
				if rok && tok && total > 0 {
					return int(math.Round(remaining / total * 100)), true
				}
			}
			if value := stateString(metric, "", "value"); strings.HasSuffix(value, "%") {
				var percent int
				if n, err := fmt.Sscanf(value, "%d%%", &percent); err == nil && n > 0 {
					return percent, true
				}
			}
		}
	}
	return 0, false
}

func quotaDetailText60(row map[string]any) string {
	if metrics, ok := row["metrics"].([]any); ok && len(metrics) > 0 {
		metric, _ := metrics[0].(map[string]any)
		if token, ok := metric["tokenQuota"].(map[string]any); ok {
			remaining, _ := stateFloat(token, "remaining")
			total, _ := stateFloat(token, "total")
			return quotaCompactNumber60(remaining) + " / " + quotaCompactNumber60(total) + " Tokens"
		}
		if value := stateString(metric, "", "value"); value != "" {
			return value
		}
	}
	if status := stateString(row, "", "status"); status != "" {
		return status
	}
	return "等待更新"
}

func quotaCompactNumber60(value float64) string {
	units := []struct {
		size   float64
		suffix string
	}{{1e12, "T"}, {1e9, "B"}, {1e6, "M"}, {1e3, "K"}}
	for _, unit := range units {
		if value >= unit.size {
			scaled := value / unit.size
			if scaled >= 10 {
				return fmt.Sprintf("%.0f%s", scaled, unit.suffix)
			}
			return fmt.Sprintf("%.1f%s", scaled, unit.suffix)
		}
	}
	return fmt.Sprintf("%.0f", value)
}

func (a *App) filteredQuotaReadings60(state map[string]any) []map[string]any {
	return a.ensureQuotaFiltered60(state).filteredRaw
}

func (a *App) quotaTabMatches60(state map[string]any, row map[string]any) bool {
	if a.quotaTab60 == 0 {
		return true
	}
	base := a.ensureQuotaBase60(state)
	provider := stateString(row, "", "provider")
	return quotaTabMatchesMeta60(a.quotaTab60, base.catalogIndex[provider])
}

// quotaIslandSettingKey60 仅 4 个本机 Agent 返回上岛开关配置键，绑定原左卡同一设置项。
func quotaIslandSettingKey60(provider string) (settingKey string, supported bool) {
	switch provider {
	case "antigravity":
		return "antigravity", true
	case "codex":
		return "codex", true
	case "claude":
		return "claude", true
	case "cursor":
		return "", true
	default:
		return "", false
	}
}

type quotaCols60 struct {
	c1, c2, c3, c4, c5 float32
}

func computeQuotaCols60(innerW float32, switches bool) quotaCols60 {
	c4 := float32(0)
	if switches {
		c4 = 56
	}
	c5 := float32(76)
	remaining := innerW - c4 - c5
	c1 := remaining * .53
	c2 := remaining * .23
	c3 := remaining - c1 - c2
	return quotaCols60{c1: c1, c2: c2, c3: c3, c4: c4, c5: c5}
}

type quotaCardState int

const (
	quotaCardReady quotaCardState = iota
	quotaCardDisconnected
	quotaCardLoading
	quotaCardError
	quotaCardEmpty
)

func (a *App) quotaSourcesState60(state map[string]any, readingCount int) quotaCardState {
	switch {
	case !a.Connected:
		return quotaCardDisconnected
	case a.packetAt.IsZero() || state == nil:
		return quotaCardLoading
	case strings.TrimSpace(a.ConnErr) != "":
		return quotaCardError
	case readingCount == 0:
		return quotaCardEmpty
	default:
		return quotaCardReady
	}
}

func (a *App) refreshQuota60() {
	if !a.Connected || a.quotaRefreshing {
		return
	}
	if a.onCommand == nil && a.Win == nil {
		return
	}
	a.quotaRefreshing = true
	a.Refresh()
	a.command("aiQuotaRefresh", nil)
}

func spinner60(c *ui.Context, t *tokens60, x, y, size float32) {
	reduced := t.reducedMotion || c.Preferences().ReduceMotion
	angle := -math.Pi / 2
	if !reduced {
		elapsed := float64(c.Now().UnixMilli()%1000) / 1000.0
		angle = -math.Pi/2 + elapsed*2*math.Pi
		c.AnimationFrame()
	}
	stroke := max(float32(2), size*0.075)
	ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
		cx, cy := r.X+r.W/2, r.Y+r.H/2
		radius := (min(r.W, r.H) - stroke) / 2
		if radius <= 0 {
			return
		}
		var track ui.Path
		track.Circle(cx, cy, radius)
		pc.StrokePath(&track, stroke, AlphaCol(t.blue, .20))

		var arc ui.Path
		const sweep = math.Pi * 0.65
		const segs = 2
		arc.MoveTo(cx+float32(math.Cos(angle))*radius, cy+float32(math.Sin(angle))*radius)
		for i := 0; i < segs; i++ {
			a0 := angle + sweep*float64(i)/float64(segs)
			a1 := angle + sweep*float64(i+1)/float64(segs)
			delta := a1 - a0
			k := float64(radius) * (4.0 / 3.0) * math.Tan(delta/4.0)
			c0, s0 := math.Cos(a0), math.Sin(a0)
			c1, s1 := math.Cos(a1), math.Sin(a1)
			arc.CubeTo(
				cx+float32(float64(radius)*c0-k*s0), cy+float32(float64(radius)*s0+k*c0),
				cx+float32(float64(radius)*c1+k*s1), cy+float32(float64(radius)*s1-k*c1),
				cx+float32(float64(radius)*c1), cy+float32(float64(radius)*s1),
			)
		}
		pc.StrokePath(&arc, stroke, Col(t.blue))
	})
}

func (a *App) quotaSourcesCard60(c *ui.Context, t *tokens60, x, y, w, h float32, state map[string]any, total int, settings map[string]any, readings []quotaReadingRow60, switches bool) {
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	padX := float32(20)
	innerW := w - padX*2
	cols := computeQuotaCols60(innerW, switches)

	// 顶栏（高 52）：标题与排序文字，若未启用且已有读数则附小启用按钮
	heading60(c, fmt.Sprintf("已接入来源 (%d / %d)", len(readings), total), x+padX, y+17, 15, t.text, 280)
	if settings["enabled"] != true && len(readings) > 0 {
		Button60(c, t, "启用监控", x+w-padX-216, y+12, 80, 28, "启用监控", "", 0, a.Connected, func() {
			if !a.Connected {
				return
			}
			a.sendQuotaConfig60(settings, map[string]any{"enabled": true})
		})
	}
	rightLabel60(c, "排序：剩余额度 ▾", x+w-padX-128, y+19, 128, 12, t.secondary, false)

	// 表头（高 32，y+52 .. y+84）
	hdrY := y + 40
	colX := x + padX
	label60(c, "来源", colX, hdrY, 12, t.muted, 500, cols.c1-12)
	label60(c, "当前余量", colX+cols.c1, hdrY, 12, t.muted, 500, cols.c2-12)
	if switches {
		centered60(c, "上岛", colX+cols.c1+cols.c2+cols.c3, y+32, cols.c4, 32, 12, t.muted, 500)
	}
	rightLabel60(c, "操作", colX+cols.c1+cols.c2+cols.c3+cols.c4, hdrY, cols.c5-4, 12, t.muted, false)
	rule60(c, t, x+padX, y+65, innerW)

	// 数据行区（每行高 56，默认 8 行 448px 完整落于 481px 内）
	listTop := y + 66
	footerY := y + h - 48
	listH := footerY - listTop
	rowH := float32(52)
	switch a.quotaSourcesState60(state, len(readings)) {
	case quotaCardDisconnected:
		midY := listTop + max(float32(40), (listH-48)/2)
		centered60(c, "正在连接灵动岛…", colX, midY, innerW, 22, 14, t.text, 600).IgnoreInput(true)
		centered60(c, "请确认灵动岛主程序正在运行，连接建立后将自动同步额度", colX, midY+26, innerW, 20, 12, t.secondary, 400).IgnoreInput(true)
	case quotaCardLoading:
		midY := listTop + max(float32(36), (listH-92)/2)
		spinner60(c, t, colX+(innerW-32)/2, midY, 32)
		centered60(c, "正在加载额度来源…", colX, midY+44, innerW, 22, 14, t.text, 600).IgnoreInput(true)
		centered60(c, "正在从灵动岛同步最新额度快照，请稍候", colX, midY+70, innerW, 20, 12, t.secondary, 400).IgnoreInput(true)
	case quotaCardError:
		midY := listTop + max(float32(40), (listH-48)/2)
		centered60(c, "额度数据连接异常", colX, midY, innerW, 22, 14, t.red, 600).IgnoreInput(true)
		centered60(c, "与灵动岛通信出现异常，请稍后重试或点击下方刷新", colX, midY+26, innerW, 20, 12, t.secondary, 400).IgnoreInput(true)
	case quotaCardEmpty:
		// 空状态文案及启用按钮放在卡片上部，彻底远离底部非交互区间
		label60(c, "还没有已接入的额度来源", colX+4, listTop+28, 14, t.text, 600, innerW-16)
		label60(c, "AI 额度是可选扩展，默认关闭；点击右上角「添加来源」或下方按钮启用。", colX+4, listTop+54, 12, t.secondary, 400, innerW-16)
		if settings["enabled"] != true {
			Button60(c, t, "启用监控", colX+4, listTop+86, 108, 32, "启用监控", "", 0, a.Connected, func() {
				if !a.Connected {
					return
				}
				a.sendQuotaConfig60(settings, map[string]any{"enabled": true})
			})
		}
	default:
		visTop := a.scrollY() - rowH
		visBot := a.scrollY() + float32(clipH) + rowH
		for i, row := range readings {
			rowY := listTop + float32(i)*rowH
			if rowY+rowH < visTop || rowY > visBot {
				continue
			}
			if i > 0 {
				rule60(c, t, x+padX, rowY, innerW)
			}
			a.quotaSourceRow60(c, t, row, settings, colX, rowY, rowH, cols)
		}
	}

	// 页脚（高 48，y+h-48 .. y+h）
	rule60(c, t, x+padX, footerY, innerW)
	remaining := total - len(readings)
	if remaining < 0 {
		remaining = 0
	}
	label60(c, fmt.Sprintf("其余 %d 个来源模板可在「添加来源」中启用", remaining), x+padX, footerY+16, 12, t.secondary, 400, w-190)
	refreshLabel := "立即刷新全部"
	if a.quotaRefreshing {
		refreshLabel = "刷新中…"
	}
	Button60(c, t, "立即刷新全部", x+w-padX-96, footerY+8, 96, 32, refreshLabel, "", 2, a.Connected && !a.quotaRefreshing, a.refreshQuota60)
}

func (a *App) quotaSourceRow60(c *ui.Context, t *tokens60, row quotaReadingRow60, settings map[string]any, rx, rowY, rowH float32, cols quotaCols60) {
	provider := row.provider
	name := row.name
	plan := row.plan
	status := row.status
	statusBad := row.statusBad

	// 点击列 1-3 整行区域亦可进入来源配置弹窗
	rowHit := ui.ButtonBase(c).Absolute().Left(rx - 8).Top(rowY + 2).Width(cols.c1 + cols.c2 + cols.c3 - 4).Height(rowH - 4).
		Radius(themes.RadiusControl60).Label("配置 " + name).Cursor(ui.CursorPointer)
	if rowHit.Hovered() {
		rowHit.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	if rowHit.Clicked() {
		a.quotaSources.open = true
		a.Refresh()
	}

	// 列 1：来源（28px 品牌徽标 + 13/500 名称 + 12 secondary/critical 副标题）
	providerBadge60(c, t, rx, rowY+14, 28, provider, name)
	sub := plan
	if sub == "" {
		sub = status
	}
	subColor := t.secondary
	if statusBad {
		sub = status
		if sub == "" {
			sub = "登录凭证失效，需重新授权"
		}
		subColor = t.red
	}
	label60(c, name, rx+40, rowY+10, 13, t.text, 500, cols.c1-52).Clip().IgnoreInput(true)
	label60(c, sub, rx+40, rowY+30, 12, subColor, 400, cols.c1-52).Clip().IgnoreInput(true)

	// 列 2：当前余量（>=30% text+accent，10-30% warning，<10% 或失效 critical；进度条宽 240）
	percent, known := row.percent, row.known
	if statusBad {
		percent, known = 0, false
	}
	value := "—"
	valueColor := t.muted
	barColor := t.blue
	if known {
		value = fmt.Sprintf("%d%%", percent)
		switch {
		case percent < 10:
			valueColor = t.red
			barColor = t.red
		case percent < 30:
			valueColor = t.orange
			barColor = t.orange
		default:
			valueColor = t.text
			barColor = t.blue
		}
	}
	if statusBad {
		value = "凭证失效"
		valueColor = t.red
	}
	col2X := rx + cols.c1
	barW := cols.c2 + cols.c3 - 12
	label60(c, value, col2X, rowY+10, 13, valueColor, 600, cols.c2-8).IgnoreInput(true)
	if statusBad {
		ui.Box(c).Absolute().Left(col2X).Top(rowY + 35).Width(barW).Height(4).Radius(2).
			Background(AlphaCol(t.red, .18)).IgnoreInput(true)
	} else {
		progressBar60(c, t, col2X, rowY+35, barW, 4, float64(percent)/100, barColor, t.inset)
	}

	// 列 3：明细（12 secondary tnum 右对齐）
	col3X := col2X + cols.c2
	detailText := row.detail
	if statusBad {
		detailText = "已暂停同步"
	}
	rightLabel60(c, detailText, col3X, rowY+10, cols.c3-12, 12, t.secondary, false).Clip().IgnoreInput(true)

	// 列 4：上岛（仅本机 Agent 显示开关，复用原设置键，其余来源留空）
	col4X := col3X + cols.c3
	if cols.c4 != 0 {
		a.quotaIslandToggle60(c, t, provider, name, settings, col4X+(cols.c4-40)/2, rowY+14)
	}

	// 列 5：操作（失效行高 28 主按钮“重新授权”，正常行 `···` 图标按钮）
	col5X := col4X + cols.c4
	if statusBad {
		btnW := min(float32(76), cols.c5)
		Button60(c, t, "重新授权", col5X+cols.c5-btnW, rowY+14, btnW, 28, "重新授权", "", 0, true, func() {
			a.quotaSources.open = true
			a.Refresh()
		})
	} else {
		more := ui.ButtonBase(c).Absolute().Left(col5X + cols.c5 - 36).Top(rowY + 14).Width(32).Height(28).
			Radius(themes.RadiusTag60).Label("更多设置 " + name).Cursor(ui.CursorPointer)
		if more.Hovered() {
			more.Background(Col(t.hover))
		}
		if more.Clicked() {
			a.quotaSources.open = true
			a.Refresh()
		}
		more.Children(func() {
			for i := 0; i < 3; i++ {
				ui.Box(c).Absolute().Left(7 + float32(i)*7).Top(12.5).Width(3).Height(3).Radius(1.5).
					Background(Col(t.secondary)).IgnoreInput(true)
			}
		})
	}
}

func (a *App) quotaIslandToggle60(c *ui.Context, t *tokens60, provider, name string, settings map[string]any, x, y float32) {
	settingKey, supported := quotaIslandSettingKey60(provider)
	if !supported {
		return
	}
	on := settingKey != "" && settings[settingKey] == true
	label := name
	if label == "" {
		label = provider
	}
	toggle60Enabled(c, t, label+" 自动上岛", x, y, on, a.Connected, func() {
		if settingKey == "" {
			a.pushToast("Cursor 需要在「添加来源」中完成授权")
			return
		}
		a.sendQuotaConfig60(settings, map[string]any{settingKey: !on, "enabled": true})
	})
}

func providerBadge60(c *ui.Context, t *tokens60, x, y, size float32, provider, name string) {
	color := providerBadgeColors60[provider]
	if color == 0 {
		hash := uint32(0)
		for _, r := range provider {
			hash = hash*31 + uint32(r)
		}
		color = providerBadgePalette60[int(hash)%len(providerBadgePalette60)]
	}
	// P0-2：暗色模式下 Codex 徽标使用 #2C2C2E 并统一加 1px 内描边防止与背景融合
	if t.dark && provider == "codex" {
		color = 0x2C2C2E
	}
	rim := AlphaCol(0x000000, .06)
	if t.dark {
		rim = AlphaCol(0xFFFFFF, .12)
	}
	badge := ui.Box(c).Absolute().Left(x).Top(y).Width(size).Height(size).Radius(size/2).
		Background(Col(color)).Border(1, rim).IgnoreInput(true)
	switch provider {
	case "codex":
		badge.Children(func() {
			ui.Box(c).Absolute().Left(0).Top(0).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
				var mark ui.Path
				mark.MoveTo(r.X+8, r.Y+8)
				mark.LineTo(r.X+13, r.Y+14)
				mark.LineTo(r.X+8, r.Y+20)
				mark.MoveTo(r.X+14, r.Y+20)
				mark.LineTo(r.X+20, r.Y+20)
				pc.StrokePath(&mark, 1.8, Col(0xFFFFFF))
			})
		})
	case "cursor":
		badge.Children(func() {
			ui.Box(c).Absolute().Left(0).Top(0).Width(size).Height(size).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
				var arrow ui.Path
				arrow.MoveTo(r.X+9, r.Y+6)
				arrow.LineTo(r.X+9, r.Y+21)
				arrow.LineTo(r.X+13, r.Y+17)
				arrow.LineTo(r.X+17, r.Y+21)
				arrow.LineTo(r.X+19, r.Y+18)
				arrow.LineTo(r.X+15, r.Y+14)
				arrow.LineTo(r.X+20, r.Y+12)
				arrow.LineTo(r.X+9, r.Y+6)
				pc.FillPath(&arrow, Col(0xFFFFFF))
			})
		})
	default:
		initial := providerBadgeLabels60[provider]
		if initial == "" {
			for _, r := range name {
				initial = strings.ToUpper(string(r))
				break
			}
		}
		if initial == "" {
			initial = "?"
		}
		centered60(c, initial, x, y, size, size, 13, 0xFFFFFF, 600).IgnoreInput(true)
	}
}
