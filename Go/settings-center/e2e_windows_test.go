//go:build windows

package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
	"sync"
	"testing"
	"time"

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
