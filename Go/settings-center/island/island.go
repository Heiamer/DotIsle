//go:build windows

// Package island is the Go port of the Rust settings transport (lyric-backend io.rs
// + dotisle-app remote.rs): the newline-delimited JSON named pipe, its retry rules and
// the island lifecycle. Mutations are never replayed once delivered; only read-only
// state requests may retry.
package island

import (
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
	"dotisle/settings/i18n"
	"golang.org/x/sys/windows"
)

const (
	defaultPipe       = "LyricIsland.Native.Settings.v1"
	errPipeTimeoutKey = "err.island.pipe_timeout"
)

func pipeName() string {
	if test := os.Getenv("LYRICISLAND_TEST_PIPE"); test != "" {
		return test
	}
	return defaultPipe
}

func wakeName() string {
	return `Local\DotIsle.SettingsWake.` + pipeName()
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

// dialWindowsPipe connects to the named pipe with FILE_FLAG_OVERLAPPED and transient busy retries.
func dialWindowsPipe(name string) (pipeConn, error) {
	deadline := time.Now().Add(2 * time.Second)
	for {
		if waitNamedPipe(name, 100) {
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
			return nil, diagnostics.NewKeyError(errPipeTimeoutKey)
		}
		time.Sleep(15 * time.Millisecond)
	}
}

var defaultClient = newPipeClient(dialWindowsPipe, func() time.Duration { return pipeReadTimeout })

// request performs one pipe round trip with the Rust client's retry rules.
func request(command string, value any) (map[string]any, error) {
	return defaultClient.request(`\\.\pipe\`+pipeName(), command, value)
}

// requestRaw performs one pipe round trip and returns both the decoded map and raw JSON reply.
func requestRaw(command string, value any) (map[string]any, json.RawMessage, error) {
	return defaultClient.requestRaw(`\\.\pipe\`+pipeName(), command, value)
}

// tryPipe connects (or reuses the persistent pipe), writes one request line and reads
// one reply line. delivered reports whether the request reached the server in full.
func tryPipe(command string, value any) (map[string]any, bool, error) {
	out, _, delivered, err := defaultClient.tryRoundTrip(`\\.\pipe\`+pipeName(), command, value)
	return out, delivered, err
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

var (
	executablePath   = os.Executable
	startIslandFn    = startIsland
	releaseProcessFn = func(p *os.Process) error {
		if p == nil {
			return nil
		}
		return p.Release()
	}
)

func spawnIsland(data string) error {
	exe, err := executablePath()
	if err == nil {
		if dir := parentDir(exe); dir != "" {
			candidate := dir + `\LyricIsland.exe`
			if _, err := os.Stat(candidate); err == nil {
				return startIslandFn(candidate, data)
			}
		}
	}
	// Dev-tree fallback. The shipped layout keeps Center.exe beside LyricIsland.exe
	// (checked first), but running from Go\settings-center the island lives under
	// DOTISLE_MODULE_DIR (Rust\target\release), which the e2e tooling always sets.
	if dir := strings.TrimSpace(os.Getenv("DOTISLE_MODULE_DIR")); dir != "" {
		candidate := dir + `\LyricIsland.exe`
		if _, err := os.Stat(candidate); err == nil {
			return startIslandFn(candidate, data)
		}
	}
	return diagnostics.NewKeyError("err.island.binary_missing")
}

func startIsland(path, data string) error {
	cmd := exec.Command(path, "--from-settings", "--data-dir", data)
	cmd.SysProcAttr = &syscall.SysProcAttr{CreationFlags: 0x08000000} // CREATE_NO_WINDOW
	if err := cmd.Start(); err != nil {
		return diagnostics.WrapKeyError("err.island.start_failed", err, filepath.Base(path))
	}
	// LyricIsland.exe 是独立脱离运行的子进程且未挂接标准流管道，立即释放进程句柄
	// 以避免泄漏 Windows 内核 PROCESS HANDLE 且不常驻后台 Wait goroutine。
	if cmd.Process != nil {
		_ = releaseProcessFn(cmd.Process)
	}
	return nil
}

// Wake signals the shared wake event so the state pump immediately probes the
// pipe instead of waiting for the next poll interval.
func Wake() {
	p, err := windows.UTF16PtrFromString(wakeName())
	if err != nil {
		return
	}
	h, err := windows.OpenEvent(windows.EVENT_MODIFY_STATE, false, p)
	if err != nil {
		h, err = windows.CreateEvent(nil, 0, 0, p)
		if err != nil {
			return
		}
	}
	defer windows.CloseHandle(h)
	_ = windows.SetEvent(h)
}

// Launch starts LyricIsland.exe if it is not already running and wakes the
// state pump so the control center reconnects immediately.
func Launch(data string) error {
	if !islandRunning() {
		if err := spawnIsland(data); err != nil {
			return err
		}
	}
	Wake()
	return nil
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
				if json.Unmarshal(raw, &installed) == nil && installed.DataDirectory != "" {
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
	if cerr != nil {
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

// Run connects to the island, keeps a fresh state flowing and reports packets on a
// channel until the owning island exits. Commands use Request separately from the state pump.
func Run(data string) <-chan *State {
	out := make(chan *State, 1)
	go worker(data, out)
	return out
}

func init() {
	defaultActivity.setWakeHandler(Wake)
}

type workerHooks struct {
	requestRaw             func(command string, value any) (map[string]any, json.RawMessage, error)
	openWake               func() windows.Handle
	openOwnerProcess       func(pid uint32) (windows.Handle, error)
	closeHandle            func(h windows.Handle) error
	waitForMultipleObjects func(handles []windows.Handle, waitAll bool, waitMilliseconds uint32) (uint32, error)
	waitForSingleObject    func(handle windows.Handle, waitMilliseconds uint32) (uint32, error)
	sleep                  func(d time.Duration)
	activity               func() PollActivity
}

func defaultWorkerHooks() workerHooks {
	return workerHooks{
		requestRaw: requestRaw,
		openWake:   openWake,
		openOwnerProcess: func(pid uint32) (windows.Handle, error) {
			return windows.OpenProcess(windows.SYNCHRONIZE, false, pid)
		},
		closeHandle:            windows.CloseHandle,
		waitForMultipleObjects: windows.WaitForMultipleObjects,
		waitForSingleObject:    windows.WaitForSingleObject,
		sleep:                  time.Sleep,
		activity:               CurrentActivity,
	}
}

func delayMillis(delay time.Duration) uint32 {
	if delay <= 0 {
		return 0
	}
	ms := delay / time.Millisecond
	if ms <= 0 {
		return 1
	}
	return uint32(ms)
}

// syncOwnerHandle acquires a single SYNCHRONIZE handle for pid when pid is
// first learned or changes, closing any previous handle first.
func syncOwnerHandle(pid uint32, ownerPID *uint32, ownerHandle *windows.Handle, hooks workerHooks) bool {
	if pid == 0 {
		return true
	}
	if *ownerHandle != 0 && *ownerPID == pid {
		return true
	}
	if *ownerHandle != 0 {
		_ = hooks.closeHandle(*ownerHandle)
		*ownerHandle = 0
		*ownerPID = 0
	}
	h, err := hooks.openOwnerProcess(pid)
	if err != nil || h == 0 {
		return false
	}
	*ownerHandle = h
	*ownerPID = pid
	return true
}

// waitForNextPoll blocks on [ownerHandle, wakeHandle] (or whichever subset is
// available) up to delay, returning true immediately if ownerHandle signals.
func waitForNextPoll(ownerHandle, wakeHandle windows.Handle, delay time.Duration, hooks workerHooks) bool {
	ms := delayMillis(delay)
	fallbackSleep := func() {
		d := delay
		if d > 200*time.Millisecond {
			d = 200 * time.Millisecond
		}
		if d > 0 {
			hooks.sleep(d)
		}
	}
	switch {
	case ownerHandle != 0 && wakeHandle != 0:
		status, err := hooks.waitForMultipleObjects([]windows.Handle{ownerHandle, wakeHandle}, false, ms)
		if err == nil && status == windows.WAIT_OBJECT_0 {
			return true
		}
		if err != nil {
			fallbackSleep()
		}
		return false
	case ownerHandle != 0:
		status, err := hooks.waitForSingleObject(ownerHandle, ms)
		if err == nil && status == windows.WAIT_OBJECT_0 {
			return true
		}
		if err != nil {
			fallbackSleep()
		}
		return false
	case wakeHandle != 0:
		if _, err := hooks.waitForSingleObject(wakeHandle, ms); err != nil {
			fallbackSleep()
		}
		return false
	default:
		hooks.sleep(delay)
		return false
	}
}

func worker(data string, out chan<- *State) {
	defer close(out)
	PumpTrace("worker start data=%s", data)
	// Connect immediately. A missing island is started once, exactly like remote.rs.
	var launchErr string
	lastError := ""
	initial, err := request("state", nil)
	if err != nil {
		PumpTrace("initial state err=%v running=%v", err, islandRunning())
		if islandRunning() {
			deadline := time.Now().Add(5 * time.Second)
			for time.Now().Before(deadline) {
				if initial, err = request("state", nil); err == nil {
					break
				}
				time.Sleep(150 * time.Millisecond)
			}
		} else {
			if spawnErr := spawnIsland(data); spawnErr != nil {
				PumpTrace("spawn island err=%v", spawnErr)
				launchErr = spawnErr.Error()
				lastError = launchErr
				out <- &State{Err: launchErr}
			}
		}
	}
	pid := decode(initial, nil).ProcessID
	pumpLoop(data, pid, launchErr, lastError, out, defaultWorkerHooks())
}

func pumpLoop(data string, initialPID uint32, launchErr, lastError string, out chan<- *State, hooks workerHooks) {
	wake := hooks.openWake()
	defer func() {
		if wake != 0 {
			_ = hooks.closeHandle(wake)
		}
	}()
	var ownerPID uint32
	var ownerHandle windows.Handle
	defer func() {
		if ownerHandle != 0 {
			_ = hooks.closeHandle(ownerHandle)
		}
	}()
	pid := initialPID
	if pid != 0 && !syncOwnerHandle(pid, &ownerPID, &ownerHandle, hooks) {
		PumpTrace("island pid %d already exited before loop; stopping", pid)
		out <- &State{Exited: true}
		return
	}
	tracker := pollTracker{activityFn: hooks.activity}
	for {
		emit, state, delay, unchanged, err := tracker.step(hooks.requestRaw)
		if err != nil {
			PumpTrace("state err=%v", err)
			errMsg := err.Error()
			var ke *diagnostics.KeyedError
			if launchErr != "" && errors.As(err, &ke) && ke.Key == errPipeTimeoutKey {
				errMsg = launchErr
			}
			if lastError != errMsg {
				out <- &State{Err: errMsg}
			}
			lastError = errMsg
		} else {
			if wake == 0 {
				wake = hooks.openWake()
			}
			if !unchanged {
				s := decode(state, nil)
				if pid != 0 && s.ProcessID != pid {
					out <- &State{Exited: true}
					return
				}
				pid = s.ProcessID
				if pid != 0 && !syncOwnerHandle(pid, &ownerPID, &ownerHandle, hooks) {
					PumpTrace("island pid %d exited before handle open; stopping", pid)
					out <- &State{Exited: true}
					return
				}
				if dir, _ := state["dataDirectory"].(string); dir != "" && !SameDataDir(dir, data) {
					PumpTrace("island data %q does not match center %q; stopping", dir, data)
					out <- &State{Err: i18n.T("err.island.instance_mismatch"), Exited: true}
					return
				}
				mm, _ := state["moduleManagement"].(map[string]any)
				PumpTrace("state ok pid=%d phase=%v", pid, mm["phase"])
				if emit != nil {
					out <- emit
				}
				lastError, launchErr = "", ""
			} else if emit != nil {
				out <- emit
				lastError, launchErr = "", ""
			}
		}
		// Lyric frames, commands, and owner process exit wake immediately via
		// WaitForMultipleObjects without per-cycle OpenProcess calls.
		if waitForNextPoll(ownerHandle, wake, delay, hooks) {
			PumpTrace("island pid %d exited; stopping owned center and desktop host", pid)
			out <- &State{Exited: true}
			return
		}
	}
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

// Request exposes a one-shot command for callers outside the worker loop.
var commandMu sync.Mutex

func Request(command string, value any) (map[string]any, error) {
	commandMu.Lock()
	defer commandMu.Unlock()
	return request(command, value)
}
