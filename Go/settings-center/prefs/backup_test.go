package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestExportImportBackupAndChecksumValidation(t *testing.T) {
	dataDir := t.TempDir()
	initial := map[string]any{
		"ThemeMode":            "Dark",
		"IslandScale":          1.15,
		"StartupSignature":     true,
		"AiSessionMonitor":     DefaultAiSessionMonitor().ToMap(),
		"ImAggregator":         DefaultImAggregator().ToMap(),
		"CalendarSync":         DefaultCalendarSync().ToConfigMap(),
		"FileShelf":            DefaultFileShelf().ToMap(),
		"multiMonitor":         DefaultMultiMonitor().ToMap(),
		"DesktopWidgetTheme":   "couiDark",
		"AutoCheckUpdatesFlag": true,
	}
	rawInit, err := json.MarshalIndent(initial, "", "  ")
	if err != nil {
		t.Fatal(err)
	}
	settingsPath := filepath.Join(dataDir, "settings.json")
	if err := os.WriteFile(settingsPath, rawInit, 0o600); err != nil {
		t.Fatal(err)
	}

	exportPath := filepath.Join(t.TempDir(), "my-backup.json")
	exp := ExportConfigBackup(dataDir, exportPath, nil, "manual")
	if !exp.Success {
		t.Fatalf("ExportConfigBackup failed: %+v", exp)
	}

	// Mutate settings.json so we can verify import restores it.
	if err := os.WriteFile(settingsPath, []byte(`{"ThemeMode":"Light","IslandScale":0.8}`), 0o600); err != nil {
		t.Fatal(err)
	}

	imp := ImportConfigBackup(dataDir, exportPath)
	if !imp.Success || imp.AutoBackupPath == "" {
		t.Fatalf("ImportConfigBackup failed: %+v", imp)
	}
	if _, err := os.Stat(imp.AutoBackupPath); err != nil {
		t.Fatalf("expected auto-backup at %s: %v", imp.AutoBackupPath, err)
	}

	restoredRaw, err := os.ReadFile(settingsPath)
	if err != nil {
		t.Fatal(err)
	}
	var restored map[string]any
	if err := json.Unmarshal(restoredRaw, &restored); err != nil {
		t.Fatal(err)
	}
	if restored["ThemeMode"] != "Dark" || restored["DesktopWidgetTheme"] != "couiDark" {
		t.Fatalf("restored settings mismatch: %#v", restored)
	}

	// Tamper with exported backup checksum -> must be rejected.
	exportedBytes, err := os.ReadFile(exportPath)
	if err != nil {
		t.Fatal(err)
	}
	tampered := strings.Replace(string(exportedBytes), `"ThemeMode": "Dark"`, `"ThemeMode": "Tampered"`, 1)
	tamperedPath := filepath.Join(t.TempDir(), "tampered.json")
	if err := os.WriteFile(tamperedPath, []byte(tampered), 0o600); err != nil {
		t.Fatal(err)
	}
	badRes := ImportConfigBackup(dataDir, tamperedPath)
	if badRes.Success {
		t.Fatalf("expected tampered backup checksum mismatch to fail")
	}
}

func TestValidateBackupJSONRawAndMalformed(t *testing.T) {
	// Raw settings.json without envelope should be accepted if it has recognized keys.
	rawValid := []byte(`{"ThemeMode":"Light","AutoStart":true}`)
	v := ValidateBackupJSON(rawValid)
	if !v.Valid || !v.IsRawSettingsJSON {
		t.Fatalf("expected raw settings.json to validate: %+v", v)
	}
	settingsObj, _ := v.Files["settings.json"].(map[string]any)
	if settingsObj["ThemeMode"] != "Light" {
		t.Fatalf("expected ThemeMode=Light in parsed files, got %#v", v.Files)
	}

	// Malformed JSON must fail.
	if res := ValidateBackupJSON([]byte(`{invalid`)); res.Valid {
		t.Fatalf("expected malformed JSON to fail")
	}

	// Unrecognized JSON object must fail.
	if res := ValidateBackupJSON([]byte(`{"randomKey":123}`)); res.Valid {
		t.Fatalf("expected unrecognized JSON object to fail")
	}

	// Path traversal filename check.
	if isSafeManagedFilename("../evil.json") || isSafeManagedFilename(`a\b.json`) || !isSafeManagedFilename("dotisle-backup.json") {
		t.Fatalf("isSafeManagedFilename check failed")
	}
}

func TestResetToFactoryDefaultsCreatesAutoBackup(t *testing.T) {
	dataDir := t.TempDir()
	settingsPath := filepath.Join(dataDir, "settings.json")
	if err := os.WriteFile(settingsPath, []byte(`{"ThemeMode":"Dark","IslandScale":1.4}`), 0o600); err != nil {
		t.Fatal(err)
	}

	res := ResetToFactoryDefaults(dataDir)
	if !res.Success {
		t.Fatalf("ResetToFactoryDefaults failed: %+v", res)
	}
	if res.AutoBackupPath == "" {
		t.Fatalf("expected pre-reset auto-backup path")
	}

	backups := ListAutoBackups(dataDir)
	if len(backups) == 0 {
		t.Fatalf("expected at least 1 auto-backup listed")
	}

	resetRaw, err := os.ReadFile(settingsPath)
	if err != nil {
		t.Fatal(err)
	}
	var obj map[string]any
	if err := json.Unmarshal(resetRaw, &obj); err != nil {
		t.Fatal(err)
	}
	if obj["SettingsTheme"] != "System" || obj["StartupSignatureEnabled"] != true {
		t.Fatalf("expected factory default SettingsTheme=System, got %v", obj["SettingsTheme"])
	}
}
