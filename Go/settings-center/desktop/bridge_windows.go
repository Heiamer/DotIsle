//go:build windows

// Package desktop bridges snapshots to the desktop renderer's versioned C ABI.
package desktop

import (
	"bufio"
	"bytes"
	"dotisle/settings/applog"
	"dotisle/settings/diagnostics"
	"dotisle/settings/island"
	"encoding/json"
	"errors"
	"fmt"
	"golang.org/x/sys/windows"
	"image"
	"image/png"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"sync"
	"syscall"
	"time"
	"unsafe"
)

var library struct {
	sync.Mutex
	dll                                 *windows.DLL
	run, snapshot, stop, layout, verify *windows.Proc
}

func load() error {
	library.Lock()
	defer library.Unlock()
	if library.dll != nil {
		return nil
	}
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	path := os.Getenv("DOTISLE_DESKTOP_DLL")
	if path == "" {
		path = filepath.Join(filepath.Dir(exe), "dotisle_desktop.dll")
	}
	dll, err := windows.LoadDLL(path)
	if err != nil {
		return diagnostics.WrapKeyError("err.desktop.dll_load_failed", err)
	}
	abi, err := dll.FindProc("dotisle_desktop_abi")
	if err != nil {
		dll.Release()
		return err
	}
	version, _, _ := abi.Call()
	if version != 1 {
		dll.Release()
		return diagnostics.NewKeyError("err.desktop.abi_mismatch", version)
	}
	procs := make([]*windows.Proc, 5)
	for i, name := range []string{"dotisle_desktop_run", "dotisle_desktop_snapshot", "dotisle_desktop_stop", "dotisle_desktop_layout", "dotisle_desktop_verify"} {
		procs[i], err = dll.FindProc(name)
		if err != nil {
			dll.Release()
			return err
		}
	}
	library.dll = dll
	library.run, library.snapshot, library.stop, library.layout = procs[0], procs[1], procs[2], procs[3]
	library.verify = procs[4]
	return nil
}

// Grid describes a content viewport with equal-width columns in logical units.
type Grid struct {
	Width, Height, Left, Right, Top, Bottom, Gap float32
	Columns                                      uint32
}

type Bounds struct{ X, Width, Y, Height float32 }

var nativeGrid = sync.OnceValue(func() *windows.Proc {
	if load() != nil {
		return nil
	}
	proc, _ := library.dll.FindProc("dotisle_surface_grid_v1")
	return proc
})

// Resolve returns the first column and the clipped content height. Older
// desktop DLLs can still open the center using the same equal-column rule.
func (g Grid) Resolve() Bounds {
	count := max(g.Columns, 1)
	if proc := nativeGrid(); proc != nil {
		input := [8]float32{g.Width, g.Left, g.Right, g.Gap, g.Height, g.Top, g.Bottom, 0}
		var result Bounds
		ok, _, _ := proc.Call(uintptr(unsafe.Pointer(&input)), uintptr(count), uintptr(unsafe.Pointer(&result)))
		runtime.KeepAlive(input)
		if ok != 0 {
			return result
		}
	}
	width := max(0, g.Width-g.Left-g.Right-float32(count-1)*g.Gap) / float32(count)
	return Bounds{min(g.Left, g.Width), width, min(g.Top, g.Height), max(0, g.Height-g.Top-g.Bottom)}
}

// Preview draws a single library entry through the desktop card renderer.
func Preview(value any) (image.Image, error) {
	if err := load(); err != nil {
		return nil, err
	}
	preview, err := library.dll.FindProc("dotisle_desktop_preview")
	if err != nil {
		return nil, err
	}
	raw, err := json.Marshal(value)
	if err != nil {
		return nil, err
	}
	out := make([]byte, 1024*1024)
	n, _, _ := preview.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)), uintptr(unsafe.Pointer(&out[0])), uintptr(len(out)))
	runtime.KeepAlive(raw)
	if int(n) <= 0 || n > uintptr(len(out)) {
		return nil, diagnostics.NewKeyError("err.desktop.preview_unavailable")
	}
	return png.Decode(bytes.NewReader(out[:n]))
}

type Host struct {
	mu             sync.Mutex
	data           string
	worker         *hostProcess
	supervisor     *Supervisor
	OnCommandError func(command, detail string)
}

const hostCommandQueueSize = 64

type hostCommand struct {
	Command string
	Value   map[string]any
}

type hostProcess struct {
	process   *os.Process
	input     *os.File
	updates   chan []byte
	commands  chan hostCommand
	stop      chan struct{}
	done      chan error
	closeOnce sync.Once
}

func (w *hostProcess) closeInput() {
	if w == nil {
		return
	}
	w.closeOnce.Do(func() {
		if w.stop != nil {
			close(w.stop)
		}
		if w.updates != nil {
			close(w.updates)
		}
		if w.input != nil {
			_ = w.input.Close()
		}
	})
}

const HostFlag = "desktop-widget-host"

func New(data string) *Host {
	return &Host{
		data:       data,
		supervisor: NewSupervisor(data),
	}
}

func (h *Host) supLocked() *Supervisor {
	if h.supervisor == nil {
		h.supervisor = NewSupervisor(h.data)
	}
	return h.supervisor
}

func (h *Host) sup() *Supervisor {
	h.mu.Lock()
	defer h.mu.Unlock()
	return h.supLocked()
}

// Status returns the current health, backoff, and circuit-breaker state of the
// desktop widget host.
func (h *Host) Status() HostStatus {
	return h.sup().Status()
}

// Retry clears a tripped circuit breaker and any pending backoff delay so the
// next Apply immediately restarts the desktop widget host.
func (h *Host) Retry() {
	h.sup().Retry()
}

// Its winit event loop can only be created once per process. A dedicated owner
// lets the center discard every widget window and rendering resource on disable,
// while music layout editing in the center remains usable.
func (h *Host) Apply(state map[string]any) error {
	settings, _ := state["settings"].(map[string]any)
	items, _ := state["desktopWidgets"].([]any)
	if settings["WidgetSystemEnabled"] == false || len(items) == 0 {
		h.Stop()
		h.sup().OnDisabled()
		return nil
	}
	now := time.Now()
	h.mu.Lock()
	sup := h.supLocked()
	if h.worker != nil {
		select {
		case err := <-h.worker.done:
			h.closeWorkerLocked()
			h.mu.Unlock()
			exitErr := diagnostics.WrapKeyError("err.desktop.host_exited", err)
			tripped, _ := sup.OnFailure(now, exitErr.Raw())
			if tripped {
				return diagnostics.WrapKeyError("err.desktop.host_crash_paused", err)
			}
			return exitErr
		default:
			sup.OnHealthyTick(now)
		}
	} else {
		if sup.ShouldWait(now) {
			h.mu.Unlock()
			return nil
		}
		if err := h.startLocked(); err != nil {
			h.mu.Unlock()
			tripped, _ := sup.OnFailure(now, err.Error())
			if tripped {
				return diagnostics.WrapKeyError("err.desktop.host_start_paused", err)
			}
			return err
		}
		sup.OnStarted(now)
	}
	// A slow renderer must not block the center or queue obsolete snapshots.
	// Only forward fields consumed by the native cards. The full center snapshot
	// includes artwork, history and unrelated configuration on every music tick.
	snapshot := ProjectSnapshot(state)
	raw, err := json.Marshal(snapshot)
	if err != nil {
		h.mu.Unlock()
		return err
	}
	raw = append(raw, '\n')
	updates := h.worker.updates
	select {
	case updates <- raw:
	default:
		select {
		case <-updates:
		default:
		}
		select {
		case updates <- raw:
		default:
		}
	}
	h.mu.Unlock()
	return nil
}

func consumeHostOutput(
	output io.Reader,
	commands chan<- hostCommand,
	stop <-chan struct{},
	stderrOut io.Writer,
) {
	if output == nil {
		return
	}
	reader := bufio.NewReader(output)
	for {
		line, err := reader.ReadBytes('\n')
		trimmed := bytes.TrimSpace(line)
		if len(trimmed) > 0 {
			var request hostCommand
			if unmarshalErr := json.Unmarshal(trimmed, &request); unmarshalErr != nil {
				if stderrOut != nil {
					fmt.Fprintf(stderrOut, "桌面组件宿主输出 JSON 解析失败: %v\n", unmarshalErr)
				}
			} else if commands != nil {
				select {
				case <-stop:
				case commands <- request:
				default:
					if stderrOut != nil {
						fmt.Fprintf(stderrOut, "桌面组件命令队列已满，丢弃命令: %s\n", request.Command)
					}
				}
			}
		}
		if err != nil {
			if !errors.Is(err, io.EOF) && stderrOut != nil {
				fmt.Fprintf(stderrOut, "桌面组件宿主输出读取结束: %v\n", err)
			}
			return
		}
	}
}

func dispatchHostCommands(
	commands <-chan hostCommand,
	stop <-chan struct{},
	invoke func(string, map[string]any) (map[string]any, error),
	stderrOut io.Writer,
	onError func(command, detail string),
) {
	var wrappedOnError func(command, detail string)
	if onError != nil {
		wrappedOnError = func(command, detail string) {
			select {
			case <-stop:
				return
			default:
			}
			onError(command, detail)
		}
	}
	for {
		select {
		case <-stop:
			return
		case req, ok := <-commands:
			if !ok {
				return
			}
			select {
			case <-stop:
				return
			default:
			}
			RouteWidgetCommandWithCallback(
				req.Command,
				req.Value,
				invoke,
				stderrOut,
				wrappedOnError,
			)
		}
	}
}

func (h *Host) startLocked() error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	read, write, err := os.Pipe()
	if err != nil {
		return err
	}
	defer read.Close()
	cmd := exec.Command(exe, "--"+HostFlag, "--data-dir", h.data)
	cmd.Stdin = read
	// 落盘宿主 stderr 到数据目录轮转日志（logs/desktop-host.log），重启时不截断历史崩溃堆栈；
	// Go 标准库在 Windows 上会自动只继承 Stdio 句柄，勿重复填入 AdditionalInheritedHandles
	if f, err := applog.OpenSessionLog(h.data, "desktop-host.log", applog.DefaultMaxBytes, applog.DefaultMaxBackups); err == nil {
		cmd.Stderr = f
		defer f.Close()
	}
	cmd.SysProcAttr = &syscall.SysProcAttr{HideWindow: true}
	output, err := cmd.StdoutPipe()
	if err != nil {
		write.Close()
		return err
	}
	if err := cmd.Start(); err != nil {
		output.Close()
		write.Close()
		return diagnostics.WrapKeyError("err.desktop.host_start_failed", err)
	}
	worker := &hostProcess{
		process:  cmd.Process,
		input:    write,
		updates:  make(chan []byte, 1),
		commands: make(chan hostCommand, hostCommandQueueSize),
		stop:     make(chan struct{}),
		done:     make(chan error, 1),
	}
	h.worker = worker
	onCommandError := h.OnCommandError
	go func() {
		consumeHostOutput(output, worker.commands, worker.stop, os.Stderr)
		close(worker.commands)
		worker.done <- cmd.Wait()
	}()
	go dispatchHostCommands(
		worker.commands,
		worker.stop,
		func(command string, value map[string]any) (map[string]any, error) {
			return island.Request(command, value)
		},
		os.Stderr,
		onCommandError,
	)
	go func() {
		defer write.Close()
		for raw := range worker.updates {
			if _, err := write.Write(raw); err != nil {
				return
			}
		}
	}()
	return nil
}

func (h *Host) closeWorkerLocked() {
	if h.worker == nil {
		return
	}
	h.worker.closeInput()
	h.worker = nil
}

func (h *Host) Stop() {
	h.mu.Lock()
	worker := h.worker
	h.worker = nil
	if worker != nil {
		worker.closeInput()
	}
	h.supLocked().OnStopped()
	h.mu.Unlock()

	if worker != nil {
		// Termination and join release the dedicated renderer even if a frame
		// is in progress. Placement writes are owned by the native main process.
		if worker.process != nil {
			_ = worker.process.Kill()
		}
		if worker.done != nil {
			<-worker.done
		}
	}
}

// RunHost runs in the dedicated child. EOF also stops it if its center exits
// without running deferred cleanup (for example during an update).
func RunHost(data string) error {
	dec := json.NewDecoder(os.Stdin)
	var first json.RawMessage
	if err := dec.Decode(&first); err != nil {
		return err
	}
	// The menu can run a nested message loop while the center is shutting down.
	// Monitor the original island handle independently of snapshot delivery.
	var owner struct {
		ProcessID uint32 `json:"processId"`
	}
	if err := json.Unmarshal(first, &owner); err != nil {
		return err
	}
	if owner.ProcessID != 0 {
		handle, err := windows.OpenProcess(windows.SYNCHRONIZE, false, owner.ProcessID)
		if err != nil {
			return err
		}
		go func() {
			status, err := windows.WaitForSingleObject(handle, windows.INFINITE)
			windows.CloseHandle(handle)
			if err == nil && status == windows.WAIT_OBJECT_0 {
				os.Exit(0)
			}
		}()
	}
	if err := load(); err != nil {
		return err
	}
	if err := pushSnapshot(first); err != nil {
		return err
	}
	go func() {
		defer library.stop.Call()
		for {
			var raw json.RawMessage
			if dec.Decode(&raw) != nil || pushSnapshot(raw) != nil {
				return
			}
		}
	}()
	path := []byte(data)
	if len(path) == 0 {
		return diagnostics.NewKeyError("err.desktop.data_dir_empty")
	}
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	code, _, _ := library.run.Call(uintptr(unsafe.Pointer(&path[0])), uintptr(len(path)))
	runtime.KeepAlive(path)
	if code != 0 {
		return diagnostics.NewKeyError("err.desktop.host_run_ended", code)
	}
	return nil
}

func pushSnapshot(raw []byte) error {
	if len(raw) == 0 || library.snapshot == nil {
		return diagnostics.NewKeyError("err.desktop.snapshot_sync_failed", 0)
	}
	code, _, _ := library.snapshot.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)))
	runtime.KeepAlive(raw)
	if code != 0 {
		return diagnostics.NewKeyError("err.desktop.snapshot_sync_failed", code)
	}
	return nil
}

// Layout uses the same validation and geometry as the native music island.
func Layout(value any) (map[string]any, error) {
	if err := load(); err != nil {
		return nil, err
	}
	raw, err := json.Marshal(value)
	if err != nil {
		return nil, err
	}
	out := make([]byte, 65536)
	n, _, _ := library.layout.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)), uintptr(unsafe.Pointer(&out[0])), uintptr(len(out)))
	runtime.KeepAlive(raw)
	if int(n) <= 0 || n > uintptr(len(out)) {
		return nil, diagnostics.NewKeyError("err.desktop.layout_invalid_length", int(n))
	}
	var result map[string]any
	if err = json.Unmarshal(out[:n], &result); err != nil {
		return nil, err
	}
	if message, _ := result["error"].(string); message != "" {
		return nil, fmt.Errorf("%s", message)
	}
	return result, nil
}

// Verify captures every widget kind and size with the shipped Rust renderer.
func Verify(output string) error {
	if err := load(); err != nil {
		return err
	}
	raw := []byte(output)
	if len(raw) == 0 {
		return diagnostics.NewKeyError("err.desktop.verify_dir_empty")
	}
	code, _, _ := library.verify.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)))
	runtime.KeepAlive(raw)
	if code != 0 {
		return diagnostics.NewKeyError("err.desktop.verify_failed", code)
	}
	return nil
}
