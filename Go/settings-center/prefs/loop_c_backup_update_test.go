package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestLoopCAutoCheckUpdatesDefaultTrue(t *testing.T) {
	defaults := DefaultIslandSettingsMap()
	val, ok := defaults["AutoCheckUpdatesEnabled"].(bool)
	if !ok || !val {
		t.Fatalf("expected DefaultIslandSettingsMap()[AutoCheckUpdatesEnabled] == true, got %#v", defaults["AutoCheckUpdatesEnabled"])
	}
}

func TestLoopCFullSubsystemDataFilesBackupAndRestore(t *testing.T) {
	srcDir := t.TempDir()
	dstDir := t.TempDir()

	defBytes, err := json.MarshalIndent(DefaultIslandSettingsMap(), "", "  ")
	if err != nil {
		t.Fatalf("marshal defaults: %v", err)
	}
	if err := os.WriteFile(filepath.Join(srcDir, "settings.json"), defBytes, 0o600); err != nil {
		t.Fatalf("write settings.json: %v", err)
	}

	sampleFiles := map[string]string{
		"todos.json":               `[{"id":"td1","title":"Go Backup Test","done":false}]`,
		"timers.json":              `[{"id":"tm1","title":"Pomodoro","mode":"pomodoro"}]`,
		"workflows.json":           `[{"id":"wf1","name":"Focus Flow"}]`,
		"focus-stats.json":         `{"2026-03-10":{"focusMs":1800000}}`,
		"screen-time.json":         `{"2026-03-10":{"activeMs":5400000}}`,
		"rules.json":               `[{"id":"r1","process":"goland64.exe","limitMinutes":60}]`,
		"usage.json":               `{"goland64.exe":90000}`,
		"extensions-v1.json":       `[{"id":"ext.test","enabled":true,"apiKey":"sk-should-strip-999"}]`,
		"history.json":             `[{"id":"h1","kind":"timer","title":"Finished"}]`,
		"notification_inbox.json":  `[{"id":"ni1","title":"Standup in 5m"}]`,
		"WidgetStudio/drafts.json": `[{"id":"d1","name":"Draft"}]`,
	}
	for name, body := range sampleFiles {
		dst := filepath.Join(srcDir, filepath.FromSlash(name))
		if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
			t.Fatalf("mkdir %s: %v", name, err)
		}
		if err := os.WriteFile(dst, []byte(body), 0o600); err != nil {
			t.Fatalf("write %s: %v", name, err)
		}
	}
	// Non-whitelisted DPAPI secret must never be exported
	if err := os.WriteFile(filepath.Join(srcDir, "mail-account.dpapi"), []byte("RAW_DPAPI_BYTES"), 0o600); err != nil {
		t.Fatalf("write dpapi: %v", err)
	}

	exp, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{})
	if err != nil {
		t.Fatalf("ExportConfigBackup failed: %v", err)
	}
	if exp.DataFileCount != len(AllowedSubsystemDataFiles) {
		t.Fatalf("expected DataFileCount=%d, got %d", len(AllowedSubsystemDataFiles), exp.DataFileCount)
	}
	if strings.Contains(string(exp.JSON), "sk-should-strip-999") {
		t.Fatalf("sensitive apiKey leaked into exported dataFiles")
	}
	if strings.Contains(string(exp.JSON), "RAW_DPAPI_BYTES") {
		t.Fatalf("mail-account.dpapi leaked into exported backup")
	}

	imp, err := ImportConfigBackupBytes(dstDir, exp.JSON, -1)
	if err != nil {
		t.Fatalf("ImportConfigBackupBytes failed: %v", err)
	}
	if imp.DataFilesRestoredCount != len(AllowedSubsystemDataFiles) {
		t.Fatalf("expected DataFilesRestoredCount=%d, got %d", len(AllowedSubsystemDataFiles), imp.DataFilesRestoredCount)
	}
	for _, name := range AllowedSubsystemDataFiles {
		raw, err := os.ReadFile(filepath.Join(dstDir, name))
		if err != nil {
			t.Fatalf("expected restored file %s: %v", name, err)
		}
		if len(raw) == 0 {
			t.Fatalf("restored file %s is empty", name)
		}
	}
	if _, err := os.Stat(filepath.Join(dstDir, "mail-account.dpapi")); !os.IsNotExist(err) {
		t.Fatalf("mail-account.dpapi should not exist in dstDir")
	}
	todosRaw, _ := os.ReadFile(filepath.Join(dstDir, "todos.json"))
	if !strings.Contains(string(todosRaw), "Go Backup Test") {
		t.Fatalf("restored todos.json missing expected content: %s", string(todosRaw))
	}
}

func TestLoopCRejectDisallowedDataFileAndRollbackOnFailure(t *testing.T) {
	// 1. Disallowed file in dataFiles must fail validation
	settings := DefaultIslandSettingsMap()
	evilDF := map[string]any{
		"../escape.json": map[string]any{"x": 1},
	}
	bundle := map[string]any{
		"schemaVersion": 1,
		"appVersion":    MigrationAppVersion,
		"exportedAt":    "2026-03-10T10:00:00Z",
		"settings":      settings,
		"dataFiles":     evilDF,
		"checksum":      ComputeBackupPayloadChecksum(settings, nil, nil, evilDF),
	}
	rawEvil, err := json.Marshal(bundle)
	if err != nil {
		t.Fatalf("marshal evil bundle: %v", err)
	}
	if _, _, err := ValidateBackupBytes(rawEvil); err == nil {
		t.Fatalf("expected ValidateBackupBytes to reject disallowed dataFiles path")
	}

	// 2. Mid-transaction failure rolls back existing subsystem files cleanly
	srcDir := t.TempDir()
	rbDir := t.TempDir()
	defBytes, _ := json.MarshalIndent(settings, "", "  ")
	_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), defBytes, 0o600)
	_ = os.WriteFile(filepath.Join(srcDir, "todos.json"), []byte(`[{"id":"new","title":"New Todo"}]`), 0o600)
	_ = os.WriteFile(filepath.Join(srcDir, "timers.json"), []byte(`[{"id":"new","title":"New Timer"}]`), 0o600)

	exp, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{})
	if err != nil {
		t.Fatalf("export failed: %v", err)
	}

	origTodos := `[{"id":"orig","title":"Original Todo"}]`
	_ = os.WriteFile(filepath.Join(rbDir, "settings.json"), defBytes, 0o600)
	_ = os.WriteFile(filepath.Join(rbDir, "todos.json"), []byte(origTodos), 0o600)

	imp, err := ImportConfigBackupBytes(rbDir, exp.JSON, 1)
	if err == nil {
		t.Fatalf("expected ImportConfigBackupBytes to fail at failAfterFileIndex=1")
	}
	if !imp.TransactionRolledBack {
		t.Fatalf("expected TransactionRolledBack=true on mid-transaction failure")
	}
	gotTodos, err := os.ReadFile(filepath.Join(rbDir, "todos.json"))
	if err != nil {
		t.Fatalf("read rolled back todos.json: %v", err)
	}
	if string(gotTodos) != origTodos {
		t.Fatalf("expected todos.json rolled back to %q, got %q", origTodos, string(gotTodos))
	}
}
