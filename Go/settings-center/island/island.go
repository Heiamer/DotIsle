//go:build windows

// Package island is the Go port of the Rust settings transport (lyric-backend io.rs
// + dotisle-app remote.rs): the newline-delimited JSON named pipe, its retry rules and
// the island lifecycle. Mutations are never replayed once delivered; only read-only
// state requests may retry.
package island

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"time"
	"unsafe"

	"dotisle/settings/diagnostics"
	"dotisle/settings/prefs"
	"golang.org/x/sys/windows"
)

const defaultPipe = "LyricIsland.Native.Settings.v1"

func pipeName() string {
	if test := os.Getenv("LYRICISLAND_TEST_PIPE"); test != "" {
		return test
	}
	return defaultPipe
}

func wakeName() string {
	return `Local\DotIsle.SettingsWake.` + pipeName()
}

// State is one snapshot of the island reply, kept raw plus the fields every page reads.
type State struct {
	Version         string
	ProcessID       uint32
	Settings        map[string]any
	Raw             map[string]any
	RawJSON         []byte
	Err             string
	ConnError       *diagnostics.ConnErrorInfo
	Exited          bool   // The connected native process exited cleanly/externally; its UI host must stop too.
	CircuitOpen     bool   // Crash recovery circuit breaker tripped; keep settings center alive for diagnostics.
	CrashBundlePath string // Redacted diagnostic ZIP path exported on non-zero exit.
	RecoveryNotice  string // Human-readable Chinese crash recovery status.
}

// Packet mirrors remote.rs Packet: the latest state plus the reply to a command.
type Packet struct {
	State *State
	Reply map[string]any
}

var (
	kernel32          = windows.NewLazySystemDLL("kernel32.dll")
	procWaitNamedPipe = kernel32.NewProc("WaitNamedPipeW")
)

// waitNamedPipe returns true when the pipe instance can accept a client within ms.
func waitNamedPipe(name string, ms uint32) bool {
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		return false
	}
	r, _, _ := procWaitNamedPipe.Call(uintptr(unsafe.Pointer(p)), uintptr(ms))
	return r != 0
}

// pipeReadTimeout bounds one reply read; a stalled island must not freeze the pump.
var pipeReadTimeout = 8 * time.Second

// PumpTrace appends one pump diagnostic line when DOTISLE_TRACE_UI is set.
func PumpTrace(format string, args ...any) {
	if os.Getenv("DOTISLE_TRACE_UI") == "" {
		return
	}
	f, err := os.OpenFile(os.Getenv("TEMP")+`\pump-trace.txt`, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o644)
	if err != nil {
		return
	}
	fmt.Fprintf(f, format+"\n", args...)
	_ = f.Close()
}

// openPipeOverlapped opens the pipe with FILE_FLAG_OVERLAPPED so os.File deadlines
// work: a plain os.OpenFile handle is non-overlapped on Windows and SetReadDeadline
// is silently unsupported there, which let a silent server block ReadBytes forever.
func openPipeOverlapped(name string) (*os.File, error) {
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		return nil, err
	}
	h, err := windows.CreateFile(p, windows.GENERIC_READ|windows.GENERIC_WRITE, 0, nil,
		windows.OPEN_EXISTING, windows.FILE_FLAG_OVERLAPPED, 0)
	if err != nil {
		return nil, err
	}
	return os.NewFile(uintptr(h), name), nil
}

// dialPipe opens one overlapped named-pipe connection within the 2s connect deadline.
func dialPipe() (PipeConn, error) {
	return dialPipeContext(context.Background())
}

// dialPipeContext opens one overlapped named-pipe connection within the 2s connect deadline
// while honoring ctx cancellation.
func dialPipeContext(ctx context.Context) (PipeConn, error) {
	if ctx == nil {
		ctx = context.Background()
	}
	name := `\\.\pipe\` + pipeName()
	deadline := time.Now().Add(2 * time.Second)
	for {
		if err := ctx.Err(); err != nil {
			return nil, err
		}
		if waitNamedPipe(name, 100) {
			if err := ctx.Err(); err != nil {
				return nil, err
			}
			f, err := openPipeOverlapped(name)
			if err == nil {
				return f, nil
			}
			// Errors other than the transient busy set (2/231/535) are fatal.
			if !errors.Is(err, windows.ERROR_FILE_NOT_FOUND) &&
				!errors.Is(err, windows.ERROR_PIPE_BUSY) &&
				!errors.Is(err, windows.ERROR_PIPE_CONNECTED) {
				return nil, err
			}
		}
		if time.Now().After(deadline) {
			return nil, fmt.Errorf("灵动岛未连接，请先启动主程序。")
		}
		timer := time.NewTimer(15 * time.Millisecond)
		select {
		case <-timer.C:
		case <-ctx.Done():
			timer.Stop()
			return nil, ctx.Err()
		}
	}
}

var defaultClient = NewPersistentClient(PersistentClientConfig{
	Dial:        dialPipe,
	DialContext: dialPipeContext,
	PipeKey:     pipeName,
	ReadTimeout: func() time.Duration { return pipeReadTimeout },
	RetryDelay:  120 * time.Millisecond,
	MaxBackoff:  500 * time.Millisecond,
	IdleRelease: 350 * time.Millisecond,
	MaxConnAge:  1500 * time.Millisecond,
})

// requestResp performs one pipe round trip via the shared persistent client.
func requestResp(command string, value any) (Response, error) {
	return defaultClient.Do(command, value)
}

func requestRespContext(ctx context.Context, command string, value any) (Response, error) {
	return defaultClient.DoContext(ctx, command, value)
}

// request performs one pipe round trip with the Rust client's retry rules.
func request(command string, value any) (map[string]any, error) {
	return requestContext(context.Background(), command, value)
}

func requestContext(ctx context.Context, command string, value any) (map[string]any, error) {
	resp, err := requestRespContext(ctx, command, value)
	if err != nil {
		return nil, err
	}
	return resp.Map, nil
}

// tryPipe connects, writes one request line and reads one reply line. delivered
// reports whether the request reached the server in full.
func tryPipe(command string, value any) (map[string]any, bool, error) {
	name := `\\.\pipe\` + pipeName()
	deadline := time.Now().Add(2 * time.Second)
	var file *os.File
	for {
		if waitNamedPipe(name, 100) {
			f, err := openPipeOverlapped(name)
			if err == nil {
				file = f
				break
			}
			// Errors other than the transient busy set (2/231/535) are fatal.
			if !errors.Is(err, windows.ERROR_FILE_NOT_FOUND) &&
				!errors.Is(err, windows.ERROR_PIPE_BUSY) &&
				!errors.Is(err, windows.ERROR_PIPE_CONNECTED) {
				return nil, false, err
			}
		}
		if time.Now().After(deadline) {
			return nil, false, fmt.Errorf("灵动岛未连接，请先启动主程序。")
		}
		time.Sleep(15 * time.Millisecond)
	}
	defer file.Close()
	req := map[string]any{"version": 1, "command": command, "value": value}
	line, err := json.Marshal(req)
	if err != nil {
		return nil, false, err
	}
	line = append(line, '\n')
	if err := file.SetDeadline(time.Now().Add(pipeReadTimeout)); err != nil {
		return nil, false, err
	}
	n, err := file.Write(line)
	if err != nil {
		return nil, n > 0, err
	}
	delivered := true
	reader := bufio.NewReaderSize(file, 1<<16)
	response, err := reader.ReadBytes('\n')
	if err != nil {
		return nil, delivered, err
	}
	var out map[string]any
	if err := json.Unmarshal(response, &out); err != nil {
		return nil, delivered, err
	}
	return out, delivered, nil
}

// islandRunning mirrors io.rs island_running: probe the single-instance mutex.
func islandRunning() bool {
	test := os.Getenv("LYRICISLAND_TEST_PIPE")
	name := "Local.LyricIsland.Native.Vello.v3"
	if strings.HasPrefix(test, "LyricIsland.Settings.test.") {
		name = "Local.LyricIsland.Native.Test." + test
	}
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		return false
	}
	h, err := windows.CreateMutex(nil, false, p)
	if err != nil {
		// The mutex already exists: the island holds it, so it is running.
		if err == windows.ERROR_ALREADY_EXISTS {
			windows.CloseHandle(h)
			return true
		}
		// CreateMutex fails with ACCESS_DENIED when another process owns it too.
		return err == windows.ERROR_ACCESS_DENIED
	}
	windows.CloseHandle(h)
	return false
}

func spawnIsland(data string) (windows.Handle, uint32) {
	exe, err := os.Executable()
	if err == nil {
		if dir := parentDir(exe); dir != "" {
			if _, err := os.Stat(dir + `\LyricIsland.exe`); err == nil {
				return startIsland(dir+`\LyricIsland.exe`, data)
			}
		}
	}
	// Dev-tree fallback. The shipped layout keeps Center.exe beside LyricIsland.exe
	// (checked first), but running from Go\settings-center the island lives under
	// DOTISLE_MODULE_DIR (Rust\target\release), which the e2e tooling always sets.
	if dir := os.Getenv("DOTISLE_MODULE_DIR"); dir != "" {
		if _, err := os.Stat(dir + `\LyricIsland.exe`); err == nil {
			return startIsland(dir+`\LyricIsland.exe`, data)
		}
	}
	return 0, 0
}

// LaunchCore 启动同目录（或 DOTISLE_MODULE_DIR）下的 LyricIsland.exe 主程序；若主程序已在运行则直接返回 nil。
func LaunchCore(data string) error {
	if islandRunning() {
		return nil
	}
	handle, pid := spawnIsland(data)
	if pid == 0 {
		return errors.New("未找到同目录下的 LyricIsland.exe，请检查安装目录")
	}
	if handle != 0 {
		_ = windows.CloseHandle(handle)
	}
	return nil
}

func startIsland(path, data string) (windows.Handle, uint32) {
	cmd := exec.Command(path, "--from-settings", "--data-dir", data)
	cmd.SysProcAttr = &syscall.SysProcAttr{CreationFlags: 0x08000000} // CREATE_NO_WINDOW
	if cmd.Start() != nil || cmd.Process == nil {
		return 0, 0
	}
	childPID := uint32(cmd.Process.Pid)
	var handle windows.Handle
	access := uint32(windows.SYNCHRONIZE | windows.PROCESS_QUERY_LIMITED_INFORMATION)
	if h, err := windows.OpenProcess(access, false, childPID); err == nil {
		handle = h
	} else if h, err := windows.OpenProcess(windows.SYNCHRONIZE, false, childPID); err == nil {
		handle = h
	}
	// The island runs independently while the pump retains our own handle to observe startup crashes.
	_ = cmd.Process.Release()
	return handle, childPID
}

func parentDir(path string) string {
	i := strings.LastIndexByte(path, '\\')
	if i <= 0 {
		return ""
	}
	return path[:i]
}

// DataDir resolves the island data directory like dotisle-app main.rs:
// --data-dir > LYRICISLAND_NATIVE_DATA > Portable.json/Installed.json > %APPDATA%.
func DataDir(flag string) string {
	if flag != "" {
		return flag
	}
	if env := os.Getenv("LYRICISLAND_NATIVE_DATA"); env != "" {
		return env
	}
	exe, err := os.Executable()
	if err == nil {
		dir := parentDir(exe)
		if dir != "" {
			if _, err := os.Stat(dir + `\Portable.json`); err == nil {
				return dir + `\Data`
			}
			if raw, err := os.ReadFile(dir + `\Installed.json`); err == nil {
				var installed struct {
					DataDirectory string `json:"dataDirectory"`
				}
				if json.Unmarshal(prefs.StripUTF8BOM(raw), &installed) == nil && installed.DataDirectory != "" {
					return installed.DataDirectory
				}
			}
		}
	}
	appdata := os.Getenv("APPDATA")
	if appdata == "" {
		appdata = `C:\Users\` + os.Getenv("USERNAME") + `\AppData\Roaming`
	}
	return appdata + `\DotIsle\V3`
}

// openWake opens (or creates) the auto-reset wake event shared with the island.
func openWake() windows.Handle {
	p, err := windows.UTF16PtrFromString(wakeName())
	if err != nil {
		return 0
	}
	h, err := windows.OpenEvent(windows.SYNCHRONIZE, false, p)
	if err == nil {
		return h
	}
	// The island may not have created it yet; create it so both sides share one.
	ch, cerr := windows.CreateEvent(nil, 0, 0, p)
	// A racing island may create the event between OpenEvent and CreateEvent.
	// ERROR_ALREADY_EXISTS still transfers a live handle to the caller.
	if cerr != nil && cerr != windows.ERROR_ALREADY_EXISTS {
		return 0
	}
	return ch
}

// SameDataDir reports whether a snapshot belongs to this center's island. Portable
// runtimes share the default pipe, so without this check every leftover center
// follows the same pendingPage and opens another identical window.
func SameDataDir(a, b string) bool {
	clean := func(value string) string {
		value = filepath.Clean(strings.TrimSpace(value))
		if absolute, err := filepath.Abs(value); err == nil {
			value = absolute
		}
		return strings.TrimRight(strings.ToLower(value), `\/`)
	}
	return clean(a) == clean(b)
}

// PumpControl coordinates adaptive background polling for the native state pump
// and wakes it immediately when window visibility or WebSocket subscriber state
// changes.
type PumpControl struct {
	mu             sync.Mutex
	windowVisible  bool
	hasSubscribers bool
	closed         bool
	closedCh       chan struct{}
	wakeEvent      windows.Handle
	wg             sync.WaitGroup
}

// NewPumpControl creates a PumpControl initialized with the control center's
// initial window visibility.
func NewPumpControl(windowVisible bool) *PumpControl {
	ev, _ := windows.CreateEvent(nil, 0, 0, nil)
	return &PumpControl{
		windowVisible: windowVisible,
		closedCh:      make(chan struct{}),
		wakeEvent:     ev,
	}
}

// Context returns the current visibility and subscriber flags. A nil receiver
// defaults to foreground visibility for backward compatibility with Run().
func (c *PumpControl) Context() PumpContext {
	if c == nil {
		return PumpContext{WindowVisible: true}
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	return PumpContext{
		WindowVisible:  c.windowVisible,
		HasSubscribers: c.hasSubscribers,
	}
}

// SetWindowVisible updates whether the control center window is visible and
// wakes the pump immediately on transition.
func (c *PumpControl) SetWindowVisible(visible bool) {
	if c == nil {
		return
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	changed := c.windowVisible != visible
	c.windowVisible = visible
	if changed {
		c.wakeLocked()
	}
}

// SetHasSubscribers updates whether any local API WebSocket subscriber is
// connected and wakes the pump immediately on transition.
func (c *PumpControl) SetHasSubscribers(has bool) {
	if c == nil {
		return
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	changed := c.hasSubscribers != has
	c.hasSubscribers = has
	if changed {
		c.wakeLocked()
	}
}

// Wake nudges the state pump immediately without changing its mode flags.
func (c *PumpControl) Wake() {
	if c == nil {
		return
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	c.wakeLocked()
}

// Hold mu through SetEvent so Close cannot release and recycle the handle.
func (c *PumpControl) wakeLocked() {
	if !c.closed && c.wakeEvent != 0 {
		_ = windows.SetEvent(c.wakeEvent)
	}
}

// Close signals the state pump worker to exit, waits for it to stop waiting on
// wakeEvent, and then releases the internal Win32 wake event handle.
func (c *PumpControl) Close() {
	if c == nil {
		return
	}
	c.mu.Lock()
	if c.closed {
		c.mu.Unlock()
		return
	}
	c.closed = true
	if c.closedCh != nil {
		close(c.closedCh)
	}
	ev := c.wakeEvent
	c.mu.Unlock()
	if ev != 0 {
		_ = windows.SetEvent(ev)
	}
	c.wg.Wait()
	c.mu.Lock()
	ev = c.wakeEvent
	c.wakeEvent = 0
	c.mu.Unlock()
	if ev != 0 {
		_ = windows.CloseHandle(ev)
	}
}

func (c *PumpControl) isClosed() bool {
	if c == nil {
		return false
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.closed
}

func (c *PumpControl) done() <-chan struct{} {
	if c == nil {
		return nil
	}
	return c.closedCh
}

func (c *PumpControl) wakeHandle() windows.Handle {
	if c == nil {
		return 0
	}
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.closed {
		return 0
	}
	return c.wakeEvent
}

func sendState(out chan<- *State, ctrl *PumpControl, s *State) bool {
	select {
	case out <- s:
		return true
	case <-ctrl.done():
		return false
	}
}

// Run connects to the island, keeps a fresh state flowing and reports packets on a
// channel until the owning island exits. Commands use Request separately from the state pump.
func Run(data string) <-chan *State {
	return RunWithControl(data, nil)
}

// RunWithControl runs the island state pump with adaptive background pacing
// controlled by ctrl.
func RunWithControl(data string, ctrl *PumpControl) <-chan *State {
	out := make(chan *State, 1)
	if ctrl != nil {
		ctrl.mu.Lock()
		if ctrl.closed {
			ctrl.mu.Unlock()
			close(out)
			return out
		}
		ctrl.wg.Add(1)
		ctrl.mu.Unlock()
	}
	go func() {
		if ctrl != nil {
			defer ctrl.wg.Done()
		}
		worker(data, ctrl, out)
	}()
	return out
}

func worker(data string, ctrl *PumpControl, out chan<- *State) {
	defer close(out)
	defer defaultClient.Close()
	PumpTrace("worker start data=%s", data)
	// Connect immediately. A missing island is started once, exactly like remote.rs.
	var spawnedHandle windows.Handle
	var spawnedPID uint32
	initial, err := request("state", nil)
	if err != nil {
		PumpTrace("initial state err=%v running=%v", err, islandRunning())
		if islandRunning() {
			deadline := time.Now().Add(5 * time.Second)
			for time.Now().Before(deadline) {
				if ctrl.isClosed() {
					return
				}
				if initial, err = request("state", nil); err == nil {
					break
				}
				time.Sleep(150 * time.Millisecond)
			}
		} else {
			spawnedHandle, spawnedPID = spawnIsland(data)
		}
	}
	wake := openWake()
	if wake != 0 {
		defer windows.CloseHandle(wake)
	}
	var ownerProc windows.Handle
	var ownerProcPID uint32
	defer func() {
		if ownerProc != 0 {
			_ = windows.CloseHandle(ownerProc)
		}
	}()
	syncOwnerHandle := func(targetPID uint32) {
		if targetPID == ownerProcPID {
			return
		}
		if ownerProc != 0 {
			_ = windows.CloseHandle(ownerProc)
			ownerProc = 0
			ownerProcPID = 0
		}
		if targetPID != 0 {
			access := uint32(windows.SYNCHRONIZE | windows.PROCESS_QUERY_LIMITED_INFORMATION)
			if h, openErr := windows.OpenProcess(access, false, targetPID); openErr == nil {
				ownerProc = h
				ownerProcPID = targetPID
			} else if h, openErr := windows.OpenProcess(windows.SYNCHRONIZE, false, targetPID); openErr == nil {
				ownerProc = h
				ownerProcPID = targetPID
			}
		}
	}

	recovery := DefaultCrashRecoveryPolicy()
	pid := decode(initial).ProcessID
	connectedOnce := pid != 0
	if pid != 0 {
		if spawnedHandle != 0 {
			_ = windows.CloseHandle(spawnedHandle)
			spawnedHandle = 0
		}
		syncOwnerHandle(pid)
	} else if spawnedPID != 0 {
		pid = spawnedPID
		ownerProc = spawnedHandle
		ownerProcPID = spawnedPID
		spawnedHandle = 0
	}
	var previous map[string]any
	var previousRaw []byte
	lastError := ""
	lastVersion := decode(initial).Version

	// isExternalOrNormalTermination 识别正常退出与用户从任务管理器/taskkill/系统关机主动终止的退出码，
	// 防止用户手动关闭灵动岛进程后被控制中心误判为崩溃而自动复活。
	isExternalOrNormalTermination := func(code uint32) bool {
		switch code {
		case 0, // 正常退出
			1,          // Windows 任务管理器 / taskkill /F 默认结束码
			0x40010004, // DBG_TERMINATE_PROCESS
			0xC000013A: // STATUS_CONTROL_C_EXIT
			return true
		default:
			return false
		}
	}

	handleOwnerExit := func(exitedPID uint32, procHandle windows.Handle) (shouldContinue bool) {
		exitCode, hasCode := queryProcessExitCode(procHandle, exitedPID)
		if !hasCode || isExternalOrNormalTermination(exitCode) {
			PumpTrace("island pid %d stopped cleanly/externally (code=0x%X hasCode=%v); stopping owned center and desktop host", exitedPID, exitCode, hasCode)
			sendState(out, ctrl, &State{Exited: true})
			return false
		}

		decision := recovery.EvaluateExit(exitCode, time.Now().UTC())
		bundlePath, bundleErr := WriteCrashBundle(CrashBundleInput{
			DataDir:    data,
			AppVersion: lastVersion,
			PID:        exitedPID,
			ExitCode:   exitCode,
			Decision:   decision,
			Now:        time.Now().UTC(),
			LastState:  previous,
			LastError:  lastError,
		})
		if bundleErr == nil && bundlePath != "" {
			recovery.RecordBundlePath(bundlePath)
		}
		PumpTrace("island pid %d crashed exitCode=0x%08X reason=%s restart=%v backoff=%v bundle=%q bundleErr=%v",
			exitedPID, exitCode, decision.Reason, decision.ShouldRestart, decision.Backoff, bundlePath, bundleErr)

		if decision.ShouldRestart {
			notice := fmt.Sprintf("检测到主进程异常退出（退出码 0x%08X），已自动导出脱敏诊断包并在 %v 后执行第 %d 次自愈重启。",
				exitCode, decision.Backoff, decision.RestartsInWindow)
			info := diagnostics.ClassifyConnError(errors.New(notice), "lifecycle", fmt.Sprintf("exitCode=0x%08X", exitCode), time.Now())
			if !sendState(out, ctrl, &State{
				Err:             notice,
				ConnError:       &info,
				CrashBundlePath: bundlePath,
				RecoveryNotice:  notice,
			}) {
				return false
			}
			syncOwnerHandle(0)
			pid = 0
			previous = nil
			lastError = notice

			timer := time.NewTimer(decision.Backoff)
			select {
			case <-timer.C:
			case <-ctrl.done():
				timer.Stop()
				return false
			}
			if ctrl.isClosed() {
				return false
			}
			if !islandRunning() {
				if h, p := spawnIsland(data); p != 0 {
					ownerProc = h
					ownerProcPID = p
					pid = p
					connectedOnce = false
				}
			}
			return true
		}

		notice := fmt.Sprintf("检测到主进程在 5 分钟内连续异常退出已触发熔断（退出码 0x%08X），停止自动重启；脱敏诊断包已保存，可在控制中心继续查看或导出离线诊断。", exitCode)
		info := diagnostics.ClassifyConnError(errors.New(notice), "lifecycle", fmt.Sprintf("circuitOpen exitCode=0x%08X", exitCode), time.Now())
		syncOwnerHandle(0)
		pid = 0
		connectedOnce = false
		sendState(out, ctrl, &State{
			Err:             notice,
			ConnError:       &info,
			Exited:          false,
			CircuitOpen:     true,
			CrashBundlePath: bundlePath,
			RecoveryNotice:  notice,
		})
		return false
	}
	for {
		if ctrl.isClosed() {
			return
		}
		stateResp, err := requestResp("state", nil)
		if ctrl.isClosed() {
			return
		}
		ctx := ctrl.Context()
		delay := 600 * time.Millisecond
		if !ctx.WindowVisible && !ctx.HasSubscribers {
			delay = 2 * time.Second
		}
		if err != nil {
			PumpTrace("state err=%v", err)
			info := diagnostics.ClassifyConnError(err, "state", "pipe="+pipeName(), time.Now())
			if lastError != err.Error() {
				if !sendState(out, ctrl, &State{Err: err.Error(), ConnError: &info}) {
					return
				}
			}
			lastError = err.Error()
		} else {
			state := stateResp.Map
			s := decodeWithRaw(state, stateResp.RawJSON)
			if connectedOnce && pid != 0 && s.ProcessID != pid {
				sendState(out, ctrl, &State{Exited: true})
				return
			}
			connectedOnce = true
			pid = s.ProcessID
			if s.Version != "" {
				lastVersion = s.Version
			}
			syncOwnerHandle(pid)
			if dir, _ := state["dataDirectory"].(string); dir != "" && !SameDataDir(dir, data) {
				PumpTrace("island data %q does not match center %q; stopping", dir, data)
				mismatchMsg := "控制中心与当前点屿实例不匹配。"
				info := diagnostics.ClassifyConnError(errors.New(mismatchMsg), "state", "dataDirMismatch", time.Now())
				sendState(out, ctrl, &State{Err: mismatchMsg, ConnError: &info, Exited: true})
				return
			}
			mm, _ := state["moduleManagement"].(map[string]any)
			PumpTrace("state ok pid=%d phase=%v", pid, mm["phase"])
			delay = PollIntervalForContext(state, ctx)
			unchanged := false
			if lastError == "" {
				if rawSame, ok := SameSnapshotRaw(previousRaw, stateResp.RawJSON); ok {
					unchanged = rawSame
				} else {
					unchanged = sameSnapshot(previous, state)
				}
			}
			if lastError != "" || !unchanged {
				if !sendState(out, ctrl, s) {
					return
				}
			}
			previous, previousRaw, lastError = state, stateResp.RawJSON, ""
		}
		// Proactively release the persistent Named Pipe connection before any
		// background or non-high-frequency sleep (>= 400ms) so external clients
		// are never starved.
		if ShouldReleasePipeBeforeSleep(delay, ctx) {
			defaultClient.Close()
		}
		// Lyric frames, commands, mode transitions, and owner process exit wake
		// immediately via WaitForMultipleObjects without per-tick OpenProcess.
		handles := make([]windows.Handle, 0, 3)
		ownerIdx := -1
		if ownerProc != 0 {
			ownerIdx = len(handles)
			handles = append(handles, ownerProc)
		}
		if wake != 0 {
			handles = append(handles, wake)
		}
		if ctrlWake := ctrl.wakeHandle(); ctrlWake != 0 {
			handles = append(handles, ctrlWake)
		} else if ctrl.isClosed() {
			return
		}
		if len(handles) > 0 {
			status, waitErr := windows.WaitForMultipleObjects(handles, false, uint32(delay/time.Millisecond))
			if ctrl.isClosed() {
				return
			}
			if ownerIdx >= 0 && waitErr == nil && status == uint32(windows.WAIT_OBJECT_0)+uint32(ownerIdx) {
				if handleOwnerExit(pid, ownerProc) {
					continue
				}
				return
			}
		} else {
			time.Sleep(delay)
		}
		if ctrl.isClosed() {
			return
		}
		if pid != 0 && ownerProc == 0 && !processAlive(pid) {
			if handleOwnerExit(pid, 0) {
				continue
			}
			return
		}
	}
}

func decode(raw map[string]any) *State {
	return decodeWithRaw(raw, nil)
}

func decodeWithRaw(raw map[string]any, rawJSON []byte) *State {
	s := &State{Raw: raw, RawJSON: rawJSON, Settings: map[string]any{}}
	if v, ok := raw["version"].(string); ok {
		s.Version = v
	}
	if v, ok := raw["processId"].(float64); ok {
		s.ProcessID = uint32(v)
	}
	if v, ok := raw["settings"].(map[string]any); ok {
		s.Settings = v
	}
	return s
}

const statusStillActive uint32 = 259

func queryProcessExitCode(h windows.Handle, pid uint32) (uint32, bool) {
	if h != 0 {
		var code uint32
		if err := windows.GetExitCodeProcess(h, &code); err == nil && code != statusStillActive {
			return code, true
		}
	}
	if pid == 0 {
		return 0, false
	}
	proc, err := windows.OpenProcess(windows.PROCESS_QUERY_LIMITED_INFORMATION, false, pid)
	if err != nil {
		return 0, false
	}
	defer windows.CloseHandle(proc)
	var code uint32
	if err := windows.GetExitCodeProcess(proc, &code); err != nil || code == statusStillActive {
		return 0, false
	}
	return code, true
}

func processAlive(pid uint32) bool {
	h, err := windows.OpenProcess(windows.SYNCHRONIZE, false, pid)
	if err != nil {
		return false
	}
	defer windows.CloseHandle(h)
	event, _ := windows.WaitForSingleObject(h, 0)
	// A process handle signals when the process exits: alive == WAIT_TIMEOUT.
	return event == uint32(windows.WAIT_TIMEOUT)
}

// Request exposes a command for callers outside the worker loop, sharing the
// persistent pipe connection and in-flight state deduplication.
func Request(command string, value any) (map[string]any, error) {
	return requestContext(context.Background(), command, value)
}

// RequestContext is the cancellable counterpart of Request for shutdown-sensitive callers.
func RequestContext(ctx context.Context, command string, value any) (map[string]any, error) {
	return requestContext(ctx, command, value)
}
