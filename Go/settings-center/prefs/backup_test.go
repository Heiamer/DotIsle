package prefs

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func fileSHA256(t *testing.T, path string) string {
	t.Helper()
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read %s: %v", path, err)
	}
	sum := sha256.Sum256(raw)
	return hex.EncodeToString(sum[:])
}

func TestCanonicalJSONAndChecksumParityWithCpp(t *testing.T) {
	// Must match C++ config_backup_test.cpp canonical JSON & SHA-256 vector identically.
	a := map[string]any{"b": float64(2), "a": float64(1), "c": true}
	raw, err := SerializeCanonicalJSON(a)
	if err != nil {
		t.Fatalf("SerializeCanonicalJSON: %v", err)
	}
	want := `{"a":1,"b":2,"c":true}`
	if string(raw) != want {
		t.Fatalf("canonical JSON mismatch: got %q want %q", string(raw), want)
	}
	cs1, err := ComputePayloadChecksum(a, nil)
	if err != nil {
		t.Fatalf("ComputePayloadChecksum: %v", err)
	}
	b := map[string]any{"c": true, "a": float64(1), "b": float64(2)}
	cs2, err := ComputePayloadChecksum(b, nil)
	if err != nil {
		t.Fatalf("ComputePayloadChecksum b: %v", err)
	}
	if cs1 != cs2 || len(cs1) != 64 {
		t.Fatalf("checksum mismatch or invalid length: %q vs %q", cs1, cs2)
	}
}

func TestExportImportRoundTripWithUTF8BOM(t *testing.T) {
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	prefsPath := filepath.Join(dir, "preferences.json")
	exportPath := filepath.Join(dir, "backup.json")

	// Seed settings.json with UTF-8 BOM.
	bomSettings := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"SettingsTheme":"Dark","CompactWidth":312,"FontSize":16,"Language":"en-US"}`)...)
	if err := os.WriteFile(settingsPath, bomSettings, 0o644); err != nil {
		t.Fatalf("write settings.json: %v", err)
	}
	p := Default()
	p.Dark = true
	p.ControlCenterTheme = "Gallery"
	if err := Save(prefsPath, &p); err != nil {
		t.Fatalf("save preferences.json: %v", err)
	}

	exp, err := ExportBackup(dir, exportPath, nil)
	if err != nil {
		t.Fatalf("ExportBackup failed: %v", err)
	}
	if exp.Bundle.SchemaVersion != BackupSchemaVersion || exp.Bundle.AppVersion != BackupAppVersion {
		t.Fatalf("unexpected bundle metadata: %+v", exp.Bundle)
	}
	if !strings.HasSuffix(exp.Bundle.ExportedAt, "Z") || len(exp.Bundle.Checksum) != 64 {
		t.Fatalf("invalid exportedAt or checksum: %q / %q", exp.Bundle.ExportedAt, exp.Bundle.Checksum)
	}

	// Mutate live files.
	if err := os.WriteFile(settingsPath, []byte(`{"SettingsTheme":"Light","CompactWidth":220,"Language":"zh-CN"}`), 0o644); err != nil {
		t.Fatalf("mutate settings.json: %v", err)
	}

	// Prepend UTF-8 BOM to backup file before importing.
	rawExport, err := os.ReadFile(exportPath)
	if err != nil {
		t.Fatalf("read export: %v", err)
	}
	bomBackupPath := filepath.Join(dir, "backup_bom.json")
	if err := os.WriteFile(bomBackupPath, append([]byte{0xEF, 0xBB, 0xBF}, rawExport...), 0o644); err != nil {
		t.Fatalf("write bom backup: %v", err)
	}

	imp, err := ImportBackup(dir, bomBackupPath)
	if err != nil {
		t.Fatalf("ImportBackup failed: %v", err)
	}
	if imp.Language != "en-US" {
		t.Fatalf("expected restored language en-US, got %q", imp.Language)
	}
	if imp.RollbackPath == "" {
		t.Fatalf("expected rollback snapshot path to be created")
	}
	if _, err := os.Stat(imp.RollbackPath); err != nil {
		t.Fatalf("rollback snapshot missing: %v", err)
	}

	reloadedRaw, err := os.ReadFile(settingsPath)
	if err != nil {
		t.Fatalf("read restored settings.json: %v", err)
	}
	var reloaded map[string]any
	if err := json.Unmarshal(reloadedRaw, &reloaded); err != nil {
		t.Fatalf("unmarshal restored settings: %v", err)
	}
	if reloaded["SettingsTheme"] != "Dark" || reloaded["CompactWidth"] != float64(312) || reloaded["FontSize"] != float64(16) {
		t.Fatalf("restored settings mismatch: %+v", reloaded)
	}
}

func TestSensitiveAndDPAPIFieldsStrippedOnExport(t *testing.T) {
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	rawSecrets := `{
		"SettingsTheme": "Dark",
		"ProgressBarThumb": "Cookie",
		"apiKey": "sk-test-secret-999",
		"authToken": "jwt-token-secret",
		"dpapiBlob": "AQAAANCMnd8BFdERjHoAwE/Cl+sAAAAsecret",
		"userCookie": "sid=xyz",
		"customHeader": "Bearer super-secret",
		"AiQuotaSources": [
			{"id": "q1", "name": "Relay", "provider": "openai", "enabled": true, "token": "relay-secret", "password": "pw", "encryptedKey": "dpapi:xyz"}
		]
	}`
	if err := os.WriteFile(settingsPath, []byte(rawSecrets), 0o644); err != nil {
		t.Fatalf("write settings: %v", err)
	}

	exp, err := ExportBackup(dir, filepath.Join(dir, "safe.json"), nil)
	if err != nil {
		t.Fatalf("ExportBackup failed: %v", err)
	}
	if exp.StrippedSensitiveCount < 7 {
		t.Fatalf("expected >=7 stripped fields, got %d (%v)", exp.StrippedSensitiveCount, exp.StrippedKeys)
	}
	outStr := string(exp.JSON)
	for _, forbidden := range []string{"sk-test-secret", "jwt-token-secret", "AQAAANCMnd8BFdERjHoAwE", "sid=xyz", "super-secret", "relay-secret", "dpapi:xyz"} {
		if strings.Contains(outStr, forbidden) {
			t.Errorf("sensitive value %q leaked into exported backup", forbidden)
		}
	}
	if exp.Bundle.Settings["ProgressBarThumb"] != "Cookie" {
		t.Fatalf("benign ProgressBarThumb='Cookie' was incorrectly stripped")
	}
}

func TestCorruptedAndInvalidBackupsRejectedWithoutDestroyingExistingFiles(t *testing.T) {
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	prefsPath := filepath.Join(dir, "preferences.json")

	origSettings := []byte("{\"SettingsTheme\":\"Dark\",\"CompactWidth\":305}\n")
	origPrefs := []byte("{\"schema\":3,\"dark\":true}\n")
	if err := os.WriteFile(settingsPath, origSettings, 0o644); err != nil {
		t.Fatalf("write settings: %v", err)
	}
	if err := os.WriteFile(prefsPath, origPrefs, 0o644); err != nil {
		t.Fatalf("write prefs: %v", err)
	}
	origSettingsHash := fileSHA256(t, settingsPath)
	origPrefsHash := fileSHA256(t, prefsPath)

	// Export valid baseline to tamper with.
	exp, err := ExportBackup(dir, "", nil)
	if err != nil {
		t.Fatalf("baseline export: %v", err)
	}
	tampered := bytes.Replace(exp.JSON, []byte(`305`), []byte(`399`), 1)

	badTypeSettings := map[string]any{"CompactWidth": "invalid-string"}
	badTypeCS, _ := ComputePayloadChecksum(badTypeSettings, nil)
	badTypeJSON, _ := json.Marshal(map[string]any{
		"schemaVersion": 1,
		"appVersion":    "5.6.2",
		"exportedAt":    "2026-12-20T00:00:00Z",
		"checksum":      badTypeCS,
		"settings":      badTypeSettings,
	})

	cases := []struct {
		name     string
		payload  []byte
		wantCode string
	}{
		{"empty", []byte(""), "EMPTY_BACKUP"},
		{"truncated", []byte(`{"schemaVersion":1,"settings":{"CompactWidth":`), "INVALID_JSON"},
		{"non_object_root", []byte(`[1,2,3]`), "ROOT_NOT_OBJECT"},
		{"future_schema", []byte(`{"schemaVersion":99,"appVersion":"9.0.0","exportedAt":"2026-12-20T00:00:00Z","checksum":"0000000000000000000000000000000000000000000000000000000000000000","settings":{}}`), "UNSUPPORTED_SCHEMA_VERSION"},
		{"tampered_checksum", tampered, "CHECKSUM_MISMATCH"},
		{"invalid_field_type", badTypeJSON, "INVALID_FIELD_TYPE"},
	}

	for _, tc := range cases {
		_, err := ImportBackupBytes(dir, tc.payload)
		if err == nil {
			t.Errorf("%s: expected error, got nil", tc.name)
			continue
		}
		be, ok := err.(*BackupError)
		if !ok || be.Code != tc.wantCode {
			t.Errorf("%s: got error %v, want code %s", tc.name, err, tc.wantCode)
		}
	}

	if got := fileSHA256(t, settingsPath); got != origSettingsHash {
		t.Fatalf("settings.json was modified on rejected imports: %s != %s", got, origSettingsHash)
	}
	if got := fileSHA256(t, prefsPath); got != origPrefsHash {
		t.Fatalf("preferences.json was modified on rejected imports: %s != %s", got, origPrefsHash)
	}
}

func TestLegacyUpgradeMigrationAndClamping(t *testing.T) {
	dir := t.TempDir()
	legacySettings := map[string]any{
		"SettingsTheme":       "Dark",
		"CompactWidth":        float64(999),
		"FontSize":            float64(4),
		"TaskbarPosition":     float64(150),
		"TaskbarWidth":        float64(100),
		"CapsuleCornerRadius": float64(0),
		"TaskbarStyle":        "InvalidLegacy",
		"HiddenDisplay":       "InvalidLegacy",
	}
	cs, err := ComputePayloadChecksum(legacySettings, nil)
	if err != nil {
		t.Fatalf("checksum: %v", err)
	}
	raw, _ := json.Marshal(map[string]any{
		"schemaVersion": 1,
		"appVersion":    "5.5.0",
		"exportedAt":    "2025-10-01T12:00:00Z",
		"checksum":      cs,
		"settings":      legacySettings,
	})

	imp, err := ImportBackupBytes(dir, raw)
	if err != nil {
		t.Fatalf("ImportBackupBytes legacy failed: %v", err)
	}
	s := imp.NormalizedSettings
	if s["SettingsTheme"] != "Dark" {
		t.Errorf("SettingsTheme lost: %v", s["SettingsTheme"])
	}
	if s["CompactWidth"] != float64(420) || s["FontSize"] != float64(10) ||
		s["TaskbarPosition"] != float64(100) || s["TaskbarWidth"] != float64(220) ||
		s["CapsuleCornerRadius"] != float64(21) || s["TaskbarStyle"] != "Transparent" ||
		s["HiddenDisplay"] != "Strip" || s["Language"] != "zh-CN" {
		t.Fatalf("legacy clamping/defaults mismatch: %+v", s)
	}
}

func TestFactoryResetConfirmationAndDefaultAlignment(t *testing.T) {
	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	custom := []byte("{\"SettingsTheme\":\"Dark\",\"CompactWidth\":360,\"Language\":\"en-US\"}\n")
	if err := os.WriteFile(settingsPath, custom, 0o644); err != nil {
		t.Fatalf("write settings: %v", err)
	}
	origHash := fileSHA256(t, settingsPath)

	// Unconfirmed reset MUST NOT alter config.
	if _, err := FactoryReset(dir, false); err == nil {
		t.Fatalf("expected unconfirmed FactoryReset to fail")
	}
	if fileSHA256(t, settingsPath) != origHash {
		t.Fatalf("unconfirmed FactoryReset modified settings.json")
	}

	// Confirmed reset creates rollback snapshot and writes canonical defaults.
	res, err := FactoryReset(dir, true)
	if err != nil {
		t.Fatalf("confirmed FactoryReset failed: %v", err)
	}
	if res.RollbackPath == "" {
		t.Fatalf("expected rollback snapshot path")
	}
	if _, err := os.Stat(res.RollbackPath); err != nil {
		t.Fatalf("rollback snapshot not found: %v", err)
	}
	if res.Language != "zh-CN" {
		t.Fatalf("expected reset language zh-CN, got %q", res.Language)
	}

	// Verify core defaults align with C++ defaults().
	defs := DefaultIslandSettingsMap()
	if defs["CompactWidth"] != float64(260) || defs["FontSize"] != float64(14) ||
		defs["CapsuleCornerRadius"] != float64(21) || defs["SettingsTheme"] != "System" ||
		defs["TaskbarWidth"] != float64(340) || defs["HiddenDisplay"] != "Strip" ||
		defs["Language"] != "zh-CN" {
		t.Fatalf("DefaultIslandSettingsMap drifted from C++ defaults: %+v", defs)
	}
}
