//go:build windows

// Package desktop bridges snapshots to the desktop renderer's versioned C ABI.
package desktop

import (
	"bytes"
	"context"
	"dotisle/settings/island"
	"encoding/json"
	"fmt"
	"golang.org/x/sys/windows"
	"image"
	"image/png"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"sync"
	"syscall"
	"unsafe"
)

var library struct {
	sync.Mutex
	dll                                          *windows.DLL
	run, snapshot, stop, layout, verify, preview *windows.Proc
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
		return fmt.Errorf("桌面组件模块未能加载：%w", err)
	}
	abi, err := dll.FindProc("dotisle_desktop_abi")
	if err != nil {
		dll.Release()
		return err
	}
	version, _, _ := abi.Call()
	if version != 1 {
		dll.Release()
		return fmt.Errorf("桌面组件接口版本不兼容：%d", version)
	}
	procs := make([]*windows.Proc, 6)
	for i, name := range []string{"dotisle_desktop_run", "dotisle_desktop_snapshot", "dotisle_desktop_stop", "dotisle_desktop_layout", "dotisle_desktop_verify", "dotisle_desktop_preview"} {
		procs[i], err = dll.FindProc(name)
		if err != nil {
			dll.Release()
			return err
		}
	}
	library.dll = dll
	library.run, library.snapshot, library.stop, library.layout = procs[0], procs[1], procs[2], procs[3]
	library.verify, library.preview = procs[4], procs[5]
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
	raw, err := json.Marshal(value)
	if err != nil {
		return nil, err
	}
	out := make([]byte, 1024*1024)
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	n, _, _ := library.preview.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)), uintptr(unsafe.Pointer(&out[0])), uintptr(len(out)))
	runtime.KeepAlive(raw)
	if int(n) <= 0 || n > uintptr(len(out)) {
		return nil, fmt.Errorf("桌面组件预览不可用")
	}
	return png.Decode(bytes.NewReader(out[:n]))
}

type Host struct {
	mu        sync.Mutex
	data      string
	worker    *hostProcess
	dedup     SnapshotDeduplicator
	scheduler *hostRetryScheduler
}

type hostProcess struct {
	process *os.Process
	input   *os.File
	updates chan []byte
	done    chan error
	ctx     context.Context
	cancel  context.CancelFunc
}

const HostFlag = "desktop-widget-host"

func New(data string) *Host {
	h := &Host{data: data}
	h.scheduler = newHostRetryScheduler(defaultHostRetryInitial, defaultHostRetryMax, h.retryStartAndReplay)
	return h
}

func (h *Host) ensureSchedulerLocked() *hostRetryScheduler {
	if h.scheduler == nil {
		h.scheduler = newHostRetryScheduler(defaultHostRetryInitial, defaultHostRetryMax, h.retryStartAndReplay)
	}
	return h.scheduler
}

func marshalWidgetSnapshot(state map[string]any) ([]byte, error) {
	raw, err := json.Marshal(BuildWidgetSnapshot(state))
	if err != nil {
		return nil, err
	}
	return append(raw, '\n'), nil
}

func pushWorkerRaw(worker *hostProcess, raw []byte) {
	if worker == nil || len(raw) == 0 {
		return
	}
	updates := worker.updates
	select {
	case updates <- raw:
	default:
		select {
		case <-updates:
		default:
		}
		updates <- raw
	}
}

func (h *Host) retryStartAndReplay(raw []byte) error {
	h.mu.Lock()
	defer h.mu.Unlock()
	sched := h.ensureSchedulerLocked()
	if !sched.IsEnabled() {
		return nil
	}
	if h.worker != nil {
		select {
		case <-h.worker.done:
			h.closeWorker()
		default:
			return nil
		}
	}
	if err := h.start(); err != nil {
		return err
	}
	pushWorkerRaw(h.worker, raw)
	return nil
}

// Its winit event loop can only be created once per process. A dedicated owner
// lets the center discard every widget window and rendering resource on disable,
// while music layout editing in the center remains usable.
func (h *Host) Apply(state map[string]any) error {
	h.mu.Lock()
	sched := h.ensureSchedulerLocked()
	settings, _ := state["settings"].(map[string]any)
	items, _ := state["desktopWidgets"].([]any)
	if settings["WidgetSystemEnabled"] == false || len(items) == 0 {
		worker := h.detachWorkerLocked(false)
		h.mu.Unlock()
		waitHostProcessExit(worker)
		return nil
	}
	defer h.mu.Unlock()
	if h.worker != nil {
		select {
		case err := <-h.worker.done:
			h.closeWorker()
			if raw, mErr := marshalWidgetSnapshot(state); mErr == nil {
				sched.UpdateSnapshot(raw)
			}
			sched.ScheduleRetry()
			return fmt.Errorf("桌面组件宿主已退出：%v", err)
		default:
		}
	} else {
		if sched.InCooldown() {
			if raw, mErr := marshalWidgetSnapshot(state); mErr == nil {
				sched.UpdateSnapshot(raw)
			}
			sched.ScheduleRetry()
			return nil
		}
		if err := h.start(); err != nil {
			if raw, mErr := marshalWidgetSnapshot(state); mErr == nil {
				sched.UpdateSnapshot(raw)
			}
			sched.ScheduleRetry()
			return err
		}
		sched.ResetBackoff()
	}
	// A slow renderer must not block the center or queue obsolete snapshots.
	// Only forward fields consumed by the native cards, and skip marshaling /
	// pipe writes whenever the normalized widget snapshot has not changed.
	raw, changed, err := h.dedup.PreparePush(state)
	if err != nil {
		return err
	}
	if !changed {
		return nil
	}
	sched.UpdateSnapshot(raw)
	pushWorkerRaw(h.worker, raw)
	return nil
}

func (h *Host) start() error {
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
	// 落盘宿主 stderr 至用户私有数据目录 Logs/desktop-host.log（含重解析点校验）；Go 标准库在 Windows 上会自动只继承 Stdio 句柄，勿重复填入 AdditionalInheritedHandles
	if f, err := openDesktopHostLogFile(h.data); err == nil {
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
		return fmt.Errorf("无法启动桌面组件宿主：%w", err)
	}
	workerCtx, workerCancel := context.WithCancel(context.Background())
	worker := &hostProcess{
		process: cmd.Process,
		input:   write,
		updates: make(chan []byte, 1),
		done:    make(chan error, 1),
		ctx:     workerCtx,
		cancel:  workerCancel,
	}
	h.worker = worker
	h.dedup.Reset()
	go func() {
		decoder := json.NewDecoder(output)
		for {
			var request struct {
				Command string
				Value   map[string]any
			}
			if decoder.Decode(&request) != nil {
				break
			}
			switch request.Command {
			case "widgetUpdate", "widgetRemove", "widgetPeekToggle", "pluginActionInvoke", "settings", "todoComplete", "todoSave", "hydrationRecord", "timerCreate", "timerAction", "weatherRefresh", "widgetVolume", "media", "aiSessionRespond", "aiSessionFocus", "shelfAdd", "systemToggle":
				reply, err := island.RequestContext(worker.ctx, request.Command, request.Value)
				if err != nil || reply["success"] != true {
					if worker.ctx.Err() == nil {
						fmt.Fprintln(os.Stderr, "桌面组件操作失败", request.Command, err, reply["message"])
					}
				}
			}
		}
		worker.done <- cmd.Wait()
		h.onWorkerExited(worker)
	}()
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

func (h *Host) onWorkerExited(worker *hostProcess) {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.worker != worker {
		return
	}
	h.closeWorker()
	if h.scheduler != nil && h.scheduler.IsEnabled() {
		h.scheduler.ScheduleRetry()
	}
}

func (h *Host) closeWorker() {
	if h.worker == nil {
		return
	}
	if h.worker.cancel != nil {
		h.worker.cancel()
	}
	close(h.worker.updates)
	h.worker.input.Close()
	h.worker = nil
	h.dedup.Reset()
}

func (h *Host) detachWorkerLocked(stopScheduler bool) *hostProcess {
	if h.scheduler != nil {
		if stopScheduler {
			h.scheduler.Stop()
		} else {
			h.scheduler.Clear()
		}
	}
	worker := h.worker
	if worker != nil {
		// Close stdin and cancel in-flight pipe requests under lock first so RunHost
		// exits dotisle_desktop_run cleanly via EOF -> dotisle_desktop_stop().
		h.closeWorker()
	}
	h.dedup.Reset()
	return worker
}

func waitHostProcessExit(worker *hostProcess) {
	if worker == nil {
		return
	}
	var killFn func()
	if worker.process != nil {
		killFn = func() {
			_ = worker.process.Kill()
		}
	}
	waitWorkerShutdown(worker.done, killFn, defaultWorkerGraceTimeout, defaultWorkerKillTimeout)
}

func (h *Host) Stop() {
	h.mu.Lock()
	worker := h.detachWorkerLocked(true)
	h.mu.Unlock()
	waitHostProcessExit(worker)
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
		return fmt.Errorf("桌面组件数据目录为空")
	}
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	code, _, _ := library.run.Call(uintptr(unsafe.Pointer(&path[0])), uintptr(len(path)))
	runtime.KeepAlive(path)
	if code != 0 {
		return fmt.Errorf("桌面组件运行已结束（代码 %d）", code)
	}
	return nil
}

func pushSnapshot(raw []byte) error {
	code, _, _ := library.snapshot.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)))
	runtime.KeepAlive(raw)
	if code != 0 {
		return fmt.Errorf("桌面组件状态同步失败：%d", code)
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
		return nil, fmt.Errorf("布局接口返回无效长度：%d", int(n))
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
		return fmt.Errorf("验收输出目录为空")
	}
	code, _, _ := library.verify.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)))
	runtime.KeepAlive(raw)
	if code != 0 {
		return fmt.Errorf("桌面组件渲染验收失败：%d", code)
	}
	return nil
}
