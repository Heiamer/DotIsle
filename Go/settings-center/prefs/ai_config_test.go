package prefs

import (
	"os"
	"path/filepath"
	"testing"
)

func TestLoadAiSettingsCompatThreeStates(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "settings.json")

	// 1. Clean install (no settings.json)
	clean, err := LoadAiSettingsCompat(path)
	if err != nil {
		t.Fatalf("clean install unexpected error: %v", err)
	}
	if clean.State != "clean" || clean.PreserveOriginal {
		t.Fatalf("unexpected clean state: %+v", clean)
	}
	if clean.AiSession.Enabled || clean.AiQuota.Enabled {
		t.Fatalf("clean install must default disabled: %+v", clean)
	}
	if !clean.AiSession.Claude || !clean.AiSession.Codex || !clean.AiSession.Gemini || clean.AiSession.ActiveWindowSec != 600 {
		t.Fatalf("unexpected default AiSessionConfig: %+v", clean.AiSession)
	}

	// 2. Upgrade from 5.6.2 (legacy settings.json without AiSessionMonitor)
	legacy := `{"AiQuotaMonitor":{"enabled":true,"codex":true,"fiveHour":25,"weekly":15,"relayCurrency":"CNY"},"AiQuotaSources":[],"IslandOpacity":100}`
	if err := os.WriteFile(path, []byte(legacy), 0600); err != nil {
		t.Fatal(err)
	}
	upgraded, err := LoadAiSettingsCompat(path)
	if err != nil {
		t.Fatalf("upgrade unexpected error: %v", err)
	}
	if upgraded.State != "upgraded" || upgraded.PreserveOriginal {
		t.Fatalf("expected upgraded state, got: %+v", upgraded)
	}
	if upgraded.AiSession.Enabled {
		t.Fatal("upgraded 5.6.2 settings must safely default AiSessionMonitor.enabled=false")
	}
	if !upgraded.AiQuota.Enabled || !upgraded.AiQuota.Codex || upgraded.AiQuota.RelayCurrency != "CNY" {
		t.Fatalf("legacy AiQuotaMonitor was not preserved: %+v", upgraded.AiQuota)
	}

	// 3. Full new config with clamping
	modern := `{"AiSessionMonitor":{"enabled":true,"claude":true,"codex":false,"gemini":true,"activeWindowSec":99999,"staleThresholdSec":10,"staleRetentionSec":99999,"approvalTimeoutSec":1,"allowApproval":true,"jumpToWindow":false}}`
	if err := os.WriteFile(path, []byte(modern), 0600); err != nil {
		t.Fatal(err)
	}
	loaded, err := LoadAiSettingsCompat(path)
	if err != nil {
		t.Fatalf("modern load error: %v", err)
	}
	if loaded.State != "loaded" || !loaded.AiSession.Enabled || loaded.AiSession.Codex || loaded.AiSession.JumpToWindow ||
		loaded.AiSession.ActiveWindowSec != 3600 || loaded.AiSession.StaleThresholdSec != 30 ||
		loaded.AiSession.StaleRetentionSec != 7200 || loaded.AiSession.ApprovalTimeoutSec != 5 {
		t.Fatalf("unexpected modern loaded config: %+v", loaded.AiSession)
	}

	// 4. Corrupt JSON -> preserve original file bytes untouched
	corruptRaw := `{"AiQuotaMonitor": [broken`
	if err := os.WriteFile(path, []byte(corruptRaw), 0600); err != nil {
		t.Fatal(err)
	}
	corrupt, err := LoadAiSettingsCompat(path)
	if err == nil {
		t.Fatal("corrupt JSON must return error")
	}
	if corrupt.State != "corrupt" || !corrupt.PreserveOriginal || corrupt.AiSession.Enabled {
		t.Fatalf("unexpected corrupt result: %+v", corrupt)
	}
	after, readErr := os.ReadFile(path)
	if readErr != nil || string(after) != corruptRaw {
		t.Fatalf("corrupt original file was altered: %q (err=%v)", string(after), readErr)
	}
}
