package ui

import (
	"encoding/json"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"dotisle/settings/diagnostics"
	"dotisle/settings/localapi"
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
	app.ApplyPacket(map[string]any{}, true, "")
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

func TestBuildDiagnosticBundleSkipsNativeCollectLogsWhenOfflineOrCircuitOpen(t *testing.T) {
	cases := []struct {
		name            string
		setup           func(app *App)
		wantOffline     bool
		wantCircuitOpen bool
	}{
		{
			name:        "initial_never_connected",
			setup:       func(app *App) {},
			wantOffline: true,
		},
		{
			name: "disconnected_after_online",
			setup: func(app *App) {
				app.ApplyPacket(map[string]any{}, true, "")
				app.ApplyPacket(nil, false, "pipe disconnected")
			},
			wantOffline: true,
		},
		{
			name: "connected_but_circuit_open",
			setup: func(app *App) {
				app.ApplyPacket(map[string]any{}, true, "")
				app.ApplyCrashRecoveryState(true, `C:\Users\Test\crash.zip`, "crash circuit opened")
			},
			wantOffline:     false,
			wantCircuitOpen: true,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			dir := t.TempDir()
			var collectCalls atomic.Int32
			app := &App{
				Data:      dir,
				onCommand: func(string, any) {},
				onAsyncRequest: func(name string, _ any) (map[string]any, error) {
					collectCalls.Add(1)
					t.Errorf("collectLogs must not be called when offline or circuit open (got %q)", name)
					return nil, os.ErrDeadlineExceeded
				},
			}
			tc.setup(app)

			start := time.Now()
			bundle := app.BuildDiagnosticBundle()
			elapsed := time.Since(start)
			if collectCalls.Load() != 0 {
				t.Fatalf("expected 0 collectLogs calls, got %d", collectCalls.Load())
			}
			if elapsed > 200*time.Millisecond {
				t.Fatalf("offline/circuit-open BuildDiagnosticBundle took %v, expected immediate return", elapsed)
			}
			if bundle.Offline != tc.wantOffline {
				t.Fatalf("bundle.Offline=%v, want %v", bundle.Offline, tc.wantOffline)
			}
			if tc.wantCircuitOpen {
				cr, _ := bundle.NativeDiagnostics["crashRecovery"].(map[string]any)
				if cr == nil || cr["circuitOpen"] != true {
					t.Fatalf("expected crashRecovery.circuitOpen=true, got %#v", bundle.NativeDiagnostics)
				}
			}
			exportPath, err := app.ExportOfflineDiagnostics("zip")
			if err != nil {
				t.Fatalf("ExportOfflineDiagnostics failed: %v", err)
			}
			if collectCalls.Load() != 0 {
				t.Fatalf("ExportOfflineDiagnostics unexpectedly called collectLogs (%d)", collectCalls.Load())
			}
			if _, err := os.Stat(exportPath); err != nil {
				t.Fatalf("exported diagnostic bundle missing: %v", err)
			}
		})
	}
}

func TestLocalAPIConcurrentOfflineDiagnosticsWithRealAppProvider(t *testing.T) {
	dir := t.TempDir()
	var collectCalls atomic.Int32
	app := &App{
		Data:      dir,
		onCommand: func(string, any) {},
		onAsyncRequest: func(name string, _ any) (map[string]any, error) {
			collectCalls.Add(1)
			return nil, os.ErrDeadlineExceeded
		},
	}
	app.ApplyCrashRecoveryState(true, "", "circuit breaker active")

	srv, err := localapi.Start(dir, func(string, any) (map[string]any, error) {
		return nil, os.ErrDeadlineExceeded
	})
	if err != nil {
		t.Fatalf("localapi.Start: %v", err)
	}
	defer srv.Close()
	srv.SetDiagnosticsProvider(app.BuildDiagnosticBundle)

	rawEndpoint, err := os.ReadFile(filepath.Join(dir, "api-endpoint.json"))
	if err != nil {
		t.Fatalf("read api-endpoint.json: %v", err)
	}
	var endpoint struct {
		BaseURL string `json:"baseUrl"`
		Token   string `json:"token"`
	}
	if err := json.Unmarshal(rawEndpoint, &endpoint); err != nil {
		t.Fatalf("unmarshal api-endpoint.json: %v", err)
	}
	baseURL := strings.TrimRight(strings.TrimSpace(endpoint.BaseURL), "/")
	if baseURL == "" || strings.TrimSpace(endpoint.Token) == "" {
		t.Fatalf("api-endpoint.json missing baseUrl or token: %s", string(rawEndpoint))
	}
	parsedURL, err := url.Parse(baseURL)
	if err != nil || parsedURL.Scheme != "http" || parsedURL.Host == "" {
		t.Fatalf("invalid baseUrl in api-endpoint.json: %q (err=%v)", baseURL, err)
	}

	endpoints := []struct {
		method string
		path   string
	}{
		{http.MethodGet, "/api/v1/diagnostics"},
		{http.MethodGet, "/api/v1/diagnostics/export?format=json"},
		{http.MethodPost, "/api/v1/diagnostics/export?format=zip"},
	}

	client := &http.Client{Timeout: 2 * time.Second}
	var wg sync.WaitGroup
	start := time.Now()
	for i := 0; i < 6; i++ {
		ep := endpoints[i%len(endpoints)]
		wg.Add(1)
		go func(method, path string) {
			defer wg.Done()
			req, err := http.NewRequest(method, baseURL+path, nil)
			if err != nil {
				t.Errorf("new request %s %s: %v", method, path, err)
				return
			}
			req.Header.Set("Authorization", "Bearer "+endpoint.Token)
			resp, err := client.Do(req)
			if err != nil {
				t.Errorf("%s %s failed: %v", method, path, err)
				return
			}
			resp.Body.Close()
			if resp.StatusCode != http.StatusOK {
				t.Errorf("%s %s status=%d, want 200", method, path, resp.StatusCode)
			}
		}(ep.method, ep.path)
	}
	wg.Wait()
	if collectCalls.Load() != 0 {
		t.Fatalf("concurrent offline diagnostics unexpectedly dialed collectLogs %d times", collectCalls.Load())
	}
	if time.Since(start) > 2*time.Second {
		t.Fatalf("concurrent offline diagnostics stalled for %v", time.Since(start))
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

func TestEnsureDiagnosticsConcurrentDataRace(t *testing.T) {
	dir := t.TempDir()
	app := &App{
		Data:      dir,
		onCommand: func(string, any) {},
	}

	const workers = 8
	const iters = 30
	var wg sync.WaitGroup
	wg.Add(workers)
	for w := 0; w < workers; w++ {
		go func(id int) {
			defer wg.Done()
			for i := 0; i < iters; i++ {
				switch (id + i) % 4 {
				case 0:
					app.RecordRuntimeError(diagnostics.CategoryIPC, "TEST_ERR", "msg", "ctx")
				case 1:
					_ = app.ConnErrorStatus()
				case 2:
					_ = app.BuildDiagnosticBundle()
				case 3:
					app.ApplyCrashRecoveryState(false, "", "notice")
				}
			}
		}(w)
	}
	wg.Wait()

	// All concurrent writes must land in the single initialized ErrorRing instance.
	bundle := app.BuildDiagnosticBundle()
	if len(bundle.ErrorRing.Entries) == 0 {
		t.Fatal("expected recorded runtime errors in ErrorRing")
	}

	// Pre-injected instances must be preserved without overwriting.
	preTracker := diagnostics.NewConnStatusTracker()
	preTracker.RecordConnected(time.Now())
	appPartial := &App{
		Data:        dir,
		ConnTracker: preTracker,
	}
	snap := appPartial.ConnErrorStatus()
	if !snap.Connected {
		t.Fatal("pre-injected ConnTracker must be preserved by ensureDiagnostics")
	}
	if appPartial.ErrorRing == nil {
		t.Fatal("missing ErrorRing must be lazily initialized alongside pre-injected ConnTracker")
	}
}
