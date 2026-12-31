package prefs

import (
	"os"
	"path/filepath"
	"testing"
)

func TestBatch5DeclarativeSpecKeyExemptionAndDraftsAllowlist(t *testing.T) {
	foundDrafts := false
	for _, f := range AllowedSubsystemDataFiles {
		if f == "WidgetStudio/drafts.json" {
			foundDrafts = true
			break
		}
	}
	if !foundDrafts {
		t.Fatalf("expected WidgetStudio/drafts.json in AllowedSubsystemDataFiles")
	}

	input := map[string]any{
		"apiKey": "sk-top-level-secret",
		"declarativeSpec": map[string]any{
			"settings": []any{
				map[string]any{"key": "goal", "default": 8},
				map[string]any{"key": "sk-secret-token-value-123456", "default": 1},
			},
			"actions": map[string]any{
				"addCup": map[string]any{"op": "increment", "key": "cups"},
				"reset":  map[string]any{"op": "reset", "stateKey": "cups"},
			},
		},
	}
	var stripped []string
	out := StripSensitiveFields(input, "root", &stripped).(map[string]any)
	if _, exists := out["apiKey"]; exists {
		t.Fatalf("expected top-level apiKey stripped")
	}
	ds := out["declarativeSpec"].(map[string]any)
	settings := ds["settings"].([]any)
	if settings[0].(map[string]any)["key"] != "goal" {
		t.Fatalf("expected declarativeSpec.settings[0].key='goal' preserved, got %+v", settings[0])
	}
	if _, exists := settings[1].(map[string]any)["key"]; exists {
		t.Fatalf("expected secret-like value in declarativeSpec.settings[1].key still stripped")
	}
	actions := ds["actions"].(map[string]any)
	if actions["addCup"].(map[string]any)["key"] != "cups" {
		t.Fatalf("expected declarativeSpec.actions.addCup.key='cups' preserved, got %+v", actions["addCup"])
	}
}

func TestBatch5MusicModeAndFiveMaterialsNormalization(t *testing.T) {
	in := map[string]any{
		"MusicCardMode":          "lyrics",
		"ClassicCapsuleMaterial": "Mica",
		"IslandMaterial":         "Obsidian",
		"MiniMaterial":           "MonetBlur",
		"MiniExpandedMaterial":   "ColorCard",
		"PopupMaterial":          "InvalidMaterialName",
	}

	synced := NormalizeSyncedSettingsMap(in)
	if synced["MusicCardMode"] != "LyricsOnly" {
		t.Fatalf("NormalizeSyncedSettingsMap MusicCardMode want LyricsOnly, got %v", synced["MusicCardMode"])
	}
	wantMats := map[string]string{
		"ClassicCapsuleMaterial": "MonetFrost",
		"IslandMaterial":         "SolidDark",
		"MiniMaterial":           "MonetGlass",
		"MiniExpandedMaterial":   "ColorCard",
		"PopupMaterial":          "LiquidGlass",
	}
	for k, want := range wantMats {
		if synced[k] != want {
			t.Fatalf("NormalizeSyncedSettingsMap %s want %s, got %v", k, want, synced[k])
		}
	}

	backupNorm := NormalizeSettingsMap(in)
	if backupNorm["MusicCardMode"] != "LyricsOnly" {
		t.Fatalf("NormalizeSettingsMap MusicCardMode want LyricsOnly, got %v", backupNorm["MusicCardMode"])
	}
	for k, want := range wantMats {
		if backupNorm[k] != want {
			t.Fatalf("NormalizeSettingsMap %s want %s, got %v", k, want, backupNorm[k])
		}
	}
}

func TestBatch5BackupImportClearsCorruptLockAfterPostCommitValidation(t *testing.T) {
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	prefsPath := filepath.Join(dir, "preferences.json")

	if err := os.WriteFile(settingsPath, []byte(`{"Language":"zh-CN","MusicCardMode":"Split"}`), 0o600); err != nil {
		t.Fatalf("seed settings.json: %v", err)
	}
	if err := os.WriteFile(prefsPath, []byte(`{"dark":true,"scale":1.0}`), 0o600); err != nil {
		t.Fatalf("seed preferences.json: %v", err)
	}

	backupPath := filepath.Join(t.TempDir(), "backup.json")
	if _, err := ExportConfigBackup(dir, backupPath, ExportBackupOptions{}); err != nil {
		t.Fatalf("ExportConfigBackup failed: %v", err)
	}
	backupRaw, err := os.ReadFile(backupPath)
	if err != nil {
		t.Fatalf("read backup file: %v", err)
	}

	// Corrupt both files and enter read-only state
	if err := os.WriteFile(settingsPath, []byte("{corrupt"), 0o600); err != nil {
		t.Fatalf("corrupt settings.json: %v", err)
	}
	if err := os.WriteFile(prefsPath, []byte("{corrupt"), 0o600); err != nil {
		t.Fatalf("corrupt preferences.json: %v", err)
	}
	MarkCorrupt(settingsPath, "test corrupt settings")
	MarkCorrupt(prefsPath, "test corrupt prefs")
	if err := CheckWritable(settingsPath); err == nil {
		t.Fatalf("expected settingsPath to be read-only while corrupt")
	}

	if _, err := ImportConfigBackupBytes(dir, backupRaw, -1); err != nil {
		t.Fatalf("ImportConfigBackupBytes failed: %v", err)
	}
	if err := CheckWritable(settingsPath); err != nil {
		t.Fatalf("expected settingsPath unlocked after valid backup import, got %v", err)
	}
	if err := CheckWritable(prefsPath); err != nil {
		t.Fatalf("expected prefsPath unlocked after valid backup import, got %v", err)
	}
}
