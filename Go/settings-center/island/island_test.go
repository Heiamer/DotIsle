//go:build windows

package island

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync/atomic"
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

var testPipeSeq atomic.Uint64

func testPipeName(t *testing.T) string {
	t.Helper()
	name := fmt.Sprintf("LyricIsland.Native.Settings.test.islandgo-%d-%d-%d",
		os.Getpid(), time.Now().UnixNano(), testPipeSeq.Add(1))
	t.Setenv("LYRICISLAND_TEST_PIPE", name)
	return `\\.\pipe\` + name
}

type testPipeServer struct {
	h      windows.Handle
	stopEv windows.Handle
	done   chan struct{}
}

func createTestPipe(t *testing.T, name string) *testPipeServer {
	t.Helper()
	defaultClient.close()
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		t.Fatal(err)
	}
	h, err := windows.CreateNamedPipe(
		p,
		windows.PIPE_ACCESS_DUPLEX|windows.FILE_FLAG_OVERLAPPED,
		windows.PIPE_TYPE_BYTE|windows.PIPE_READMODE_BYTE|windows.PIPE_WAIT,
		1, 4096, 4096, 0, nil,
	)
	if err != nil {
		t.Fatal(err)
	}
	stopEv, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		_ = windows.CloseHandle(h)
		t.Fatal(err)
	}
	srv := &testPipeServer{
		h:      h,
		stopEv: stopEv,
	}
	t.Cleanup(func() {
		defaultClient.close()
		_ = windows.SetEvent(stopEv)
		_ = windows.CancelIoEx(h, nil)
		if srv.done != nil {
			<-srv.done
		}
		_ = windows.DisconnectNamedPipe(h)
		_ = windows.CloseHandle(h)
		_ = windows.CloseHandle(stopEv)
	})
	return srv
}

func (s *testPipeServer) serve(fn func()) {
	s.done = make(chan struct{})
	go func() {
		defer close(s.done)
		fn()
	}()
}

func (s *testPipeServer) waitOverlapped(ov *windows.Overlapped) (uint32, error) {
	handles := []windows.Handle{ov.HEvent, s.stopEv}
	status, err := windows.WaitForMultipleObjects(handles, false, windows.INFINITE)
	if err != nil {
		_ = windows.CancelIoEx(s.h, ov)
		var n uint32
		_ = windows.GetOverlappedResult(s.h, ov, &n, true)
		return 0, err
	}
	if status == windows.WAIT_OBJECT_0 {
		var n uint32
		if err := windows.GetOverlappedResult(s.h, ov, &n, false); err != nil {
			return 0, err
		}
		return n, nil
	}
	// stopEv signaled: cancel pending I/O and wait for the kernel to finish using
	// ov and any associated buffer before returning.
	_ = windows.CancelIoEx(s.h, ov)
	var n uint32
	_ = windows.GetOverlappedResult(s.h, ov, &n, true)
	return 0, windows.ERROR_OPERATION_ABORTED
}

func (s *testPipeServer) connect(ready chan<- struct{}) error {
	ev, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		if ready != nil {
			close(ready)
		}
		return err
	}
	defer windows.CloseHandle(ev)

	ov := windows.Overlapped{HEvent: ev}
	err = windows.ConnectNamedPipe(s.h, &ov)
	if ready != nil {
		close(ready)
	}
	if err == nil || err == windows.ERROR_PIPE_CONNECTED {
		return nil
	}
	if err != windows.ERROR_IO_PENDING {
		return err
	}
	_, err = s.waitOverlapped(&ov)
	return err
}

func (s *testPipeServer) read(buf []byte) (uint32, error) {
	ev, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		return 0, err
	}
	defer windows.CloseHandle(ev)

	ov := windows.Overlapped{HEvent: ev}
	err = windows.ReadFile(s.h, buf, nil, &ov)
	if err == nil {
		var n uint32
		if gerr := windows.GetOverlappedResult(s.h, &ov, &n, false); gerr != nil {
			return 0, gerr
		}
		return n, nil
	}
	if err != windows.ERROR_IO_PENDING {
		return 0, err
	}
	return s.waitOverlapped(&ov)
}

func (s *testPipeServer) write(data []byte) (uint32, error) {
	ev, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		return 0, err
	}
	defer windows.CloseHandle(ev)

	ov := windows.Overlapped{HEvent: ev}
	err = windows.WriteFile(s.h, data, nil, &ov)
	if err == nil {
		var n uint32
		if gerr := windows.GetOverlappedResult(s.h, &ov, &n, false); gerr != nil {
			return 0, gerr
		}
		return n, nil
	}
	if err != windows.ERROR_IO_PENDING {
		return 0, err
	}
	return s.waitOverlapped(&ov)
}

func (s *testPipeServer) waitStop() {
	_, _ = windows.WaitForSingleObject(s.stopEv, windows.INFINITE)
}

// Regression: closing a synchronous named pipe while another goroutine is blocked
// in ConnectNamedPipe deadlocks Windows CloseHandle until the 120s test timeout.
func TestCreateTestPipeCleanupWithoutClientDoesNotDeadlock(t *testing.T) {
	name := testPipeName(t)
	srv := createTestPipe(t, name)
	ready := make(chan struct{})
	srv.serve(func() {
		_ = srv.connect(ready)
	})
	<-ready
}

// Regression: a non-overlapped pipe handle ignores SetReadDeadline on Windows, so a
// server that accepts but never replies used to block the pump forever.
func TestSilentPipeServerReadTimesOut(t *testing.T) {
	name := testPipeName(t)
	srv := createTestPipe(t, name)
	ready := make(chan struct{})
	srv.serve(func() {
		if err := srv.connect(ready); err != nil {
			return
		}
		srv.waitStop()
	})
	<-ready

	old := pipeReadTimeout
	pipeReadTimeout = 300 * time.Millisecond
	defer func() { pipeReadTimeout = old }()
	start := time.Now()
	_, delivered, err := tryPipe("state", nil)
	if !os.IsTimeout(err) {
		t.Fatalf("expected a timeout error from the silent server, got %v", err)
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
	srv := createTestPipe(t, name)
	ready := make(chan struct{})
	srv.serve(func() {
		if err := srv.connect(ready); err != nil {
			return
		}
		buf := make([]byte, 4096)
		if _, err := srv.read(buf); err != nil {
			return
		}
		resp := []byte("{\"success\":true,\"echo\":1}\n")
		if _, err := srv.write(resp); err != nil {
			return
		}
		_ = windows.FlushFileBuffers(srv.h)
		_ = windows.DisconnectNamedPipe(srv.h)
	})
	<-ready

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
	srv := createTestPipe(t, name)
	ready := make(chan struct{})
	srv.serve(func() {
		if err := srv.connect(ready); err != nil {
			return
		}
		srv.waitStop()
	})
	<-ready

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
	srv := createTestPipe(t, name)
	ready := make(chan struct{})

	connects := make(chan int, 4)
	srv.serve(func() {
		// Session 1: serve 2 requests on one connection, then disconnect.
		if err := srv.connect(ready); err != nil {
			return
		}
		connects <- 1
		buf := make([]byte, 4096)
		for i := 0; i < 2; i++ {
			if _, err := srv.read(buf); err != nil {
				return
			}
			resp := []byte(fmt.Sprintf("{\"success\":true,\"session\":1,\"seq\":%d}\n", i+1))
			if _, err := srv.write(resp); err != nil {
				return
			}
			_ = windows.FlushFileBuffers(srv.h)
		}
		_ = windows.DisconnectNamedPipe(srv.h)

		// Session 2: accept reconnect and serve 1 request.
		if err := srv.connect(nil); err != nil {
			return
		}
		connects <- 2
		if _, err := srv.read(buf); err != nil {
			return
		}
		resp := []byte("{\"success\":true,\"session\":2,\"seq\":1}\n")
		if _, err := srv.write(resp); err != nil {
			return
		}
		_ = windows.FlushFileBuffers(srv.h)
		_ = windows.DisconnectNamedPipe(srv.h)
	})
	<-ready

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

func TestStartIslandReleasesProcessHandle(t *testing.T) {
	exe, err := os.Executable()
	if err != nil {
		t.Fatalf("os.Executable: %v", err)
	}

	origRelease := releaseProcessFn
	t.Cleanup(func() { releaseProcessFn = origRelease })

	var released *os.Process
	var releaseCalls int
	releaseProcessFn = func(p *os.Process) error {
		releaseCalls++
		released = p
		return origRelease(p)
	}

	if err := startIsland(exe, t.TempDir()); err != nil {
		t.Fatalf("startIsland(%q) failed: %v", exe, err)
	}
	if releaseCalls != 1 {
		t.Fatalf("expected releaseProcessFn to be called once, got %d", releaseCalls)
	}
	if released == nil || released.Pid <= 0 {
		t.Fatalf("expected valid started process, got %+v", released)
	}
	if err := released.Release(); err == nil {
		t.Fatal("expected second Release() to fail because process handle was already released")
	}
}

func TestPumpLoopLazyOpenWakeRecovery(t *testing.T) {
	ev, err := windows.CreateEvent(nil, 0, 0, nil)
	if err != nil {
		t.Fatalf("CreateEvent: %v", err)
	}
	var openWakeCalls atomic.Int32
	var closedHandles atomic.Int32
	var waitMultiCalls atomic.Int32
	var stepCount atomic.Int32

	ownerEv, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		_ = windows.CloseHandle(ev)
		t.Fatalf("CreateEvent owner: %v", err)
	}

	hooks := workerHooks{
		requestRaw: func(command string, value any) (map[string]any, json.RawMessage, error) {
			n := stepCount.Add(1)
			raw := json.RawMessage(fmt.Sprintf(`{"success":true,"processId":4242,"stateRevision":%d}`, n))
			return map[string]any{
				"success":       true,
				"processId":     float64(4242),
				"stateRevision": float64(n),
			}, raw, nil
		},
		openWake: func() windows.Handle {
			if openWakeCalls.Add(1) == 1 {
				// Simulate startup race before native island creates the wake event.
				return 0
			}
			return ev
		},
		openOwnerProcess: func(pid uint32) (windows.Handle, error) {
			return ownerEv, nil
		},
		closeHandle: func(h windows.Handle) error {
			closedHandles.Add(1)
			return windows.CloseHandle(h)
		},
		waitForMultipleObjects: func(handles []windows.Handle, waitAll bool, waitMilliseconds uint32) (uint32, error) {
			call := waitMultiCalls.Add(1)
			if call == 1 {
				// Wake event signaled immediately.
				_ = windows.SetEvent(ev)
				return windows.WaitForMultipleObjects(handles, waitAll, 500)
			}
			// Second wait: signal owner exit.
			_ = windows.SetEvent(ownerEv)
			return windows.WaitForMultipleObjects(handles, waitAll, 500)
		},
		waitForSingleObject: windows.WaitForSingleObject,
		sleep:               func(time.Duration) {},
		activity:            func() PollActivity { return PollActivity{} },
	}

	out := make(chan *State, 8)
	done := make(chan struct{})
	go func() {
		defer close(done)
		pumpLoop(t.TempDir(), 0, "", "", out, hooks)
	}()

	select {
	case <-done:
	case <-time.After(3 * time.Second):
		t.Fatal("pumpLoop did not exit after owner handle signaled")
	}

	if got := openWakeCalls.Load(); got != 2 {
		t.Fatalf("expected openWake to fail once and succeed on lazy retry (2 calls), got %d", got)
	}
	if got := waitMultiCalls.Load(); got != 2 {
		t.Fatalf("expected WaitForMultipleObjects to be used after lazy wake recovery (2 calls), got %d", got)
	}
	if got := closedHandles.Load(); got != 2 {
		t.Fatalf("expected both owner and wake handles to be closed cleanly, got %d closes", got)
	}

	var sawExited bool
	for len(out) > 0 {
		st := <-out
		if st.Exited {
			sawExited = true
		}
	}
	if !sawExited {
		t.Fatal("expected pumpLoop to emit Exited state when owner signaled")
	}
}

func TestPumpLoopSingleOwnerHandleExitDetection(t *testing.T) {
	ownerEv, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		t.Fatalf("CreateEvent owner: %v", err)
	}
	wakeEv, err := windows.CreateEvent(nil, 0, 0, nil)
	if err != nil {
		_ = windows.CloseHandle(ownerEv)
		t.Fatalf("CreateEvent wake: %v", err)
	}

	var openOwnerCalls atomic.Int32
	var closedHandles atomic.Int32
	var pollCycles atomic.Int32

	hooks := workerHooks{
		requestRaw: func(command string, value any) (map[string]any, json.RawMessage, error) {
			n := pollCycles.Add(1)
			if n == 1 {
				raw := json.RawMessage(`{"success":true,"processId":7788,"stateRevision":1}`)
				return map[string]any{"success": true, "processId": float64(7788), "stateRevision": float64(1)}, raw, nil
			}
			raw := json.RawMessage(`{"success":true,"unchanged":true,"stateRevision":1}`)
			return map[string]any{"success": true, "unchanged": true, "stateRevision": float64(1)}, raw, nil
		},
		openWake: func() windows.Handle {
			return wakeEv
		},
		openOwnerProcess: func(pid uint32) (windows.Handle, error) {
			if pid != 7788 {
				t.Errorf("unexpected pid %d", pid)
			}
			openOwnerCalls.Add(1)
			return ownerEv, nil
		},
		closeHandle: func(h windows.Handle) error {
			closedHandles.Add(1)
			return windows.CloseHandle(h)
		},
		waitForMultipleObjects: func(handles []windows.Handle, waitAll bool, waitMilliseconds uint32) (uint32, error) {
			if len(handles) != 2 || handles[0] != ownerEv || handles[1] != wakeEv {
				t.Errorf("unexpected wait handles: %v", handles)
			}
			if pollCycles.Load() < 4 {
				// Simulate wake event arriving across multiple poll cycles.
				_ = windows.SetEvent(wakeEv)
				return windows.WaitForMultipleObjects(handles, waitAll, 500)
			}
			// Simulate owner process exiting on cycle 4.
			_ = windows.SetEvent(ownerEv)
			return windows.WaitForMultipleObjects(handles, waitAll, 500)
		},
		waitForSingleObject: windows.WaitForSingleObject,
		sleep:               func(time.Duration) {},
		activity:            func() PollActivity { return PollActivity{} },
	}

	out := make(chan *State, 8)
	done := make(chan struct{})
	go func() {
		defer close(done)
		pumpLoop(t.TempDir(), 7788, "", "", out, hooks)
	}()

	select {
	case <-done:
	case <-time.After(3 * time.Second):
		t.Fatal("pumpLoop did not exit promptly on owner handle signal")
	}

	if got := pollCycles.Load(); got != 4 {
		t.Fatalf("expected 4 poll cycles before owner exit, got %d", got)
	}
	if got := openOwnerCalls.Load(); got != 1 {
		t.Fatalf("expected exactly 1 OpenProcess call across all poll cycles, got %d", got)
	}
	if got := closedHandles.Load(); got != 2 {
		t.Fatalf("expected both owner and wake handles closed on exit, got %d", got)
	}
}
