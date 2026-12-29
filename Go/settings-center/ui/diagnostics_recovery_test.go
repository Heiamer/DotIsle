package ui

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/prefs"
)

func TestBuildDiagnosticBundleIncludesLogsAndNativeDiagnostics(t *testing.T) {
	dir := t.TempDir()
	logsDir := filepath.Join(dir, "logs")
	if err := os.MkdirAll(logsDir, 0o700); err != nil {
		t.Fatal(err)
	}
	logPath := filepath.Join(logsDir, "async-panic.log")
	if err := os.WriteFile(logPath, []byte("panic token=bundle-log-secret at C:\\Users\\BundleUser\\DotIsle\n"), 0o600); err != nil {
		t.Fatal(err)
	}

	app := &App{
		Data:      dir,
		onCommand: func(string, any) {},
		onAsyncRequest: func(name string, _ any) (map[string]any, error) {
			if name != "collectLogs" {
				t.Fatalf("unexpected native request %q", name)
			}
			return map[string]any{
				"success": true,
				"diagnostics": map[string]any{
					"version":       "5.6.4",
					"dataDirectory": `C:\Users\BundleUser\AppData\Roaming\DotIsle`,
					"lastError":     `{"password":"native-json-secret"}`,
				},
			}, nil
		},
	}
	app.SyncPrefsDiagnostics()
	bundle := app.BuildDiagnosticBundle()
	if len(bundle.LogSummary) == 0 {
		t.Fatal("production diagnostic bundle must include log tails from data-dir logs")
	}
	joined := strings.Join(bundle.LogSummary, "\n")
	if strings.Contains(joined, "bundle-log-secret") || strings.Contains(joined, "BundleUser") {
		t.Fatalf("log tail leaked secrets or username: %q", joined)
	}
	if bundle.NativeDiagnostics == nil {
		t.Fatal("production diagnostic bundle must include native collectLogs diagnostics")
	}
	raw := strings.ToLower(strings.TrimSpace(bundle.NativeDiagnostics["lastError"].(string)))
	if strings.Contains(raw, "native-json-secret") {
		t.Fatalf("native diagnostics leaked JSON password: %#v", bundle.NativeDiagnostics)
	}
}

func TestBuildDiagnosticBundleOfflineSkipsDeadPipeWithoutHook(t *testing.T) {
	dir := t.TempDir()
	crashDir := filepath.Join(dir, "CrashDumps")
	if err := os.MkdirAll(crashDir, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(crashDir, "sample.dmp"), []byte("MDMP-TEST"), 0o600); err != nil {
		t.Fatal(err)
	}

	app := &App{
		Data:      dir,
		onCommand: func(string, any) {},
	}
	app.SyncPrefsDiagnostics()
	bundle := app.BuildDiagnosticBundle()
	if !bundle.Offline {
		t.Fatal("expected bundle.Offline=true when island is disconnected")
	}
	if bundle.NativeDiagnostics != nil {
		t.Fatalf("expected nil NativeDiagnostics when offline without test hook, got %#v", bundle.NativeDiagnostics)
	}
	if len(bundle.CrashDumps) != 1 {
		t.Fatalf("expected 1 crash dump in offline bundle, got %d", len(bundle.CrashDumps))
	}
}

func TestConfirmOverwriteCorruptPrefsBacksUpThenWrites(t *testing.T) {
	dir := t.TempDir()
	prefsPath, _, _ := prefs.Paths(dir)
	corruptRaw := []byte(`{"schema":3,"dark":true`)
	if err := os.WriteFile(prefsPath, corruptRaw, 0o600); err != nil {
		t.Fatal(err)
	}
	p, _, loadErr := prefs.LoadWithRecovery(prefsPath)
	if loadErr == nil || !prefs.IsCorrupt(prefsPath) {
		t.Fatal("expected corrupt preferences.json to enter read-only guard")
	}
	app := &App{
		Prefs:         p,
		PrefsReadOnly: true,
		PrefsLoadErr:  loadErr,
		Data:          dir,
		onCommand:     func(string, any) {},
	}
	if app.savePrefs() {
		t.Fatal("ordinary save must remain blocked while prefs are corrupt")
	}
	if err := app.confirmOverwriteCorruptPrefs(); err != nil {
		t.Fatalf("confirmOverwriteCorruptPrefs failed: %v", err)
	}
	if app.PrefsReadOnly || prefs.IsCorrupt(prefsPath) {
		t.Fatal("confirmed overwrite must clear the corrupt read-only guard")
	}
	matches, err := filepath.Glob(prefsPath + ".corrupt.*.bak")
	if err != nil {
		t.Fatal(err)
	}
	if len(matches) == 0 {
		t.Fatal("confirmed overwrite must leave a .corrupt.<ts>.bak backup")
	}
	backed, err := os.ReadFile(matches[0])
	if err != nil {
		t.Fatal(err)
	}
	if string(backed) != string(corruptRaw) {
		t.Fatalf("backup must preserve original corrupt bytes, got %q", backed)
	}
	loaded, err := prefs.Load(prefsPath)
	if err != nil {
		t.Fatalf("overwritten preferences.json must load: %v", err)
	}
	if loaded.Schema != 3 {
		t.Fatalf("expected schema 3 after confirmed overwrite, got %d", loaded.Schema)
	}
}
