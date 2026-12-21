package prefs

import (
	"encoding/json"
	"os"
)

// AiSessionConfig mirrors the C++ settings.json "AiSessionMonitor" object 1:1.
type AiSessionConfig struct {
	Enabled         bool `json:"enabled"`
	Claude          bool `json:"claude"`
	Codex           bool `json:"codex"`
	Gemini          bool `json:"gemini"`
	ActiveWindowSec int  `json:"activeWindowSec"`
	AllowApproval   bool `json:"allowApproval"`
	JumpToWindow    bool `json:"jumpToWindow"`
}

// AiQuotaConfig mirrors the C++ settings.json "AiQuotaMonitor" object 1:1.
type AiQuotaConfig struct {
	Enabled        bool   `json:"enabled"`
	Codex          bool   `json:"codex"`
	Claude         bool   `json:"claude"`
	Antigravity    bool   `json:"antigravity"`
	Cursor         bool   `json:"cursor"`
	CodexQuestions bool   `json:"codexQuestions"`
	FiveHour       int    `json:"fiveHour"`
	Weekly         int    `json:"weekly"`
	RelayCurrency  string `json:"relayCurrency"`
}

// AiSettingsCompat holds the parsed AI session & quota configuration loaded from settings.json.
type AiSettingsCompat struct {
	State            string // "clean" | "upgraded" | "loaded" | "corrupt"
	PreserveOriginal bool
	AiSession        AiSessionConfig
	AiQuota          AiQuotaConfig
}

func DefaultAiSessionConfig() AiSessionConfig {
	return AiSessionConfig{
		Enabled:         false,
		Claude:          true,
		Codex:           true,
		Gemini:          true,
		ActiveWindowSec: 600,
		AllowApproval:   true,
		JumpToWindow:    true,
	}
}

func DefaultAiQuotaConfig() AiQuotaConfig {
	return AiQuotaConfig{
		Enabled:       false,
		FiveHour:      20,
		Weekly:        10,
		RelayCurrency: "USD",
	}
}

// LoadAiSettingsCompat loads settings.json in a backward-compatible, non-destructive way:
//   - Missing file -> "clean" with safe defaults (all disabled).
//   - Legacy 5.6.2 JSON without AiSessionMonitor -> "upgraded" with safe defaults for AiSessionMonitor.
//   - Invalid JSON -> "corrupt" with PreserveOriginal=true and returns error without modifying the file.
func LoadAiSettingsCompat(path string) (AiSettingsCompat, error) {
	out := AiSettingsCompat{
		State:     "clean",
		AiSession: DefaultAiSessionConfig(),
		AiQuota:   DefaultAiQuotaConfig(),
	}
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return out, nil
	}
	if err != nil {
		out.State = "corrupt"
		out.PreserveOriginal = true
		return out, err
	}
	var root map[string]json.RawMessage
	if err := json.Unmarshal(raw, &root); err != nil || root == nil {
		out.State = "corrupt"
		out.PreserveOriginal = true
		return out, ErrPrefs("settings.json 格式损坏，原文件已保留")
	}
	if qRaw, ok := root["AiQuotaMonitor"]; ok && len(qRaw) > 0 {
		q := DefaultAiQuotaConfig()
		if err := json.Unmarshal(qRaw, &q); err == nil {
			if q.RelayCurrency != "USD" && q.RelayCurrency != "CNY" && q.RelayCurrency != "POINTS" {
				q.RelayCurrency = "USD"
			}
			out.AiQuota = q
		}
	}
	sRaw, hasSession := root["AiSessionMonitor"]
	if !hasSession || len(sRaw) == 0 {
		out.State = "upgraded"
		return out, nil
	}
	s := DefaultAiSessionConfig()
	if err := json.Unmarshal(sRaw, &s); err == nil {
		if s.ActiveWindowSec < 30 {
			s.ActiveWindowSec = 30
		} else if s.ActiveWindowSec > 3600 {
			s.ActiveWindowSec = 3600
		}
		out.AiSession = s
	}
	out.State = "loaded"
	return out, nil
}
