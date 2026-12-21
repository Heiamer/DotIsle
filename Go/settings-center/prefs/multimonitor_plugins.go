package prefs

import (
	"bytes"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"unicode"
	"unicode/utf8"
)

const (
	RoutingMirror        = "Mirror"
	RoutingPrimaryOnly   = "PrimaryOnly"
	RoutingActiveMonitor = "ActiveMonitor"

	MaxEnabledDisplays  = 16
	MaxDisplayIDLength  = 256
	MaxPluginCardsLimit = 16
	MaxPluginDirLength  = 512
)

// MultiMonitorSettings mirrors C++ settings.json "MultiMonitor".
type MultiMonitorSettings struct {
	Enabled                  bool     `json:"enabled"`
	RoutingMode              string   `json:"routingMode"`
	PerMonitorFullscreenHide bool     `json:"perMonitorFullscreenHide"`
	EnabledDisplays          []string `json:"enabledDisplays"`
}

// PluginCardsSettings mirrors C++ settings.json "PluginCards".
type PluginCardsSettings struct {
	Enabled           bool   `json:"enabled"`
	Directory         string `json:"directory"`
	MaxCards          int    `json:"maxCards"`
	RefreshIntervalMs int    `json:"refreshIntervalMs"`
}

// IslandExtensionSettings groups PR 5 settings.json fields with C++/Go parity.
type IslandExtensionSettings struct {
	MultiMonitor MultiMonitorSettings `json:"MultiMonitor"`
	PluginCards  PluginCardsSettings  `json:"PluginCards"`
}

func DefaultMultiMonitorSettings() MultiMonitorSettings {
	return MultiMonitorSettings{
		Enabled:                  false,
		RoutingMode:              RoutingMirror,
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

func DefaultIslandExtensionSettings() IslandExtensionSettings {
	return IslandExtensionSettings{
		MultiMonitor: DefaultMultiMonitorSettings(),
		PluginCards:  DefaultPluginCardsSettings(),
	}
}

func ValidRoutingMode(mode string) bool {
	return mode == RoutingMirror || mode == RoutingPrimaryOnly || mode == RoutingActiveMonitor
}

func SafePluginDirectory(dir string) bool {
	if dir == "" {
		return true
	}
	if len(dir) > MaxPluginDirLength || !utf8.ValidString(dir) {
		return false
	}
	if strings.Contains(dir, "..") || strings.HasPrefix(dir, `\\`) || strings.HasPrefix(dir, "//") {
		return false
	}
	for _, r := range dir {
		if r < 0x20 || r == 0x7F {
			return false
		}
	}
	return true
}

func SanitizeMultiMonitor(in MultiMonitorSettings) MultiMonitorSettings {
	out := in
	if !ValidRoutingMode(out.RoutingMode) {
		out.RoutingMode = RoutingMirror
	}
	cleaned := make([]string, 0, len(in.EnabledDisplays))
	seen := make(map[string]struct{}, len(in.EnabledDisplays))
	for _, raw := range in.EnabledDisplays {
		if len(cleaned) >= MaxEnabledDisplays {
			break
		}
		var b strings.Builder
		for _, r := range raw {
			if !unicode.IsControl(r) {
				b.WriteRune(r)
			}
		}
		id := strings.TrimSpace(b.String())
		if id == "" {
			continue
		}
		if len(id) > MaxDisplayIDLength {
			id = id[:MaxDisplayIDLength]
		}
		lower := strings.ToLower(id)
		if _, exists := seen[lower]; exists {
			continue
		}
		seen[lower] = struct{}{}
		cleaned = append(cleaned, id)
	}
	out.EnabledDisplays = cleaned
	return out
}

func SanitizePluginCards(in PluginCardsSettings) PluginCardsSettings {
	out := in
	if !SafePluginDirectory(out.Directory) {
		out.Directory = ""
	}
	if out.MaxCards < 1 {
		out.MaxCards = 1
	} else if out.MaxCards > MaxPluginCardsLimit {
		out.MaxCards = MaxPluginCardsLimit
	}
	if out.RefreshIntervalMs < 500 {
		out.RefreshIntervalMs = 500
	} else if out.RefreshIntervalMs > 60000 {
		out.RefreshIntervalMs = 60000
	}
	return out
}

// ParseMultiMonitorFromMap decodes the "MultiMonitor" object from a native settings snapshot.
func ParseMultiMonitorFromMap(settings map[string]any) MultiMonitorSettings {
	out := DefaultMultiMonitorSettings()
	raw, ok := settings["MultiMonitor"].(map[string]any)
	if !ok {
		return out
	}
	if v, ok := raw["enabled"].(bool); ok {
		out.Enabled = v
	}
	if v, ok := raw["routingMode"].(string); ok {
		out.RoutingMode = v
	}
	if v, ok := raw["perMonitorFullscreenHide"].(bool); ok {
		out.PerMonitorFullscreenHide = v
	}
	switch list := raw["enabledDisplays"].(type) {
	case []any:
		out.EnabledDisplays = make([]string, 0, len(list))
		for _, item := range list {
			if s, ok := item.(string); ok {
				out.EnabledDisplays = append(out.EnabledDisplays, s)
			}
		}
	case []string:
		out.EnabledDisplays = append([]string{}, list...)
	}
	return SanitizeMultiMonitor(out)
}

// ParsePluginCardsFromMap decodes the "PluginCards" object from a native settings snapshot.
func ParsePluginCardsFromMap(settings map[string]any) PluginCardsSettings {
	out := DefaultPluginCardsSettings()
	raw, ok := settings["PluginCards"].(map[string]any)
	if !ok {
		return out
	}
	if v, ok := raw["enabled"].(bool); ok {
		out.Enabled = v
	}
	if v, ok := raw["directory"].(string); ok {
		out.Directory = v
	}
	if v, ok := raw["maxCards"].(float64); ok {
		out.MaxCards = int(v)
	} else if v, ok := raw["maxCards"].(int); ok {
		out.MaxCards = v
	}
	if v, ok := raw["refreshIntervalMs"].(float64); ok {
		out.RefreshIntervalMs = int(v)
	} else if v, ok := raw["refreshIntervalMs"].(int); ok {
		out.RefreshIntervalMs = v
	}
	return SanitizePluginCards(out)
}

// LoadIslandExtensionSettings reads MultiMonitor/PluginCards from settings.json without
// modifying corrupted files (corrupted UTF-8 or JSON returns defaults + ErrPrefs).
func LoadIslandExtensionSettings(path string) (IslandExtensionSettings, error) {
	cfg := DefaultIslandExtensionSettings()
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return cfg, nil
	}
	if err != nil {
		return cfg, err
	}
	raw = bytes.TrimPrefix(raw, []byte{0xEF, 0xBB, 0xBF})
	if !utf8.Valid(raw) {
		return DefaultIslandExtensionSettings(), ErrPrefs("settings.json 包含非法 UTF-8 字节，原文件已保留")
	}
	var root map[string]any
	if err := json.Unmarshal(raw, &root); err != nil {
		return DefaultIslandExtensionSettings(), ErrPrefs("settings.json 读取失败，原文件已保留：" + err.Error())
	}
	cfg.MultiMonitor = ParseMultiMonitorFromMap(root)
	cfg.PluginCards = ParsePluginCardsFromMap(root)
	return cfg, nil
}

// LoadLocaleCatalog reads a UTF-8 JSON locale dictionary (zh-CN.json / en-US.json).
func LoadLocaleCatalog(path string) (map[string]string, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	raw = bytes.TrimPrefix(raw, []byte{0xEF, 0xBB, 0xBF})
	if !utf8.Valid(raw) {
		return nil, ErrPrefs("locale file is not valid UTF-8: " + filepath.Base(path))
	}
	var out map[string]string
	if err := json.Unmarshal(raw, &out); err != nil {
		return nil, err
	}
	return out, nil
}
