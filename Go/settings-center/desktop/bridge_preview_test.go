//go:build windows

package desktop

import (
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"sync"
	"testing"
	"unsafe"
)

func requireDesktopDLL(t *testing.T) {
	t.Helper()
	if os.Getenv("DOTISLE_DESKTOP_DLL") == "" {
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
}

func makePreviewPayload(id, kind, size, material string, seq int) map[string]any {
	return map[string]any{
		"snapshot": map[string]any{
			"widgetSystemEnabled": true,
			"settings": map[string]any{
				"WeatherCity": "Shanghai",
			},
			"systemMetrics": map[string]any{
				"cpuPercent":    20 + seq%50,
				"memoryPercent": 55,
				"gpuPercent":    28,
				"rxKiB":         128,
				"txKiB":         64,
			},
			"weather": map[string]any{
				"city":      "Shanghai",
				"temp":      23,
				"condition": "Sunny",
				"high":      26,
				"low":       18,
			},
			"todos": []map[string]any{
				{"id": "t1", "title": "Verify desktop preview COM lifecycle", "done": false},
			},
			"widgetData": map[string]any{
				id: map[string]any{
					"cpu":  20 + seq%50,
					"mem":  55,
					"note": fmt.Sprintf("round-%d", seq),
				},
			},
		},
		"placement": map[string]any{
			"id":       id,
			"kind":     kind,
			"size":     size,
			"material": material,
			"opacity":  0.95,
			"config": map[string]any{
				"showSeconds": true,
				"accent":      "blue",
				"round":       seq,
			},
		},
	}
}

// TestDesktopPreviewFromFreshOSThreads 验证从全新未初始化 COM 的后台 goroutine
// 顺序调用 desktop.Preview 渲染完整填充的 snapshot/placement/config/widgetData 载荷时，
// 不会抛出 CO_E_NOTINITIALIZED 或在 WinRT 析构期触发访问冲突。
func TestDesktopPreviewFromFreshOSThreads(t *testing.T) {
	requireDesktopDLL(t)

	cases := []struct {
		id, kind, size, material string
	}{
		{"w-clock", "clock", "small", "solidDark"},
		{"w-sys", "systemPro", "medium", "solidLight"},
		{"w-weather", "weather", "medium", "solidDark"},
		{"w-todos", "todos", "medium", "solidLight"},
		{"w-quota", "aiQuota", "medium", "solidDark"},
		{"w-focus", "focus", "small", "solidLight"},
	}

	errCh := make(chan error, 1)
	go func() {
		// 使用独立后台 goroutine 模拟设置中心异步加载预览的场景（未预先初始化 COM）。
		for round := 0; round < 3; round++ {
			for _, tc := range cases {
				img, err := Preview(makePreviewPayload(tc.id, tc.kind, tc.size, tc.material, round))
				if err != nil {
					errCh <- fmt.Errorf("round %d kind=%s material=%s Preview failed: %w", round, tc.kind, tc.material, err)
					return
				}
				b := img.Bounds()
				if b.Dx() <= 0 || b.Dy() <= 0 {
					errCh <- fmt.Errorf("round %d kind=%s invalid image bounds: %v", round, tc.kind, b)
					return
				}
			}
		}
		errCh <- nil
	}()
	if err := <-errCh; err != nil {
		t.Fatal(err)
	}
}

// TestDesktopPreviewConcurrentGoroutines 验证并发后台 goroutine 多轮调用 desktop.Preview 的稳定性。
func TestDesktopPreviewConcurrentGoroutines(t *testing.T) {
	requireDesktopDLL(t)

	const workers = 6
	const rounds = 5

	var wg sync.WaitGroup
	errCh := make(chan error, workers*rounds)
	for w := 0; w < workers; w++ {
		wg.Add(1)
		go func(workerID int) {
			defer wg.Done()
			for r := 0; r < rounds; r++ {
				mat := "solidDark"
				if (workerID+r)%2 == 1 {
					mat = "solidLight"
				}
				kind := "systemPro"
				if workerID%2 == 1 {
					kind = "weather"
				}
				img, err := Preview(makePreviewPayload("w-conc", kind, "medium", mat, workerID*100+r))
				if err != nil {
					errCh <- fmt.Errorf("worker=%d round=%d Preview failed: %w", workerID, r, err)
					return
				}
				if b := img.Bounds(); b.Dx() <= 0 || b.Dy() <= 0 {
					errCh <- fmt.Errorf("worker=%d round=%d invalid bounds: %v", workerID, r, b)
					return
				}
			}
		}(w)
	}
	wg.Wait()
	close(errCh)
	for err := range errCh {
		t.Fatal(err)
	}
}

// TestDesktopPreviewInvalidJSONReturnsError 验证非法/畸形 JSON 输入严格返回错误码，绝不返回伪造 PNG。
func TestDesktopPreviewInvalidJSONReturnsError(t *testing.T) {
	requireDesktopDLL(t)

	preview, err := library.dll.FindProc("dotisle_desktop_preview")
	if err != nil {
		t.Fatalf("FindProc dotisle_desktop_preview: %v", err)
	}

	raw := []byte("{malformed-json")
	out := make([]byte, 1024*1024)
	runtime.LockOSThread()
	n, _, _ := preview.Call(uintptr(unsafe.Pointer(&raw[0])), uintptr(len(raw)), uintptr(unsafe.Pointer(&out[0])), uintptr(len(out)))
	runtime.UnlockOSThread()
	runtime.KeepAlive(raw)
	if int(n) > 0 {
		t.Fatalf("expected negative error code for malformed JSON, got %d bytes", int(n))
	}
}
