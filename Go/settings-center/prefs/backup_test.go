package prefs

import (
	"bytes"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/i18n"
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

func TestBackupBOMCorruptedRawAutoBackupAndLegacyImportMigration(t *testing.T) {
	t.Run("UTF8BOMValidationAndExport", func(t *testing.T) {
		dataDir := t.TempDir()
		bom := []byte{0xEF, 0xBB, 0xBF}
		if err := os.WriteFile(filepath.Join(dataDir, "settings.json"), append(append([]byte{}, bom...), []byte(`{"DesktopWidgetMaterial":"m3eLight","HoverExpand":false}`)...), 0o600); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(filepath.Join(dataDir, "widgets.json"), append(append([]byte{}, bom...), []byte(`[{"id":"w1"}]`)...), 0o600); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(filepath.Join(dataDir, "desktop_widgets.json"), append(append([]byte{}, bom...), []byte(`[{"id":"dw1"}]`)...), 0o600); err != nil {
			t.Fatal(err)
		}

		exportPath := filepath.Join(t.TempDir(), "bom-export.json")
		exp := ExportConfigBackup(dataDir, exportPath, nil, "manual")
		if !exp.Success {
			t.Fatalf("ExportConfigBackup on BOM files failed: %+v", exp)
		}
		exportedBytes, err := os.ReadFile(exportPath)
		if err != nil {
			t.Fatal(err)
		}
		// Validate with leading UTF-8 BOM as well.
		val := ValidateBackupJSON(append(append([]byte{}, bom...), exportedBytes...))
		if !val.Valid {
			t.Fatalf("ValidateBackupJSON with BOM failed: %+v", val)
		}
		if _, ok := val.Files["widgets.json"]; !ok {
			t.Fatalf("expected widgets.json in exported backup")
		}
		if _, ok := val.Files["desktop_widgets.json"]; !ok {
			t.Fatalf("expected desktop_widgets.json in exported backup")
		}
	})

	t.Run("CorruptedSettingsPreservesRawBytesInAutoBackup", func(t *testing.T) {
		dataDir := t.TempDir()
		corruptRaw := []byte("{broken json user edits /* keep me */")
		settingsPath := filepath.Join(dataDir, "settings.json")
		if err := os.WriteFile(settingsPath, corruptRaw, 0o600); err != nil {
			t.Fatal(err)
		}
		resetRes := ResetToFactoryDefaults(dataDir)
		if !resetRes.Success || resetRes.AutoBackupPath == "" {
			t.Fatalf("ResetToFactoryDefaults failed: %+v", resetRes)
		}
		backupBytes, err := os.ReadFile(resetRes.AutoBackupPath)
		if err != nil {
			t.Fatal(err)
		}
		if !bytes.Equal(backupBytes, corruptRaw) {
			t.Fatalf("auto-backup did not preserve exact raw corrupted bytes: got %q, want %q", backupBytes, corruptRaw)
		}
	})

	t.Run("MinimalLegacyRawImportMigratesMaterials", func(t *testing.T) {
		dataDir := t.TempDir()
		srcPath := filepath.Join(t.TempDir(), "legacy-raw.json")
		legacyRaw := []byte(`{"DesktopWidgetMaterial":"m3eLight","WidgetMaterial":"m3eDark","OverviewWidgets":[{"id":"o1","material":"m3eDark"}]}`)
		if err := os.WriteFile(srcPath, legacyRaw, 0o600); err != nil {
			t.Fatal(err)
		}
		imp := ImportConfigBackup(dataDir, srcPath)
		if !imp.Success {
			t.Fatalf("ImportConfigBackup minimal legacy failed: %+v", imp)
		}
		restored, err := readJSONFileObject(filepath.Join(dataDir, "settings.json"))
		if err != nil {
			t.Fatal(err)
		}
		if restored["DesktopWidgetMaterial"] != "couiLight" || restored["WidgetMaterial"] != "couiDark" {
			t.Fatalf("imported legacy materials not migrated: %#v", restored)
		}
		ov, _ := restored["OverviewWidgets"].([]any)
		if len(ov) != 1 || ov[0].(map[string]any)["material"] != "couiDark" {
			t.Fatalf("imported OverviewWidgets not migrated: %#v", ov)
		}
	})
}

func TestDefaultIslandSettingsMapParityWithCppDefaults(t *testing.T) {
	t.Cleanup(func() {
		i18n.SetSystemLocaleOverrideForTest("")
	})

	i18n.SetSystemLocaleOverrideForTest("zh-CN")
	zhDefaults := DefaultIslandSettingsMap()
	if zhDefaults["HoverExpand"] != false {
		t.Errorf("HoverExpand = %v, want false", zhDefaults["HoverExpand"])
	}
	if zhDefaults["ClickAnywhereExpand"] != true {
		t.Errorf("ClickAnywhereExpand = %v, want true", zhDefaults["ClickAnywhereExpand"])
	}
	if zhDefaults["HideWhenPaused"] != true {
		t.Errorf("HideWhenPaused = %v, want true", zhDefaults["HideWhenPaused"])
	}
	if zhDefaults["CompactTranslation"] != true {
		t.Errorf("CompactTranslation = %v, want true", zhDefaults["CompactTranslation"])
	}
	if zhDefaults["IslandOpacity"] != 100 {
		t.Errorf("IslandOpacity = %v, want 100", zhDefaults["IslandOpacity"])
	}
	if zhDefaults["CapsuleCornerRadius"] != 21 {
		t.Errorf("CapsuleCornerRadius = %v, want 21", zhDefaults["CapsuleCornerRadius"])
	}
	if zhDefaults["UpdateSource"] != "gitcode" {
		t.Errorf("zh-CN UpdateSource = %v, want gitcode", zhDefaults["UpdateSource"])
	}

	i18n.SetSystemLocaleOverrideForTest("en-US")
	enDefaults := DefaultIslandSettingsMap()
	if enDefaults["UpdateSource"] != "github" {
		t.Errorf("en-US UpdateSource = %v, want github", enDefaults["UpdateSource"])
	}

	inbox, _ := enDefaults["UnreadInbox"].(map[string]any)
	if inbox["maxItems"] != 100 || inbox["includeIm"] != true || inbox["autoMarkReadOnClick"] != true {
		t.Errorf("UnreadInbox defaults mismatch: %#v", inbox)
	}
	shelf, _ := enDefaults["FileShelf"].(map[string]any)
	if shelf["mode"] != "copy" || shelf["ttlMinutes"] != 0 || shelf["maxItems"] != 20 || shelf["showPreviewBadge"] != true {
		t.Errorf("FileShelf defaults mismatch: %#v", shelf)
	}
}
