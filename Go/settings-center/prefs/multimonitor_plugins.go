package prefs

import (
	"strings"
	"unicode/utf8"
)

const (
	MaxSecondaryDisplays   = 16
	MaxDisplayIDLength     = 256
	MaxPluginCardsLimit    = 16
	MinPluginCardsLimit    = 1
	MinPluginRefreshMs     = 500
	MaxPluginRefreshMs     = 60000
	MaxPluginDirectoryPath = 512
)

// MultiMonitorSettings 与 C++ settings.json 中的 "MultiMonitor" 保持 1:1 映射。
type MultiMonitorSettings struct {
	Enabled                  bool     `json:"enabled"`
	RoutingMode              string   `json:"routingMode"`
	PerMonitorFullscreenHide bool     `json:"perMonitorFullscreenHide"`
	EnabledDisplays          []string `json:"enabledDisplays"`
}

// PluginCardsSettings 与 C++ settings.json 中的 "PluginCards" 保持 1:1 映射。
type PluginCardsSettings struct {
	Enabled           bool   `json:"enabled"`
	Directory         string `json:"directory"`
	MaxCards          int    `json:"maxCards"`
	RefreshIntervalMs int    `json:"refreshIntervalMs"`
}

func DefaultMultiMonitorSettings() MultiMonitorSettings {
	return MultiMonitorSettings{
		Enabled:                  false,
		RoutingMode:              "Mirror",
		PerMonitorFullscreenHide: true,
		EnabledDisplays:          []string{},
	}
}

func DefaultPluginCardsSettings() PluginCardsSettings {
	return PluginCardsSettings{
		Enabled:           true,
		Directory:         "",
		MaxCards:          8,
		RefreshIntervalMs: 2000,
	}
}

func NormalizeRoutingMode(raw string) string {
	switch strings.ToLower(strings.TrimSpace(raw)) {
	case "primaryonly", "primary_only", "primary":
		return "PrimaryOnly"
	case "activemonitor", "active_monitor", "active":
		return "ActiveMonitor"
	default:
		return "Mirror"
	}
}

// truncateUTF8Bytes 按 UTF-8 rune 边界安全截断字符串，避免截断在多字节字符中间。
func truncateUTF8Bytes(s string, maxBytes int) string {
	if len(s) <= maxBytes {
		return s
	}
	end := 0
	for i, r := range s {
		rl := utf8.RuneLen(r)
		if rl < 0 {
			rl = 1
		}
		if i+rl > maxBytes {
			break
		}
		end = i + rl
	}
	return s[:end]
}

func SanitizeMultiMonitor(raw MultiMonitorSettings) MultiMonitorSettings {
	out := MultiMonitorSettings{
		Enabled:                  raw.Enabled,
		RoutingMode:              NormalizeRoutingMode(raw.RoutingMode),
		PerMonitorFullscreenHide: raw.PerMonitorFullscreenHide,
		EnabledDisplays:          make([]string, 0, len(raw.EnabledDisplays)),
	}
	seen := make(map[string]struct{}, len(raw.EnabledDisplays))
	for _, entry := range raw.EnabledDisplays {
		id := strings.TrimSpace(entry)
		if id == "" {
			continue
		}
		id = truncateUTF8Bytes(id, MaxDisplayIDLength)
		key := strings.ToLower(id)
		if _, dup := seen[key]; dup {
			continue
		}
		seen[key] = struct{}{}
		out.EnabledDisplays = append(out.EnabledDisplays, id)
		if len(out.EnabledDisplays) >= MaxSecondaryDisplays {
			break
		}
	}
	return out
}

func IsSafePluginDirectory(dir string) bool {
	if dir == "" {
		return true
	}
	if len(dir) > MaxPluginDirectoryPath {
		return false
	}
	if strings.Contains(dir, "..") || strings.HasPrefix(dir, `\\`) || strings.HasPrefix(dir, "//") {
		return false
	}
	for i := 0; i < len(dir); i++ {
		if dir[i] < 0x20 || dir[i] == 0x7F {
			return false
		}
	}
	if colon := strings.IndexByte(dir, ':'); colon >= 0 {
		if colon != 1 || !((dir[0] >= 'a' && dir[0] <= 'z') || (dir[0] >= 'A' && dir[0] <= 'Z')) || strings.IndexByte(dir[2:], ':') >= 0 {
			return false
		}
		if len(dir) < 3 || (dir[2] != '\\' && dir[2] != '/') {
			return false
		}
	}
	lower := strings.ReplaceAll(strings.ToLower(dir), "/", `\`)
	if strings.Contains(lower, `\windows\system32`) || strings.Contains(lower, `\windows\syswow64`) || lower == `c:\windows` || lower == `c:\windows\` {
		return false
	}
	return true
}

func SanitizePluginCards(raw PluginCardsSettings) PluginCardsSettings {
	out := raw
	if !IsSafePluginDirectory(out.Directory) {
		out.Directory = ""
	}
	if out.MaxCards < MinPluginCardsLimit {
		out.MaxCards = MinPluginCardsLimit
	} else if out.MaxCards > MaxPluginCardsLimit {
		out.MaxCards = MaxPluginCardsLimit
	}
	if out.RefreshIntervalMs < MinPluginRefreshMs {
		out.RefreshIntervalMs = MinPluginRefreshMs
	} else if out.RefreshIntervalMs > MaxPluginRefreshMs {
		out.RefreshIntervalMs = MaxPluginRefreshMs
	}
	return out
}

func ParseMultiMonitorFromMap(m map[string]any) MultiMonitorSettings {
	cfg := DefaultMultiMonitorSettings()
	if m == nil {
		return cfg
	}
	if v, ok := m["enabled"].(bool); ok {
		cfg.Enabled = v
	}
	if v, ok := m["routingMode"].(string); ok {
		cfg.RoutingMode = v
	}
	if v, ok := m["perMonitorFullscreenHide"].(bool); ok {
		cfg.PerMonitorFullscreenHide = v
	}
	if rawList, ok := m["enabledDisplays"].([]any); ok {
		for _, item := range rawList {
			if s, ok := item.(string); ok {
				cfg.EnabledDisplays = append(cfg.EnabledDisplays, s)
			}
		}
	}
	return SanitizeMultiMonitor(cfg)
}

func ParsePluginCardsFromMap(m map[string]any) PluginCardsSettings {
	cfg := DefaultPluginCardsSettings()
	if m == nil {
		return cfg
	}
	if v, ok := m["enabled"].(bool); ok {
		cfg.Enabled = v
	}
	if v, ok := m["directory"].(string); ok {
		cfg.Directory = v
	}
	if v, ok := m["maxCards"].(float64); ok {
		cfg.MaxCards = int(v)
	}
	if v, ok := m["refreshIntervalMs"].(float64); ok {
		cfg.RefreshIntervalMs = int(v)
	}
	return SanitizePluginCards(cfg)
}
