//go:build windows

package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"dotisle/settings/lyrics"
	"dotisle/settings/prefs"
	"dotisle/settings/ui"
	"golang.org/x/sys/windows"
)

// TestWindowsCenterEndToEndIPCAndPageWake exercises the restored MyGo control
// center end-to-end on Windows:
//  1. Real Windows Named Pipe (LyricIsland.Native.Settings.v1 wire protocol via
//     LYRICISLAND_TEST_PIPE) across all Phase 1 commands.
//  2. Real Windows single-instance wake events + center.page --page= routing.
//  3. Headless --lyrics-worker JSON-RPC over real OS pipes.
func TestWindowsCenterEndToEndIPCAndPageWake(t *testing.T) {
	t.Run("RealNamedPipeIPC", func(t *testing.T) {
		pipeShort := fmt.Sprintf("DotIsle.E2E.Settings.%d.%d", os.Getpid(), time.Now().UnixNano())
		pipeFull := `\\.\pipe\` + pipeShort
		t.Setenv("LYRICISLAND_TEST_PIPE", pipeShort)

		pName, err := windows.UTF16PtrFromString(pipeFull)
		if err != nil {
			t.Fatalf("UTF16PtrFromString: %v", err)
		}
		hPipe, err := windows.CreateNamedPipe(
			pName,
			windows.PIPE_ACCESS_DUPLEX,
			windows.PIPE_TYPE_BYTE|windows.PIPE_READMODE_BYTE|windows.PIPE_WAIT,
			1,
			65536,
			65536,
			0,
			nil,
		)
		if err != nil {
			t.Fatalf("CreateNamedPipe(%s): %v", pipeFull, err)
		}

		cases := []struct {
			cmd   string
			value any
		}{
			{"state", nil},
			{"aiSessionConfigure", prefs.DefaultAiSessionMonitor().ToMap()},
			{"aiSessionApprovalDecision", map[string]any{"sessionId": "s1", "approvalId": "a1", "decision": "approve"}},
			{"aiSessionFocusWindow", map[string]any{"sessionId": "s1"}},
			{"imAggregatorConfigure", prefs.DefaultImAggregator().ToMap()},
			{"setCalendarConfig", prefs.DefaultCalendarSync().ToConfigMap()},
			{"addCalendarSource", map[string]any{"name": "Work", "type": "IcsUrl", "url": "https://example.com/cal.ics"}},
			{"setMultiMonitorConfig", prefs.DefaultMultiMonitor().ToMap()},
			{"setMonitorPolicy", prefs.DefaultMonitorPolicy("DISPLAY1").ToMap()},
			{"setPluginEnabled", map[string]any{"pluginId": "demo", "enabled": true}},
			{"reloadPlugins", nil},
			{"setShelfConfig", prefs.DefaultFileShelf().ToMap()},
			{"reloadSettings", nil},
		}

		var mu sync.Mutex
		var received []string
		serverDone := make(chan struct{})

		go func() {
			defer close(serverDone)
			defer func() {
				_ = windows.FlushFileBuffers(hPipe)
				_ = windows.DisconnectNamedPipe(hPipe)
				_ = windows.CloseHandle(hPipe)
			}()
			if err := windows.ConnectNamedPipe(hPipe, nil); err != nil && err != windows.ERROR_PIPE_CONNECTED {
				return
			}
			var pending []byte
			buf := make([]byte, 16384)
			for len(received) < len(cases) {
				var n uint32
				if err := windows.ReadFile(hPipe, buf, &n, nil); err != nil || n == 0 {
					return
				}
				pending = append(pending, buf[:n]...)
				for {
					nl := -1
					for i, b := range pending {
						if b == '\n' {
							nl = i
							break
						}
					}
					if nl < 0 {
						break
					}
					line := pending[:nl]
					pending = pending[nl+1:]
					var req map[string]any
					if err := json.Unmarshal(line, &req); err != nil {
						return
					}
					cmd, _ := req["command"].(string)
					mu.Lock()
					received = append(received, cmd)
					rev := len(received)
					mu.Unlock()

					resp := map[string]any{
						"success":       true,
						"version":       "5.6.3",
						"processId":     os.Getpid(),
						"stateRevision": rev,
						"settings": map[string]any{
							"SettingsTheme": "Dark",
						},
					}
					out, _ := json.Marshal(resp)
					out = append(out, '\n')
					var written uint32
					if err := windows.WriteFile(hPipe, out, &written, nil); err != nil {
						return
					}
					_ = windows.FlushFileBuffers(hPipe)
				}
			}
		}()

		for _, tc := range cases {
			reply, err := island.Request(tc.cmd, tc.value)
			if err != nil {
				t.Fatalf("island.Request(%q) failed: %v", tc.cmd, err)
			}
			if ok, _ := reply["success"].(bool); !ok {
				t.Fatalf("island.Request(%q) returned non-success: %#v", tc.cmd, reply)
			}
		}

		select {
		case <-serverDone:
		case <-time.After(2 * time.Second):
			t.Fatal("timed out waiting for named pipe server to finish")
		}
		mu.Lock()
		gotCount := len(received)
		mu.Unlock()
		if gotCount != len(cases) {
			t.Fatalf("named pipe server handled %d commands, want %d", gotCount, len(cases))
		}
	})

	t.Run("SingleInstanceWakeAndPageRouting", func(t *testing.T) {
		dataDir := t.TempDir()
		app := &ui.App{
			Prefs:       prefs.Default(),
			Data:        dataDir,
			Page:        ui.PageOverview60,
			SettingsTab: ui.TabRoot,
			State: map[string]any{
				"aiQuota": map[string]any{
					"settings": map[string]any{"enabled": true},
				},
			},
		}

		woken := make(chan string, 4)
		watchCenterShow(dataDir, func() {
			route := consumePendingPage(dataDir)
			if route != "" {
				app.NavigateRoute(route)
			}
			woken <- route
		})

		routes := []struct {
			flag   string
			wantPg int
		}{
			{"calendar-sync", ui.PageSettings},
			{"config-backup", ui.PageSettings},
			{"ai-session", ui.PageQuota60},
			{"multi-monitor", ui.PageIsland60},
			{"im", ui.PageSettings},
		}
		for _, tc := range routes {
			writePendingPage(dataDir, tc.flag)
			signalCenterShow(dataDir)
			select {
			case gotRoute := <-woken:
				if gotRoute != tc.flag {
					t.Fatalf("woken route = %q, want %q", gotRoute, tc.flag)
				}
				if app.Page != tc.wantPg {
					t.Fatalf("NavigateRoute(%q) -> Page=%d, want %d", tc.flag, app.Page, tc.wantPg)
				}
			case <-time.After(3 * time.Second):
				t.Fatalf("timed out waiting for center show wake on route %q", tc.flag)
			}
		}
	})

	t.Run("HeadlessLyricsWorkerOSPipe", func(t *testing.T) {
		inR, inW, err := os.Pipe()
		if err != nil {
			t.Fatal(err)
		}
		outR, outW, err := os.Pipe()
		if err != nil {
			_ = inR.Close()
			_ = inW.Close()
			t.Fatal(err)
		}
		done := make(chan error, 1)
		go func() {
			done <- lyrics.Serve(inR, outW)
			_ = outW.Close()
		}()
		sc := bufio.NewScanner(outR)
		writeAndRead := func(line string) {
			t.Helper()
			if _, err := inW.WriteString(line + "\n"); err != nil {
				t.Fatalf("write worker request: %v", err)
			}
			if !sc.Scan() {
				t.Fatalf("unexpected EOF from lyrics worker (err=%v)", sc.Err())
			}
			var m map[string]any
			if err := json.Unmarshal(sc.Bytes(), &m); err != nil {
				t.Fatalf("invalid worker JSON %q: %v", sc.Text(), err)
			}
			if errStr, _ := m["Error"].(string); errStr != "" {
				t.Fatalf("unexpected worker error: %v", m)
			}
		}
		writeAndRead(`{"ID":1,"Version":1,"Op":"ping","TimeoutMS":2000}`)
		writeAndRead(`{"ID":2,"Version":1,"Op":"taskbar-plan","Title":"Afterglow","Artist":"DotIsle","TimeoutMS":2000}`)
		_ = inW.Close()
		if err := <-done; err != nil {
			t.Fatalf("lyrics.Serve error: %v", err)
		}
		_ = outR.Close()
		_ = inR.Close()
	})
}

func resolveCenterExeForE2E(t *testing.T) string {
	t.Helper()
	if runnerTemp := strings.TrimSpace(os.Getenv("RUNNER_TEMP")); runnerTemp != "" {
		ciExe := filepath.Join(runnerTemp, "center-out", "LyricIsland.Center.exe")
		if info, err := os.Stat(ciExe); err == nil && !info.IsDir() {
			return ciExe
		}
	}
	out := filepath.Join(t.TempDir(), "LyricIsland.Center.exe")
	cmd := exec.Command("go", "build", "-o", out, ".")
	if raw, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("build LyricIsland.Center.exe for process E2E: %v\n%s", err, string(raw))
	}
	return out
}

func seedAcceptedConsentForE2E(t *testing.T, dataDir string) {
	t.Helper()
	if err := os.MkdirAll(dataDir, 0o700); err != nil {
		t.Fatalf("mkdir dataDir: %v", err)
	}
	consentDoc := map[string]any{
		"appVersion":     "5.6.3",
		"revision":       "2026-11-17.1",
		"sha256":         "e2e",
		"accepted":       true,
		"acceptedAtUnix": time.Now().Unix(),
	}
	raw, _ := json.MarshalIndent(consentDoc, "", "  ")
	if err := os.WriteFile(filepath.Join(dataDir, "consent.json"), raw, 0o600); err != nil {
		t.Fatalf("write consent.json: %v", err)
	}
}

type mockIslandPipeServer struct {
	pipeShort string
	pipeFull  string
	dataDir   string

	mu       sync.Mutex
	settings map[string]any
	commands []string
	rev      int
	exiting  bool
	stopped  bool
	done     chan struct{}
}

func startMockIslandPipeServer(t *testing.T, pipeShort, dataDir string, initialSettings map[string]any) *mockIslandPipeServer {
	t.Helper()
	settingsCopy := map[string]any{}
	for k, v := range initialSettings {
		settingsCopy[k] = v
	}
	srv := &mockIslandPipeServer{
		pipeShort: pipeShort,
		pipeFull:  `\\.\pipe\` + pipeShort,
		dataDir:   dataDir,
		settings:  settingsCopy,
		rev:       1,
		done:      make(chan struct{}),
	}
	ready := make(chan error, 1)
	go srv.serveLoop(ready)
	if err := <-ready; err != nil {
		t.Fatalf("start mock island pipe server: %v", err)
	}
	t.Cleanup(srv.stop)
	return srv
}

func (s *mockIslandPipeServer) serveLoop(ready chan<- error) {
	defer close(s.done)
	first := true
	for {
		s.mu.Lock()
		stopped := s.stopped
		s.mu.Unlock()
		if stopped {
			return
		}
		pName, err := windows.UTF16PtrFromString(s.pipeFull)
		if err != nil {
			if first {
				ready <- err
			}
			return
		}
		hPipe, err := windows.CreateNamedPipe(
			pName,
			windows.PIPE_ACCESS_DUPLEX,
			windows.PIPE_TYPE_BYTE|windows.PIPE_READMODE_BYTE|windows.PIPE_WAIT,
			windows.PIPE_UNLIMITED_INSTANCES,
			65536,
			65536,
			0,
			nil,
		)
		if err != nil {
			if first {
				ready <- err
			}
			return
		}
		if first {
			ready <- nil
			first = false
		}
		if err := windows.ConnectNamedPipe(hPipe, nil); err != nil && err != windows.ERROR_PIPE_CONNECTED {
			_ = windows.CloseHandle(hPipe)
			continue
		}
		s.handleConn(hPipe)
	}
}

func (s *mockIslandPipeServer) handleConn(hPipe windows.Handle) {
	defer func() {
		_ = windows.FlushFileBuffers(hPipe)
		_ = windows.DisconnectNamedPipe(hPipe)
		_ = windows.CloseHandle(hPipe)
	}()
	var pending []byte
	buf := make([]byte, 16384)
	for {
		var n uint32
		if err := windows.ReadFile(hPipe, buf, &n, nil); err != nil || n == 0 {
			return
		}
		pending = append(pending, buf[:n]...)
		for {
			nl := bytes.IndexByte(pending, '\n')
			if nl < 0 {
				break
			}
			line := pending[:nl]
			pending = pending[nl+1:]
			var req map[string]any
			if err := json.Unmarshal(line, &req); err != nil {
				return
			}
			cmd, _ := req["command"].(string)
			s.mu.Lock()
			s.commands = append(s.commands, cmd)
			if cmd == "settings" {
				if patch, ok := req["value"].(map[string]any); ok {
					for k, v := range patch {
						s.settings[k] = v
					}
					s.rev++
				}
			}
			pid := os.Getpid()
			if s.exiting {
				pid++
			}
			rev := s.rev
			snapSettings := map[string]any{}
			for k, v := range s.settings {
				snapSettings[k] = v
			}
			s.mu.Unlock()

			resp := map[string]any{
				"success":        true,
				"version":        "5.6.3",
				"processId":      pid,
				"dataDirectory":  s.dataDir,
				"stateRevision":  rev,
				"desktopWidgets": []any{},
				"settings":       snapSettings,
			}
			out, _ := json.Marshal(resp)
			out = append(out, '\n')
			var written uint32
			if err := windows.WriteFile(hPipe, out, &written, nil); err != nil {
				return
			}
			_ = windows.FlushFileBuffers(hPipe)
		}
	}
}

func (s *mockIslandPipeServer) requestExit() {
	s.mu.Lock()
	s.exiting = true
	s.rev++
	s.mu.Unlock()
	wakeName := `Local\DotIsle.SettingsWake.` + s.pipeShort
	if p, err := windows.UTF16PtrFromString(wakeName); err == nil {
		if h, err := windows.OpenEvent(windows.EVENT_MODIFY_STATE, false, p); err == nil {
			_ = windows.SetEvent(h)
			_ = windows.CloseHandle(h)
		}
	}
}

func (s *mockIslandPipeServer) stop() {
	s.mu.Lock()
	if s.stopped {
		s.mu.Unlock()
		return
	}
	s.stopped = true
	s.mu.Unlock()
	// Unblock any pending ConnectNamedPipe by dialing once.
	if p, err := windows.UTF16PtrFromString(s.pipeFull); err == nil {
		if h, err := windows.CreateFile(p, windows.GENERIC_READ|windows.GENERIC_WRITE, 0, nil, windows.OPEN_EXISTING, 0, 0); err == nil {
			_ = windows.CloseHandle(h)
		}
	}
	select {
	case <-s.done:
	case <-time.After(2 * time.Second):
	}
}

func (s *mockIslandPipeServer) hasCommand(want string) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, c := range s.commands {
		if c == want {
			return true
		}
	}
	return false
}

// TestWindowsCenterThreeStateProcessE2E launches the real LyricIsland.Center.exe
// binary under all three startup configuration states (fresh zero-config,
// legacy m3eLight/m3eDark migration, and corrupted JSON injection) and verifies
// config read/migration/fallback, Locales availability, loopback API + Named
// Pipe IPC round-trip, and clean exit with code 0.
func TestWindowsCenterThreeStateProcessE2E(t *testing.T) {
	centerExe := resolveCenterExeForE2E(t)
	repoRoot, err := filepath.Abs(filepath.Join("..", ".."))
	if err != nil {
		t.Fatalf("resolve repo root: %v", err)
	}
	localesDir := i18n.LocalesDir(repoRoot)
	if localesDir == "" {
		t.Fatalf("Assets/Locales not found under repo root %s", repoRoot)
	}
	for _, name := range []string{"zh-CN.json", "en-US.json"} {
		if _, err := os.Stat(filepath.Join(localesDir, name)); err != nil {
			t.Fatalf("missing locale catalog %s: %v", name, err)
		}
	}

	runProcessScenario := func(t *testing.T, dataDir string, initialPipeSettings map[string]any) {
		t.Helper()
		seedAcceptedConsentForE2E(t, dataDir)
		pipeShort := fmt.Sprintf("DotIsle.ThreeState.%d.%d", os.Getpid(), time.Now().UnixNano())
		srv := startMockIslandPipeServer(t, pipeShort, dataDir, initialPipeSettings)

		cmd := exec.Command(centerExe, "--warm", "--data-dir", dataDir)
		cmd.Dir = repoRoot
		var stderrBuf bytes.Buffer
		cmd.Stderr = &stderrBuf
		cmd.Env = append(os.Environ(), "LYRICISLAND_TEST_PIPE="+pipeShort)
		if err := cmd.Start(); err != nil {
			t.Fatalf("start %s: %v", centerExe, err)
		}
		procDone := make(chan error, 1)
		go func() {
			procDone <- cmd.Wait()
		}()
		t.Cleanup(func() {
			if cmd.Process != nil {
				_ = cmd.Process.Kill()
			}
		})

		// Wait for LyricIsland.Center.exe to connect over Named Pipe and publish api-endpoint.json.
		endpointPath := filepath.Join(dataDir, "api-endpoint.json")
		var ep struct {
			BaseURL string `json:"baseUrl"`
			Token   string `json:"token"`
		}
		deadline := time.Now().Add(15 * time.Second)
		for {
			select {
			case waitErr := <-procDone:
				t.Fatalf("LyricIsland.Center.exe exited early (%v), stderr=%q", waitErr, stderrBuf.String())
			default:
			}
			if raw, err := os.ReadFile(endpointPath); err == nil {
				if json.Unmarshal(raw, &ep) == nil && ep.BaseURL != "" && ep.Token != "" {
					break
				}
			}
			if time.Now().After(deadline) {
				t.Fatalf("timed out waiting for %s (stderr=%q)", endpointPath, stderrBuf.String())
			}
			time.Sleep(100 * time.Millisecond)
		}

		client := &http.Client{Timeout: 5 * time.Second}
		// 1. Verify GET /api/v1/state round-trips through LyricIsland.Center.exe -> Named Pipe.
		reqState, _ := http.NewRequest(http.MethodGet, ep.BaseURL+"/api/v1/state", nil)
		reqState.Header.Set("Authorization", "Bearer "+ep.Token)
		respState, err := client.Do(reqState)
		if err != nil {
			t.Fatalf("GET /api/v1/state failed: %v", err)
		}
		bodyState, _ := io.ReadAll(respState.Body)
		_ = respState.Body.Close()
		if respState.StatusCode != http.StatusOK {
			t.Fatalf("GET /api/v1/state status=%d body=%s", respState.StatusCode, string(bodyState))
		}

		// 2. Verify POST /api/v1/commands/settings forwards settings IPC over Named Pipe.
		reqSet, _ := http.NewRequest(http.MethodPost, ep.BaseURL+"/api/v1/commands/settings", strings.NewReader(`{"SettingsTheme":"Dark"}`))
		reqSet.Header.Set("Authorization", "Bearer "+ep.Token)
		reqSet.Header.Set("Content-Type", "application/json")
		respSet, err := client.Do(reqSet)
		if err != nil {
			t.Fatalf("POST /api/v1/commands/settings failed: %v", err)
		}
		bodySet, _ := io.ReadAll(respSet.Body)
		_ = respSet.Body.Close()
		if respSet.StatusCode != http.StatusOK {
			t.Fatalf("POST /api/v1/commands/settings status=%d body=%s", respSet.StatusCode, string(bodySet))
		}

		if !srv.hasCommand("state") || !srv.hasCommand("settings") {
			t.Fatalf("expected mock Named Pipe server to receive state and settings commands")
		}

		// 3. Signal owner exit over Named Pipe and verify clean shutdown (exit code 0).
		srv.requestExit()
		select {
		case waitErr := <-procDone:
			if waitErr != nil {
				t.Fatalf("LyricIsland.Center.exe exited with error: %v (stderr=%q)", waitErr, stderrBuf.String())
			}
		case <-time.After(10 * time.Second):
			_ = cmd.Process.Kill()
			t.Fatalf("timed out waiting for LyricIsland.Center.exe graceful exit (stderr=%q)", stderrBuf.String())
		}
	}

	t.Run("FreshZeroConfig", func(t *testing.T) {
		dataDir := t.TempDir()
		if _, err := os.Stat(filepath.Join(dataDir, "settings.json")); !os.IsNotExist(err) {
			t.Fatalf("expected settings.json to be absent in fresh state")
		}
		runProcessScenario(t, dataDir, prefs.DefaultIslandSettingsMap())
	})

	t.Run("LegacyConfigMigration", func(t *testing.T) {
		dataDir := t.TempDir()
		prefsPath, _, _ := prefs.Paths(dataDir)
		legacyPrefs := map[string]any{
			"schema":             3,
			"controlCenterTheme": "Nocturne",
			"language":           "zh-CN",
		}
		rawPrefs, _ := json.MarshalIndent(legacyPrefs, "", "  ")
		if err := os.WriteFile(prefsPath, rawPrefs, 0o600); err != nil {
			t.Fatal(err)
		}
		legacySettings := map[string]any{
			"SettingsTheme":           "Light",
			"StartupSignatureEnabled": false,
			"DesktopWidgetMaterial":   "m3eLight",
			"DesktopWidgets": []any{
				map[string]any{"id": "clock-legacy", "material": "m3eDark"},
			},
			"LegacyReservedField": "preserve-me",
		}
		rawSettings, _ := json.MarshalIndent(legacySettings, "", "  ")
		settingsPath := filepath.Join(dataDir, "settings.json")
		if err := os.WriteFile(settingsPath, rawSettings, 0o600); err != nil {
			t.Fatal(err)
		}

		runProcessScenario(t, dataDir, legacySettings)

		// Verify real LyricIsland.Center.exe migrated m3eLight/m3eDark losslessly on disk.
		migratedBytes, err := os.ReadFile(settingsPath)
		if err != nil {
			t.Fatalf("read migrated settings.json: %v", err)
		}
		var migrated map[string]any
		if err := json.Unmarshal(migratedBytes, &migrated); err != nil {
			t.Fatalf("unmarshal migrated settings.json: %v", err)
		}
		if migrated["DesktopWidgetMaterial"] != "couiLight" {
			t.Fatalf("DesktopWidgetMaterial = %v, want couiLight", migrated["DesktopWidgetMaterial"])
		}
		if migrated["StartupSignatureEnabled"] != false {
			t.Fatalf("StartupSignatureEnabled = %v, want false", migrated["StartupSignatureEnabled"])
		}
		if migrated["LegacyReservedField"] != "preserve-me" {
			t.Fatalf("LegacyReservedField = %v, want preserve-me", migrated["LegacyReservedField"])
		}
		widgets, _ := migrated["DesktopWidgets"].([]any)
		if len(widgets) != 1 {
			t.Fatalf("DesktopWidgets len = %d, want 1", len(widgets))
		}
		if w0, _ := widgets[0].(map[string]any); w0["material"] != "couiDark" {
			t.Fatalf("DesktopWidgets[0].material = %v, want couiDark", w0["material"])
		}
	})

	t.Run("CorruptedConfigFallback", func(t *testing.T) {
		dataDir := t.TempDir()
		corrupt := []byte("{corrupted json injected for E2E!!!")
		settingsPath := filepath.Join(dataDir, "settings.json")
		prefsPath, _, _ := prefs.Paths(dataDir)
		if err := os.WriteFile(settingsPath, corrupt, 0o600); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(prefsPath, corrupt, 0o600); err != nil {
			t.Fatal(err)
		}

		runProcessScenario(t, dataDir, prefs.DefaultIslandSettingsMap())

		// Corrupted settings.json is preserved untouched (no crash, safe default fallback)
		// and explicit factory reset recovers a valid settings.json cleanly.
		kept, err := os.ReadFile(settingsPath)
		if err != nil || string(kept) != string(corrupt) {
			t.Fatalf("expected corrupted settings.json to remain intact before reset, got %q (err=%v)", string(kept), err)
		}
		resetRes := prefs.ResetToFactoryDefaults(dataDir)
		if !resetRes.Success {
			t.Fatalf("ResetToFactoryDefaults after corruption failed: %+v", resetRes)
		}
		recovered, err := os.ReadFile(settingsPath)
		if err != nil || !json.Valid(recovered) {
			t.Fatalf("expected valid JSON after factory reset, err=%v", err)
		}
	})
}
