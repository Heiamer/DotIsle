package ui

import (
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
)

func TestBackupPanelExportImportAndCorruptedRejection(t *testing.T) {
	defer i18n.SetLanguage(i18n.LangZH)
	i18n.SetLanguage(i18n.LangEN)

	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	orig := `{"SettingsTheme":"Dark","CompactWidth":320,"Language":"en-US"}`
	if err := os.WriteFile(settingsPath, []byte(orig), 0o644); err != nil {
		t.Fatalf("write settings.json: %v", err)
	}

	app := &App{
		Data:  dir,
		Prefs: prefs.Default(),
		State: map[string]any{
			"settings": map[string]any{
				"SettingsTheme": "Dark",
				"CompactWidth":  float64(320),
				"Language":      "en-US",
				"apiKey":        "sk-must-be-stripped",
			},
		},
	}

	exportFile := filepath.Join(dir, "out.json")
	if err := app.exportBackupToPath(exportFile); err != nil {
		t.Fatalf("exportBackupToPath failed: %v", err)
	}
	if app.backup.statusError || app.backup.statusText == "" {
		t.Fatalf("unexpected export status: err=%v text=%q", app.backup.statusError, app.backup.statusText)
	}
	if backupStringHasCJK(app.backup.statusText) || backupStringHasCJK(app.backup.lastMeta) {
		t.Fatalf("Chinese leaked in en-US UI status: status=%q meta=%q", app.backup.statusText, app.backup.lastMeta)
	}

	// Attempt corrupted import: must fail with English message and preserve settings.json.
	badFile := filepath.Join(dir, "bad.json")
	if err := os.WriteFile(badFile, []byte(`{"schemaVersion":1,"settings":`), 0o644); err != nil {
		t.Fatalf("write bad.json: %v", err)
	}
	if err := app.importBackupFromPath(badFile); err == nil {
		t.Fatalf("expected corrupted import to fail")
	}
	if !app.backup.statusError || backupStringHasCJK(app.backup.statusText) {
		t.Fatalf("unexpected corrupted error state in en-US: err=%v text=%q", app.backup.statusError, app.backup.statusText)
	}
	afterBad, err := os.ReadFile(settingsPath)
	if err != nil || string(afterBad) != orig {
		t.Fatalf("corrupted import modified settings.json: got %q want %q", string(afterBad), orig)
	}

	// Valid import succeeds and syncs language.
	if err := app.importBackupFromPath(exportFile); err != nil {
		t.Fatalf("valid importBackupFromPath failed: %v", err)
	}
	if app.backup.statusError || app.backup.lastRollback == "" {
		t.Fatalf("expected success and rollback snapshot, got err=%v rollback=%q", app.backup.statusError, app.backup.lastRollback)
	}
}

func TestFactoryResetTwoStepConfirmationGuard(t *testing.T) {
	defer i18n.SetLanguage(i18n.LangZH)
	i18n.SetLanguage(i18n.LangEN)

	dir := t.TempDir()
	settingsPath := filepath.Join(dir, "settings.json")
	custom := `{"SettingsTheme":"Dark","CompactWidth":350,"Language":"en-US"}`
	if err := os.WriteFile(settingsPath, []byte(custom), 0o644); err != nil {
		t.Fatalf("write settings.json: %v", err)
	}

	app := &App{
		Data:  dir,
		Prefs: prefs.Default(),
		State: map[string]any{"settings": map[string]any{"Language": "en-US", "CompactWidth": float64(350)}},
	}

	// Step 1: Opening and cancelling confirmation dialog MUST NOT modify config.
	app.openFactoryResetDialog()
	if !app.backup.confirmResetOpen {
		t.Fatalf("expected confirmResetOpen == true")
	}
	app.cancelFactoryResetDialog()
	if app.backup.confirmResetOpen {
		t.Fatalf("expected confirmResetOpen == false after cancel")
	}
	rawAfterCancel, _ := os.ReadFile(settingsPath)
	if string(rawAfterCancel) != custom {
		t.Fatalf("cancelling factory reset modified settings.json")
	}

	// Step 2: Confirming factory reset restores defaults and switches language back to zh-CN.
	app.openFactoryResetDialog()
	if err := app.confirmFactoryReset(); err != nil {
		t.Fatalf("confirmFactoryReset failed: %v", err)
	}
	if app.backup.confirmResetOpen || app.backup.statusError {
		t.Fatalf("unexpected state after confirmFactoryReset: open=%v err=%v", app.backup.confirmResetOpen, app.backup.statusError)
	}
	if i18n.Language() != i18n.LangZH {
		t.Fatalf("expected language reset to zh-CN, got %q", i18n.Language())
	}
	if app.settings()["CompactWidth"] != float64(260) {
		t.Fatalf("expected CompactWidth reset to 260, got %v", app.settings()["CompactWidth"])
	}
}
