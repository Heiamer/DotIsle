// C — DotIsle 1.0 AI 额度扩展页（§6.2 合并单表）。
// 默认关闭，所有读数与来源模板来自原生快照；来源弹窗沿用既有 quotaSources，
// 页面不读取或展示明文密钥、Cookie 或令牌。
package ui

import (
	"fmt"
	"strings"
)

func (a *App) quotaState60() (map[string]any, map[string]any) {
	state, _ := a.State["aiQuota"].(map[string]any)
	settings, _ := state["settings"].(map[string]any)
	return state, settings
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
