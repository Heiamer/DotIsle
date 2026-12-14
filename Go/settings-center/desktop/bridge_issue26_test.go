//go:build windows

package desktop

import (
	"encoding/json"
	"os"
	"path/filepath"
	"runtime"
	"testing"
	"time"
	"unsafe"
)

// TestIssue26DesktopRunMultiSnapshotAndCleanShutdown 复现并验证 GitHub Issue #26：
//  1. 连续推送包含 clock/pomodoro/systemPro/weather/yearProgress 5 个组件的多帧快照，
//     确保 dotisle_desktop_snapshot 始终返回 0（不再因 void 返回垃圾 RAX=1 误触发停止）。
//  2. 优雅调用 dotisle_desktop_stop() 后，dotisle_desktop_run 必须在 CoUninitialize 之前释放全部
//     COM / WinRT 对象，彻底消除 0xC0000005 崩溃，并支持连续多轮启停。
func TestIssue26DesktopRunMultiSnapshotAndCleanShutdown(t *testing.T) {
	dllPath := os.Getenv("DOTISLE_DESKTOP_DLL")
	if dllPath == "" {
		candidate := filepath.Join("..", "..", "Cpp", "island-core", "build", "Release", "dotisle_desktop.dll")
		if _, err := os.Stat(candidate); err != nil {
			t.Skipf("dotisle_desktop.dll not built at %s: %v", candidate, err)
		}
		abs, err := filepath.Abs(candidate)
		if err != nil {
			t.Fatal(err)
		}
		t.Setenv("DOTISLE_DESKTOP_DLL", abs)
	}
	if err := load(); err != nil {
		t.Fatalf("load dotisle_desktop.dll: %v", err)
	}

	makeSnapshot := func(seq int) []byte {
		payload := map[string]any{
			"widgetSystemEnabled": true,
			"desktopWidgets": []map[string]any{
				{"id": "w1", "kind": "clock", "size": "small", "material": "solidDark", "opacity": 0.95, "x": 40, "y": 40},
				{"id": "w2", "kind": "pomodoro", "size": "medium", "material": "solidDark", "opacity": 0.95, "x": 220, "y": 40},
				{"id": "w3", "kind": "systemPro", "size": "medium", "material": "solidDark", "opacity": 0.95, "x": 40, "y": 220},
				{"id": "w4", "kind": "weather", "size": "medium", "material": "solidDark", "opacity": 0.95, "x": 220, "y": 220},
				{"id": "w5", "kind": "yearProgress", "size": "medium", "material": "solidDark", "opacity": 0.95, "x": 400, "y": 220},
			},
			"widgetData": map[string]any{
				"w3": map[string]any{"cpu": 12 + seq%30, "mem": 45 + seq%10, "gpu": 8 + seq%15},
				"w4": map[string]any{"temp": 22, "city": "Shanghai", "condition": "Sunny"},
			},
		}
		raw, err := json.Marshal(payload)
		if err != nil {
			t.Fatalf("marshal snapshot: %v", err)
		}
		return raw
	}

	dataPath := []byte(t.TempDir())
	for round := 1; round <= 3; round++ {
		if err := pushSnapshot(makeSnapshot(0)); err != nil {
			t.Fatalf("round %d initial pushSnapshot failed: %v", round, err)
		}

		runDone := make(chan uintptr, 1)
		go func() {
			runtime.LockOSThread()
			defer runtime.UnlockOSThread()
			code, _, _ := library.run.Call(uintptr(unsafe.Pointer(&dataPath[0])), uintptr(len(dataPath)))
			runtime.KeepAlive(dataPath)
			runDone <- code
		}()

		// 模拟 Center 启动后 0.05s ~ 1.0s 持续高频推送多帧快照（原 Issue #26 在第 2 帧约 0.27s 必崩）
		time.Sleep(120 * time.Millisecond)
		for i := 1; i <= 10; i++ {
			select {
			case code := <-runDone:
				t.Fatalf("round %d dotisle_desktop_run exited prematurely at frame %d with code=%d", round, i, code)
			default:
			}
			if err := pushSnapshot(makeSnapshot(i)); err != nil {
				t.Fatalf("round %d frame %d pushSnapshot failed (ABI return bug): %v", round, i, err)
			}
			time.Sleep(40 * time.Millisecond)
		}

		// 触发优雅退出，验证 CoUninitialize 不再发生 0xC0000005 崩溃
		library.stop.Call()
		select {
		case code := <-runDone:
			if code != 0 {
				t.Fatalf("round %d dotisle_desktop_run returned non-zero code=%d", round, code)
			}
		case <-time.After(5 * time.Second):
			t.Fatalf("round %d dotisle_desktop_run did not exit within 5s after stop", round)
		}
	}
}
