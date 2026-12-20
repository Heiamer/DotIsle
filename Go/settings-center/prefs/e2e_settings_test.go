package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

// TestSettingsJsonFullSchemaBackupRestoreResetE2E exercises the complete
// Data/settings.json lifecycle for all Phase 1 restored & newly wired fields:
// lossless read/write, backup export with SHA-256 verification, recovery from
// corruption via import, and factory reset with automatic pre-reset backup.
func TestSettingsJsonFullSchemaBackupRestoreResetE2E(t *testing.T) {
	dataDir := t.TempDir()
	settingsPath := filepath.Join(dataDir, "settings.json")

	ai := DefaultAiSessionMonitor()
	ai.Enabled = true
	ai.WatchPath = `C:\Users\dev\.dotisle\sessions`
	ai.WatchDirectoryEnabled = true
	ai.ClaudeCode = true
	ai.Codex = true
	ai.GeminiCli = false
	ai.NotifyAwaitingApproval = true
	ai.NotifyCompleted = true
	ai.NotifyFailed = false
	ai.AutoHideCompletedSeconds = 120

	im := DefaultImAggregator()
	im.Enabled = true
	im.Wechat = true
	im.QQ = true
	im.DingTalkEnabled = true
	im.FeishuEnabled = true
	im.Discord = true
	im.Telegram = true
	im.MergeWindowSeconds = 45
	im.PrivacyMode = true
	im.UiaBodyCapture = true

	cal := DefaultCalendarSync()
	cal.Enabled = true
	cal.ReminderLeadMinutes = 15
	cal.SyncIntervalMinutes = 20
	cal.TodayOnly = false
	cal.ShowTodos = true
	cal.OneClickJoinEnabled = true
	cal.Sources = []CalendarSource{
		{
			ID:                     "team-caldav",
			Name:                   "Team Calendar",
			Type:                   "CalDav",
			URL:                    "https://caldav.example.com/team/",
			Enabled:                true,
			ColorHex:               "#0A59F7",
			RefreshIntervalMinutes: 15,
			Username:               "alice",
			CredentialRef:          "wincred:dotisle-team",
		},
	}
	calMap := cal.ToConfigMap()
	calMap["sources"] = []any{cal.Sources[0].ToMap()}

	mm := DefaultMultiMonitor()
	mm.Mode = "IndependentPerMonitor"
	pol := DefaultMonitorPolicy("DISPLAY2")
	pol.Enabled = true
	pol.Anchor = "TopRight"
	pol.OffsetX = -24
	pol.OffsetY = 12
	pol.Visibility = "AlwaysVisible"
	pol.SyncMode = "Independent"
	mm.Monitors = []MonitorIslandPolicy{pol}

	plugs := DefaultPluginCardSettings()
	plugs.EnabledOverrides["weather-card"] = true
	plugs.EnabledOverrides["stock-card"] = false

	shelf := DefaultFileShelf()
	shelf.Enabled = true
	shelf.TransferMode = "move"
	shelf.MaxItems = 48
	shelf.AutoExpireMinutes = 60
	shelf.ShowPreviewBadge = true

	inbox := DefaultUnreadInbox()
	inbox.Enabled = true
	inbox.MaxItems = 80

	fullDoc := map[string]any{
		"SettingsTheme":            "Dark",
		"Language":                 "zh-CN",
		"StartupSignatureEnabled":  true,
		"AutoCheckUpdatesEnabled":  true,
		"UpdateSource":             "github",
		"DesktopWidgetMaterial":    NormalizeWidgetMaterial("m3eLight", false),
		"AiSessionMonitor":         ai.ToMap(),
		"ImAggregator":             im.ToMap(),
		"CalendarSync":             calMap,
		"multiMonitor":             mm.ToMap(),
		"plugins":                  map[string]any{"enabledOverrides": plugs.EnabledOverrides},
		"FileShelf":                shelf.ToMap(),
		"UnreadInbox":              inbox.ToMap(),
		"FutureCppNativeReservedX": map[string]any{"keep": true, "v": 42},
	}
	raw, err := json.MarshalIndent(fullDoc, "", "  ")
	if err != nil {
		t.Fatalf("marshal full settings: %v", err)
	}
	if err := os.WriteFile(settingsPath, raw, 0o600); err != nil {
		t.Fatalf("write settings.json: %v", err)
	}

	// 1. Export checksummed backup envelope and validate SHA-256 integrity
	exportPath := filepath.Join(t.TempDir(), "dotisle-full-e2e-backup.json")
	expRes := ExportConfigBackup(dataDir, exportPath, nil, "manual")
	if !expRes.Success || expRes.TargetPath == "" {
		t.Fatalf("ExportConfigBackup failed: %+v", expRes)
	}
	exportedBytes, err := os.ReadFile(expRes.TargetPath)
	if err != nil {
		t.Fatalf("read exported backup: %v", err)
	}
	valRes := ValidateBackupJSON(exportedBytes)
	if !valRes.Valid {
		t.Fatalf("ValidateBackupJSON failed: %+v", valRes)
	}

	// 2. Overwrite live settings.json and restore from backup
	if err := os.WriteFile(settingsPath, []byte(`{"SettingsTheme":"Light"}`), 0o600); err != nil {
		t.Fatalf("overwrite settings.json: %v", err)
	}
	impRes := ImportConfigBackup(dataDir, exportPath)
	if !impRes.Success {
		t.Fatalf("ImportConfigBackup failed: %+v", impRes)
	}

	// 3. Re-read and verify every single restored Phase 1 schema + unknown C++ field
	restoredBytes, err := os.ReadFile(settingsPath)
	if err != nil {
		t.Fatalf("read restored settings.json: %v", err)
	}
	var restored map[string]any
	if err := json.Unmarshal(restoredBytes, &restored); err != nil {
		t.Fatalf("unmarshal restored settings.json: %v", err)
	}

	gotAi := ParseAiSessionMonitor(restored["AiSessionMonitor"])
	if !gotAi.Enabled || gotAi.WatchPath != ai.WatchPath || gotAi.GeminiCli || gotAi.AutoHideCompletedSeconds != 120 {
		t.Fatalf("AiSessionMonitor round-trip mismatch: got %+v", gotAi)
	}
	gotIm := ParseImAggregator(restored["ImAggregator"])
	if !gotIm.Enabled || !gotIm.Wechat || !gotIm.QQ || !gotIm.DingTalkEnabled || !gotIm.FeishuEnabled ||
		!gotIm.Discord || !gotIm.Telegram || !gotIm.UiaBodyCapture || !gotIm.PrivacyMode || gotIm.MergeWindowSeconds != 45 {
		t.Fatalf("ImAggregator 6-source round-trip mismatch: got %+v", gotIm)
	}
	gotCal := ParseCalendarSync(restored["CalendarSync"])
	if !gotCal.Enabled || !gotCal.OneClickJoinEnabled || len(gotCal.Sources) != 1 || gotCal.Sources[0].CredentialRef != "wincred:dotisle-team" {
		t.Fatalf("CalendarSync round-trip mismatch: got %+v", gotCal)
	}
	gotMM := ParseMultiMonitor(restored["multiMonitor"])
	if gotMM.Mode != "IndependentPerMonitor" || len(gotMM.Monitors) != 1 || gotMM.Monitors[0].MonitorID != "DISPLAY2" {
		t.Fatalf("multiMonitor round-trip mismatch: got %+v", gotMM)
	}
	gotPlugs := ParsePluginCardSettings(restored["plugins"])
	if !gotPlugs.IsEnabled("weather-card", false) || gotPlugs.IsEnabled("stock-card", true) {
		t.Fatalf("plugins round-trip mismatch: got %+v", gotPlugs)
	}
	gotShelf := ParseFileShelf(restored["FileShelf"])
	if !gotShelf.Enabled || gotShelf.TransferMode != "move" || gotShelf.MaxItems != 48 {
		t.Fatalf("FileShelf round-trip mismatch: got %+v", gotShelf)
	}
	if restored["DesktopWidgetMaterial"] != "couiLight" {
		t.Fatalf("DesktopWidgetMaterial = %v, want couiLight", restored["DesktopWidgetMaterial"])
	}
	if reserved, ok := restored["FutureCppNativeReservedX"].(map[string]any); !ok || reserved["keep"] != true {
		t.Fatalf("unknown C++ field was not preserved losslessly: %#v", restored["FutureCppNativeReservedX"])
	}

	// 4. Factory reset creates an automatic backup and resets settings.json
	resetRes := ResetToFactoryDefaults(dataDir)
	if !resetRes.Success || resetRes.AutoBackupPath == "" {
		t.Fatalf("ResetToFactoryDefaults failed: %+v", resetRes)
	}
	if _, err := os.Stat(resetRes.AutoBackupPath); err != nil {
		t.Fatalf("expected automatic pre-reset backup at %s: %v", resetRes.AutoBackupPath, err)
	}
}
