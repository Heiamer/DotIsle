// C — DotIsle 1.0 AI 额度扩展页（§6.2 合并单表）。
// 默认关闭，所有读数与来源模板来自原生快照；来源弹窗沿用既有 quotaSources，
// 页面不读取或展示明文密钥、Cookie 或令牌。
package ui

import (
	"cmp"
	"fmt"
	"math"
	"slices"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func (a *App) quotaState60() (map[string]any, map[string]any) {
	state, _ := a.State["aiQuota"].(map[string]any)
	settings, _ := state["settings"].(map[string]any)
	return state, settings
}

// quotaHeader60 保持空置，将搜索框与“添加来源”按钮下沉至工具栏行以避开窗口三键。
func (a *App) quotaHeader60(t *tokens60, right float32) {
	state, _ := a.quotaState60()
	const addW, searchW = 104, 214
	sy := float32(18)
	sx := right - addW - 12 - searchW
	// TODO(mygo 1.0): .Background(Col(t.surface)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Border(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(sx), s.Top(sy), s.Width(searchW), s.Height(34), s.Radius(17), s.Background(Col(t.surface)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).
		Children(func() {
			icon60("search", 13, 9.5, 15, t.muted)
			placeholder := fmt.Sprintf("搜索 %d 个来源…", len(quotaList60(state, "catalog")))
			searchSig := ui.NewSignal(a.quotaSearch60)
			ui.Effect(func() { a.quotaSearch60 = searchSig.Get() })
			ui.TextInputBase(searchSig).
				Placeholder(placeholder).Style(s.Position(s.Absolute), s.Left(34), s.Top(8), s.Width(searchW-46), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
				Label("搜索 AI 额度来源")
		})
	Button60(t, "添加来源", right-addW, sy, addW, 34, "添加来源", "add", 0, true, func() {
		a.quotaSources.open = true
		a.Refresh()
	})
}

func (a *App) quota60Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	state, settings := a.quotaState60()
	catalog := quotaList60(state, "catalog")
	readings := a.filteredQuotaReadings60(state)
	total := len(catalog)

	filters := []string{
		fmt.Sprintf("全部 %d", total),
		"本机 Agent",
		"聚合中转",
		"官方 API",
	}
	segmented60(&t, filters, x, y, 317, 32, a.quotaTab60, func(i int) {
		a.quotaTab60 = i
	})
	all := quotaReadings60(state)
	needsAuth := 0
	for _, row := range all {
		if quotaNeedsAuth60(stateString(row, "", "status")) {
			needsAuth++
		}
	}
	if needsAuth > 0 {
		rightLabel60(fmt.Sprintf("%d 个来源需重新授权", needsAuth), x+w-176, y+8, 176, 12, t.red, false)
	}

	tableY := y + 46
	tableH := max(float32(628), float32(115)+float32(len(readings))*52)
	showAgentCards := w >= 840
	if showAgentCards {
		leftW := (w - 16) * 320 / 950
		a.quotaAgents60(&t, x, tableY, leftW, state, settings, all)
		a.quotaRules60(&t, x, tableY+299, leftW, settings)
		x, w = x+leftW+16, w-leftW-16
	}
	a.quotaSourcesCard60(&t, x, tableY, w, tableH, state, settings, readings, !showAgentCards)
	return tableY + tableH
}

func (a *App) quotaAgents60(t *tokens60, x, y, w float32, state, settings map[string]any, readings []map[string]any) {
	agents := quotaLocalToggleList(state)
	cardH := max(float32(285), float32(76)+float32(len(agents))*52)
	card60(t, x, y, w, cardH, 14)
	heading60("本机 Agent 自动上岛", x+20, y+18, 14, t.text, w-40)
	label60("零配置读取本地认证与实时余量", x+20, y+39, 12, t.secondary, 400, w-40)
	for i, agent := range agents {
		rowY := y + 64 + float32(i)*52
		quotaLogo(t.dark, x+20, rowY+9, 28, agent.ID)
		label60(quotaAgentDisplayName60(agent), x+58, rowY+4, 13, t.text, 600, w-130)
		detail, ink := "等待连接", t.secondary
		for _, row := range readings {
			if stateString(row, "", "provider") != agent.ID {
				continue
			}
			detail = stateString(row, detail, "plan")
			if status := stateString(row, "", "status"); status != "" {
				if quotaNeedsAuth60(status) {
					detail, ink = status, t.red
				} else if detail == "等待连接" {
					detail = status
				}
			}
			break
		}
		label60(detail, x+58, rowY+25, 12, ink, 400, w-130).Style(s.Overflow(s.Clip))
		a.quotaIslandToggle60(t, agent.ID, settings, x+w-60, rowY+12)
		if i < len(agents)-1 {
			rule60(t, x+20, rowY+50, w-40)
		}
	}
}

func (a *App) quotaRules60(t *tokens60, x, y, w float32, settings map[string]any) {
	card60(t, x, y, w, 248, 14)
	heading60("上岛状态", x+20, y+18, 14, t.text, w-40)
	rules := []struct{ title, detail, key string }{
		{"AI 额度监控", "统计已接入来源的余量并允许上岛", "enabled"},
		{"Agent 问答", "接收 Codex 的待确认请求", "codexQuestions"},
	}
	for i, rule := range rules {
		rowY := y + 48 + float32(i)*55
		label60(rule.title, x+20, rowY, 13, t.text, 500, w-88)
		label60(rule.detail, x+20, rowY+22, 12, t.secondary, 400, w-88)
		on := settings[rule.key] == true
		key := rule.key
		toggle60(t, x+w-60, rowY+8, on, func() {
			if !a.Connected {
				return
			}
			a.sendQuotaConfig60(settings, map[string]any{key: !on})
		}).Disabled(!a.Connected)
	}
	label60("低额提醒阈值", x+20, y+158, 13, t.text, 500, w-40)
	soon := 20
	if v, ok := stateFloat(settings, "fiveHour"); ok {
		soon = int(math.Round(v))
	}
	week := 10
	if v, ok := stateFloat(settings, "weekly"); ok {
		week = int(math.Round(v))
	}
	// 5 小时阈值调节
	label60(fmt.Sprintf("5 小时 ≤ %d%%", soon), x+20, y+184, 12, t.secondary, 400, 120)
	Button60(t, "5h减", x+w-88, y+179, 30, 24, "-", "", 0, a.Connected && soon > 5, func() {
		a.sendQuotaConfig60(settings, map[string]any{"fiveHour": max(5, soon-5)})
	})
	Button60(t, "5h加", x+w-52, y+179, 30, 24, "+", "", 0, a.Connected && soon < 95, func() {
		a.sendQuotaConfig60(settings, map[string]any{"fiveHour": min(95, soon+5)})
	})
	// 每周阈值调节
	label60(fmt.Sprintf("每周 ≤ %d%%", week), x+20, y+214, 12, t.secondary, 400, 120)
	Button60(t, "周减", x+w-88, y+209, 30, 24, "-", "", 0, a.Connected && week > 5, func() {
		a.sendQuotaConfig60(settings, map[string]any{"weekly": max(5, week-5)})
	})
	Button60(t, "周加", x+w-52, y+209, 30, 24, "+", "", 0, a.Connected && week < 95, func() {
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
	readings := quotaReadings60(state)
	query := strings.ToLower(strings.TrimSpace(a.quotaSearch60))
	filtered := []map[string]any{}
	for _, row := range readings {
		name := strings.ToLower(stateString(row, "", "name"))
		provider := strings.ToLower(stateString(row, "", "provider"))
		if query != "" && !strings.Contains(name, query) && !strings.Contains(provider, query) {
			continue
		}
		if !a.quotaTabMatches60(state, row) {
			continue
		}
		filtered = append(filtered, row)
	}
	slices.SortStableFunc(filtered, func(a, b map[string]any) int {
		pa, oka := quotaPercentValue60(a)
		pb, okb := quotaPercentValue60(b)
		if !oka {
			pa = -1
		}
		if !okb {
			pb = -1
		}
		return cmp.Compare(pb, pa)
	})
	return filtered
}

func (a *App) quotaTabMatches60(state map[string]any, row map[string]any) bool {
	if a.quotaTab60 == 0 {
		return true
	}
	provider := stateString(row, "", "provider")
	mode, suggested := "", false
	for _, entry := range quotaList60(state, "catalog") {
		if stateString(entry, "", "id") == provider {
			mode = stateString(entry, "", "mode")
			if _, ok := entry["suggestedAgent"]; ok && entry["suggestedAgent"] != nil {
				suggested = true
			}
			break
		}
	}
	switch a.quotaTab60 {
	case 1:
		return mode == "local" || suggested
	case 2:
		return mode == "relay"
	case 3:
		return mode == "key" || mode == "cloud-ak" || mode == "browser" || mode == "custom"
	}
	return true
}

// quotaProviderCap 表示由 C++ aiQuota.catalog 下发的单一事实能力元数据。
type quotaProviderCap struct {
	ID                  string
	Name                string
	Mode                string
	SuggestedAgent      string
	AuthKind            string
	RequiresDpapi       bool
	SupportsLocalToggle bool
	LocalSettingKey     string
	SamplerImplemented  bool
}

func defaultLocalQuotaCaps() []quotaProviderCap {
	return []quotaProviderCap{
		{ID: "antigravity", Name: "Antigravity", Mode: "local", SuggestedAgent: "antigravity", AuthKind: "none", RequiresDpapi: false, SupportsLocalToggle: true, LocalSettingKey: "antigravity", SamplerImplemented: true},
		{ID: "codex", Name: "Codex", Mode: "local", SuggestedAgent: "codex", AuthKind: "none", RequiresDpapi: false, SupportsLocalToggle: true, LocalSettingKey: "codex", SamplerImplemented: true},
		{ID: "claude", Name: "Claude", Mode: "local", SuggestedAgent: "claude", AuthKind: "none", RequiresDpapi: false, SupportsLocalToggle: true, LocalSettingKey: "claude", SamplerImplemented: true},
		{ID: "cursor", Name: "Cursor", Mode: "local", SuggestedAgent: "cursor", AuthKind: "none", RequiresDpapi: false, SupportsLocalToggle: true, LocalSettingKey: "cursor", SamplerImplemented: true},
	}
}

// parseQuotaProviderCap 解析 catalog 条目能力字段；对旧版 island-core 缺失新字段时提供安全的 mode 回退。
func parseQuotaProviderCap(entry map[string]any) quotaProviderCap {
	id := stateString(entry, "", "id")
	name := stateString(entry, "额度来源", "name")
	mode := stateString(entry, "pending", "mode")
	suggested := stateString(entry, "", "suggestedAgent")

	authKind, hasAuthKind := entry["authKind"].(string)
	if !hasAuthKind || authKind == "" {
		switch mode {
		case "local", "profile":
			authKind = "none"
		case "browser":
			authKind = "browser"
		case "cloud-ak":
			authKind = "cloud-ak"
		case "custom":
			authKind = "script"
		case "key", "relay":
			authKind = "token"
		default:
			authKind = "none"
		}
	}

	requiresDpapi, hasRequiresDpapi := entry["requiresDpapi"].(bool)
	if !hasRequiresDpapi {
		requiresDpapi = authKind != "none"
	}

	supportsLocalToggle, hasSupportsLocal := entry["supportsLocalToggle"].(bool)
	if !hasSupportsLocal {
		supportsLocalToggle = mode == "local"
	}

	localSettingKey, hasLocalKey := entry["localSettingKey"].(string)
	if !hasLocalKey && supportsLocalToggle {
		localSettingKey = id
	}

	samplerImplemented, hasSamplerImpl := entry["samplerImplemented"].(bool)
	if !hasSamplerImpl {
		samplerImplemented = mode != "" && mode != "pending"
	}

	return quotaProviderCap{
		ID:                  id,
		Name:                name,
		Mode:                mode,
		SuggestedAgent:      suggested,
		AuthKind:            authKind,
		RequiresDpapi:       requiresDpapi,
		SupportsLocalToggle: supportsLocalToggle,
		LocalSettingKey:     localSettingKey,
		SamplerImplemented:  samplerImplemented,
	}
}

func quotaCatalogCap(state map[string]any, provider string) (quotaProviderCap, bool) {
	for _, entry := range quotaList60(state, "catalog") {
		if stateString(entry, "", "id") == provider {
			return parseQuotaProviderCap(entry), true
		}
	}
	return quotaProviderCap{}, false
}

func quotaLocalToggleList(state map[string]any) []quotaProviderCap {
	catalog := quotaList60(state, "catalog")
	if len(catalog) == 0 {
		return defaultLocalQuotaCaps()
	}
	out := make([]quotaProviderCap, 0, 4)
	present := map[string]bool{}
	for _, entry := range catalog {
		cap := parseQuotaProviderCap(entry)
		if cap.SupportsLocalToggle && cap.LocalSettingKey != "" {
			out = append(out, cap)
			present[cap.ID] = true
		}
	}
	// 混版本兼容：旧内核 catalog 非空但缺能力字段（缺失、null 或非 bool）时，本机 Agent（如 cursor 旧 mode=profile）
	// 不会命中 supportsLocalToggle 回退；用默认本机能力补齐缺失项，避免开关静默消失。
	// 显式声明 true/false 均视为新内核已表态，尊重目录不补齐。
	for _, cap := range defaultLocalQuotaCaps() {
		if present[cap.ID] {
			continue
		}
		entry, ok := quotaCatalogEntry(state, cap.ID)
		if !ok {
			continue // 目录里没有该来源就绝不凭空复活
		}
		if _, isBool := entry["supportsLocalToggle"].(bool); isBool {
			continue // 新内核明确声明该来源是否支持本机开关（含显式 false），尊重目录
		}
		out = append(out, cap)
	}
	return out
}

func quotaAgentDisplayName60(cap quotaProviderCap) string {
	switch cap.ID {
	case "codex":
		return "Codex CLI"
	case "claude":
		return "Claude Code"
	default:
		if cap.Name != "" {
			return cap.Name
		}
		return cap.ID
	}
}

func quotaIslandSettingKeyFromState60(state map[string]any, provider string) (settingKey string, supported bool) {
	if entry, ok := quotaCatalogEntry(state, provider); ok {
		cap := parseQuotaProviderCap(entry)
		if cap.SupportsLocalToggle && cap.LocalSettingKey != "" {
			return cap.LocalSettingKey, true
		}
		// 混版本兼容：旧内核 catalog 缺能力字段（含 null/非 bool）时按默认本机能力回退，不静默隐藏开关。
		if _, isBool := entry["supportsLocalToggle"].(bool); !isBool {
			return quotaIslandSettingKey60(provider)
		}
		return "", false
	}
	if len(quotaList60(state, "catalog")) == 0 {
		return quotaIslandSettingKey60(provider)
	}
	return "", false
}

// quotaCatalogEntry 返回 catalog 中指定 provider 的原始条目。
func quotaCatalogEntry(state map[string]any, provider string) (map[string]any, bool) {
	for _, entry := range quotaList60(state, "catalog") {
		if stateString(entry, "", "id") == provider {
			return entry, true
		}
	}
	return nil, false
}

// quotaIslandSettingKey60 在未加载 catalog 快照时为本机 Agent 提供默认开关配置键。
func quotaIslandSettingKey60(provider string) (settingKey string, supported bool) {
	for _, cap := range defaultLocalQuotaCaps() {
		if cap.ID == provider {
			return cap.LocalSettingKey, cap.SupportsLocalToggle && cap.LocalSettingKey != ""
		}
	}
	return "", false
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

func (a *App) quotaSourcesCard60(t *tokens60, x, y, w, h float32, state, settings map[string]any, readings []map[string]any, switches bool) {
	card60(t, x, y, w, h, themes.RadiusCard60)
	catalog := quotaList60(state, "catalog")
	total := len(catalog)
	padX := float32(20)
	innerW := w - padX*2
	cols := computeQuotaCols60(innerW, switches)

	// 顶栏（高 52）：标题与排序文字，若未启用且已有读数则附小启用按钮
	heading60(fmt.Sprintf("已接入来源 (%d / %d)", len(readings), total), x+padX, y+17, 15, t.text, 280)
	if settings["enabled"] != true && len(readings) > 0 {
		Button60(t, "启用监控", x+w-padX-216, y+12, 80, 28, "启用监控", "", 0, true, func() {
			a.sendQuotaConfig60(settings, map[string]any{"enabled": true})
		})
	}
	rightLabel60("排序：剩余额度 ▾", x+w-padX-128, y+19, 128, 12, t.secondary, false)

	// 表头（高 32，y+52 .. y+84）
	hdrY := y + 40
	colX := x + padX
	label60("来源", colX, hdrY, 12, t.muted, 500, cols.c1-12)
	label60("当前余量", colX+cols.c1, hdrY, 12, t.muted, 500, cols.c2-12)
	if switches {
		centered60("上岛", colX+cols.c1+cols.c2+cols.c3, y+32, cols.c4, 32, 12, t.muted, 500)
	}
	rightLabel60("操作", colX+cols.c1+cols.c2+cols.c3+cols.c4, hdrY, cols.c5-4, 12, t.muted, false)
	rule60(t, x+padX, y+65, innerW)

	// 数据行区（每行高 56，默认 8 行 448px 完整落于 481px 内）
	listTop := y + 66
	rowH := float32(52)
	if len(readings) == 0 {
		// 空状态文案及启用按钮放在卡片上部，彻底远离底部非交互区间
		label60("还没有已接入的额度来源", colX+4, listTop+28, 14, t.text, 600, innerW-16)
		label60("AI 额度是可选扩展，默认关闭；点击右上角「添加来源」或下方按钮启用。", colX+4, listTop+54, 12, t.secondary, 400, innerW-16)
		if settings["enabled"] != true {
			Button60(t, "启用监控", colX+4, listTop+86, 108, 32, "启用监控", "", 0, true, func() {
				a.sendQuotaConfig60(settings, map[string]any{"enabled": true})
			})
		}
	} else {
		for i, row := range readings {
			rowY := listTop + float32(i)*rowH
			if i > 0 {
				rule60(t, x+padX, rowY, innerW)
			}
			a.quotaSourceRow60(t, row, settings, colX, rowY, rowH, cols)
		}
	}

	// 页脚（高 48，y+h-48 .. y+h）
	footerY := y + h - 48
	rule60(t, x+padX, footerY, innerW)
	remaining := total - len(readings)
	if remaining < 0 {
		remaining = 0
	}
	label60(fmt.Sprintf("其余 %d 个来源模板可在「添加来源」中启用", remaining), x+padX, footerY+16, 12, t.secondary, 400, w-190)
	Button60(t, "立即刷新全部", x+w-padX-96, footerY+8, 96, 32, "立即刷新全部", "", 2, true, func() {
		a.command("aiQuotaRefresh", nil)
	})
}

func (a *App) quotaSourceRow60(t *tokens60, row, settings map[string]any, rx, rowY, rowH float32, cols quotaCols60) {
	provider := stateString(row, "", "provider")
	name := stateString(row, "未命名来源", "name")
	plan := stateString(row, "", "plan")
	status := stateString(row, "等待更新", "status")
	statusBad := quotaNeedsAuth60(status)

	// 点击列 1-3 整行区域亦可进入来源配置弹窗
	// TODO(mygo 1.0): .Width(cols.c1 + cols.c2 + cols.c3 - 4) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	rowHit := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(rx-8), s.Top(rowY+2), s.Width(cols.c1+cols.c2+cols.c3-4), s.Height(rowH-4), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer)).Label("配置 " + name)
	rowHit.Style(s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
	// TODO(mygo 1.0): this handler changes a.quotaSources.open, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
	rowHit.OnClick(func() {
		a.quotaSources.open = true
		a.Refresh()
	})

	// 列 1：来源（28px 品牌徽标 + 13/500 名称 + 12 secondary/critical 副标题）
	quotaLogo(t.dark, rx, rowY+14, 28, provider)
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
	label60(name, rx+40, rowY+10, 13, t.text, 500, cols.c1-52).Style(s.Overflow(s.Clip)).IgnoreInput(true)
	label60(sub, rx+40, rowY+30, 12, subColor, 400, cols.c1-52).Style(s.Overflow(s.Clip)).IgnoreInput(true)

	// 列 2：当前余量（>=30% text+accent，10-30% warning，<10% 或失效 critical；进度条宽 240）
	percent, known := quotaPercentValue60(row)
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
	label60(value, col2X, rowY+10, 13, valueColor, 600, cols.c2-8).IgnoreInput(true)
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if statusBad {
		// TODO(mygo 1.0): .Left(col2X) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(barW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(t.red, .18)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(col2X), s.Top(rowY+35), s.Width(barW), s.Height(4), s.Radius(2), s.Background(AlphaCol(t.red, .18))).IgnoreInput(true)
	} else {
		progressBar60(t, col2X, rowY+35, barW, 4, float64(percent)/100, barColor, t.inset)
	}

	// 列 3：明细（12 secondary tnum 右对齐）
	col3X := col2X + cols.c2
	detailText := quotaDetailText60(row)
	if statusBad {
		detailText = "已暂停同步"
	}
	rightLabel60(detailText, col3X, rowY+10, cols.c3-12, 12, t.secondary, false).Style(s.Overflow(s.Clip)).IgnoreInput(true)

	// 列 4：上岛（仅本机 Agent 显示开关，复用原设置键，其余来源留空）
	col4X := col3X + cols.c3
	if cols.c4 != 0 {
		a.quotaIslandToggle60(t, provider, settings, col4X+(cols.c4-40)/2, rowY+14)
	}

	// 列 5：操作（失效行高 28 主按钮“重新授权”，正常行 `···` 图标按钮）
	col5X := col4X + cols.c4
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if statusBad {
		btnW := min(float32(76), cols.c5)
		Button60(t, "重新授权", col5X+cols.c5-btnW, rowY+14, btnW, 28, "重新授权", "", 0, true, func() {
			a.quotaSources.open = true
			a.Refresh()
		})
	} else {
		// TODO(mygo 1.0): .Left(col5X + cols.c5 - 36) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		more := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(col5X+cols.c5-36), s.Top(rowY+14), s.Width(32), s.Height(28), s.Radius(themes.RadiusTag60), s.Hover(s.Background(Col(t.hover))), s.Cursor(s.CursorPointer)).Label("更多设置 " + name)
		more.OnClick(func() {
			a.quotaSources.open = true
			a.Refresh()
		})
		more.Children(func() {
			for i := 0; i < 3; i++ {
				// TODO(mygo 1.0): .Background(Col(t.secondary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(7+float32(i)*7), s.Top(12.5), s.Width(3), s.Height(3), s.Radius(1.5), s.Background(Col(t.secondary))).IgnoreInput(true)
			}
		})
	}
}

func (a *App) quotaIslandToggle60(t *tokens60, provider string, settings map[string]any, x, y float32) {
	state, _ := a.quotaState60()
	settingKey, supported := quotaIslandSettingKeyFromState60(state, provider)
	if !supported || settingKey == "" {
		return
	}
	on := settings[settingKey] == true
	toggle60(t, x, y, on, func() {
		a.sendQuotaConfig60(settings, map[string]any{settingKey: !on, "enabled": true})
	})
}
