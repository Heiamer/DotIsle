//go:build windows

package island

import (
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/i18n"
	"golang.org/x/sys/windows"
)

// Regression: the alive check used to treat WAIT_OBJECT_0 (process exited) as
// alive, so the pump worker quit after its first snapshot and the UI froze.
func TestProcessAliveSelfAndDeadChild(t *testing.T) {
	if !processAlive(uint32(os.Getpid())) {
		t.Fatal("current process must be reported alive")
	}
	cmd := exec.Command("cmd", "/c", "exit 0")
	if err := cmd.Run(); err != nil {
		t.Fatal(err)
	}
	if processAlive(uint32(cmd.ProcessState.Pid())) {
		t.Fatal("exited child must be reported dead")
	}
}

func testPipeName(t *testing.T) string {
	t.Helper()
	name := fmt.Sprintf("LyricIsland.Native.Settings.test.islandgo-%d-%d", os.Getpid(), time.Now().UnixNano())
	t.Setenv("LYRICISLAND_TEST_PIPE", name)
	return `\\.\pipe\` + name
}

func createTestPipe(t *testing.T, name string) windows.Handle {
	t.Helper()
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		t.Fatal(err)
	}
	h, err := windows.CreateNamedPipe(p, windows.PIPE_ACCESS_DUPLEX,
		windows.PIPE_TYPE_BYTE|windows.PIPE_READMODE_BYTE|windows.PIPE_WAIT, 1, 4096, 4096, 0, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { windows.CloseHandle(h) })
	return h
}

// Regression: a non-overlapped pipe handle ignores SetReadDeadline on Windows, so a
// server that accepts but never replies used to block the pump forever.
func TestSilentPipeServerReadTimesOut(t *testing.T) {
	name := testPipeName(t)
	h := createTestPipe(t, name)
	go func() {
		_ = windows.ConnectNamedPipe(h, nil)
		time.Sleep(2 * time.Second)
	}()
	old := pipeReadTimeout
	pipeReadTimeout = 300 * time.Millisecond
	defer func() { pipeReadTimeout = old }()
	start := time.Now()
	_, delivered, err := tryPipe("state", nil)
	if err == nil {
		t.Fatal("expected a timeout error from the silent server")
	}
	if !delivered {
		t.Fatal("the request line should have been delivered")
	}
	if time.Since(start) > 3*time.Second {
		t.Fatal("read blocked past the deadline")
	}
}

func TestEchoPipeRoundTripOverlapped(t *testing.T) {
	name := testPipeName(t)
	h := createTestPipe(t, name)
	go func() {
		if err := windows.ConnectNamedPipe(h, nil); err != nil && err != windows.ERROR_PIPE_CONNECTED {
			return
		}
		buf := make([]byte, 4096)
		var n uint32
		if windows.ReadFile(h, buf, &n, nil) != nil {
			return
		}
		resp := []byte("{\"success\":true,\"echo\":1}\n")
		var written uint32
		if windows.WriteFile(h, resp, &written, nil) != nil {
			return
		}
		_ = windows.FlushFileBuffers(h)
		_ = windows.DisconnectNamedPipe(h)
	}()
	out, delivered, err := tryPipe("state", nil)
	if err != nil || !delivered {
		t.Fatalf("round trip failed: delivered=%v err=%v", delivered, err)
	}
	if out["success"] != true {
		t.Fatalf("unexpected reply: %v", out)
	}
}

// The same deadline must cover writes: a connected server which stops reading
// can otherwise block before the client ever reaches its bounded reply read.
func TestSilentPipeServerWriteTimesOut(t *testing.T) {
	name := testPipeName(t)
	h := createTestPipe(t, name)
	go func() {
		_ = windows.ConnectNamedPipe(h, nil)
		time.Sleep(2 * time.Second)
	}()
	old := pipeReadTimeout
	pipeReadTimeout = 300 * time.Millisecond
	defer func() { pipeReadTimeout = old }()
	start := time.Now()
	_, _, err := tryPipe("update", map[string]any{"payload": strings.Repeat("x", 8<<20)})
	if !os.IsTimeout(err) {
		t.Fatalf("expected a write timeout, got %v", err)
	}
	if time.Since(start) > 3*time.Second {
		t.Fatal("write blocked past its deadline")
	}
}

// Portable runtimes share the default pipe; a center must only follow the island
// that owns its data directory or every leftover center opens a window.
func TestSameDataDirNormalizesPortablePaths(t *testing.T) {
	for _, pair := range [][2]string{
		{`C:\Users\A\DotIsle\Data\`, `c:/users/a/dotisle/data`},
		{`D:\Apps\DotIsle\Data`, `D:\Apps\DotIsle\Data\`},
	} {
		if !SameDataDir(pair[0], pair[1]) {
			t.Fatalf("same directory rejected: %q vs %q", pair[0], pair[1])
		}
	}
	for _, pair := range [][2]string{
		{`C:\Users\A\DotIsle\Data`, `C:\Users\A\DotIsle\Data2`},
		{`C:\Users\A\Data`, `D:\Users\A\Data`},
	} {
		if SameDataDir(pair[0], pair[1]) {
			t.Fatalf("different directories accepted: %q vs %q", pair[0], pair[1])
		}
	}
}

func TestSpawnIslandReturnsErrorWhenBinaryMissing(t *testing.T) {
	origExe := executablePath
	origStart := startIslandFn
	defer func() {
		executablePath = origExe
		startIslandFn = origStart
	}()

	emptyDir := t.TempDir()
	executablePath = func() (string, error) {
		return filepath.Join(emptyDir, "LyricIsland.Center.exe"), nil
	}
	t.Setenv("DOTISLE_MODULE_DIR", t.TempDir())

	err := spawnIsland(t.TempDir())
	if err == nil {
		t.Fatal("expected error when LyricIsland.exe is missing")
	}
	if !strings.Contains(err.Error(), "LyricIsland.exe") {
		t.Fatalf("expected missing binary message, got %q", err.Error())
	}
}

func TestStartIslandReturnsErrorOnStartFailure(t *testing.T) {
	prev := i18n.Language()
	t.Cleanup(func() { i18n.SetLanguage(prev) })

	missing := filepath.Join(t.TempDir(), "LyricIsland.exe")
	err := startIsland(missing, t.TempDir())
	if err == nil {
		t.Fatal("expected startIsland to return cmd.Start() error for missing executable")
	}
	i18n.SetLanguage(i18n.LangZhCN)
	if !strings.Contains(err.Error(), "无法启动灵动岛") {
		t.Fatalf("unexpected zh-CN startIsland error: %v", err)
	}
	i18n.SetLanguage(i18n.LangEnUS)
	if !strings.Contains(err.Error(), "Failed to start LyricIsland") {
		t.Fatalf("unexpected en-US startIsland error: %v", err)
	}
}

func TestSpawnIslandPropagatesStartFailure(t *testing.T) {
	origExe := executablePath
	origStart := startIslandFn
	defer func() {
		executablePath = origExe
		startIslandFn = origStart
	}()

	executablePath = func() (string, error) {
		return filepath.Join(t.TempDir(), "LyricIsland.Center.exe"), nil
	}
	moduleDir := t.TempDir()
	fakeExe := filepath.Join(moduleDir, "LyricIsland.exe")
	if err := os.WriteFile(fakeExe, []byte("stub"), 0o644); err != nil {
		t.Fatalf("write fake binary: %v", err)
	}
	t.Setenv("DOTISLE_MODULE_DIR", moduleDir)

	var gotPath, gotData string
	wantErr := errors.New("access denied")
	startIslandFn = func(path, data string) error {
		gotPath, gotData = path, data
		return wantErr
	}

	dataDir := t.TempDir()
	err := spawnIsland(dataDir)
	if !errors.Is(err, wantErr) {
		t.Fatalf("expected %v, got %v", wantErr, err)
	}
	if gotPath != fakeExe {
		t.Fatalf("spawnIsland path = %q, want %q", gotPath, fakeExe)
	}
	if gotData != dataDir {
		t.Fatalf("spawnIsland data = %q, want %q", gotData, dataDir)
	}
}

func TestWakeSignalsSharedEvent(t *testing.T) {
	_ = testPipeName(t)
	h := openWake()
	if h == 0 {
		t.Fatal("openWake returned null handle")
	}
	defer windows.CloseHandle(h)

	Wake()
	status, err := windows.WaitForSingleObject(h, 500)
	if err != nil {
		t.Fatalf("WaitForSingleObject failed: %v", err)
	}
	if status != windows.WAIT_OBJECT_0 {
		t.Fatalf("expected wake event to be signaled, got status %d", status)
	}
}

func TestPersistentNamedPipeReuseAndReconnect(t *testing.T) {
	name := testPipeName(t)
	h := createTestPipe(t, name)
	defer defaultClient.close()

	connects := make(chan int, 4)
	go func() {
		// Session 1: serve 2 requests on one connection, then disconnect.
		if err := windows.ConnectNamedPipe(h, nil); err != nil && err != windows.ERROR_PIPE_CONNECTED {
			return
		}
		connects <- 1
		buf := make([]byte, 4096)
		for i := 0; i < 2; i++ {
			var n uint32
			if windows.ReadFile(h, buf, &n, nil) != nil {
				return
			}
			resp := []byte(fmt.Sprintf("{\"success\":true,\"session\":1,\"seq\":%d}\n", i+1))
			var written uint32
			if windows.WriteFile(h, resp, &written, nil) != nil {
				return
			}
			_ = windows.FlushFileBuffers(h)
		}
		_ = windows.DisconnectNamedPipe(h)

		// Session 2: accept reconnect and serve 1 request.
		if err := windows.ConnectNamedPipe(h, nil); err != nil && err != windows.ERROR_PIPE_CONNECTED {
			return
		}
		connects <- 2
		var n uint32
		if windows.ReadFile(h, buf, &n, nil) != nil {
			return
		}
		resp := []byte("{\"success\":true,\"session\":2,\"seq\":1}\n")
		var written uint32
		if windows.WriteFile(h, resp, &written, nil) != nil {
			return
		}
		_ = windows.FlushFileBuffers(h)
		_ = windows.DisconnectNamedPipe(h)
	}()

	out1, err := request("state", nil)
	if err != nil || out1["session"] != float64(1) || out1["seq"] != float64(1) {
		t.Fatalf("request 1 failed: out=%v err=%v", out1, err)
	}
	out2, err := request("state", nil)
	if err != nil || out2["session"] != float64(1) || out2["seq"] != float64(2) {
		t.Fatalf("request 2 did not reuse session 1: out=%v err=%v", out2, err)
	}
	out3, err := request("state", nil)
	if err != nil || out3["session"] != float64(2) || out3["seq"] != float64(1) {
		t.Fatalf("request 3 did not reconnect to session 2: out=%v err=%v", out3, err)
	}
	if len(connects) != 2 {
		t.Fatalf("expected 2 pipe connections total, got %d", len(connects))
	}
}
