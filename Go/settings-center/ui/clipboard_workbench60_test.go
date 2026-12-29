package ui

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestClipboardThumbCacheLRUEviction(t *testing.T) {
	cache := newClipThumbCache(2)
	b1 := &ui.Bitmap{}
	b2 := &ui.Bitmap{}
	b3 := &ui.Bitmap{}

	cache.put("k1", b1)
	cache.put("k2", b2)
	if cache.len() != 2 {
		t.Fatalf("expected cache len 2, got %d", cache.len())
	}
	// 访问 k1 使其成为 MRU，插入 k3 应淘汰 k2
	if got, ok := cache.get("k1"); !ok || got != b1 {
		t.Fatalf("expected k1 hit")
	}
	cache.put("k3", b3)
	if cache.len() != 2 {
		t.Fatalf("expected cache len capped at 2, got %d", cache.len())
	}
	if _, ok := cache.get("k2"); ok {
		t.Fatalf("expected k2 to be evicted by LRU")
	}
	if got, ok := cache.get("k1"); !ok || got != b1 {
		t.Fatalf("expected k1 retained after LRU eviction")
	}
	if got, ok := cache.get("k3"); !ok || got != b3 {
		t.Fatalf("expected k3 present")
	}
}

func TestClipboardThumbDecodeAndMainThreadBitmapCreation(t *testing.T) {
	globalClipThumbCache.clear()
	defer globalClipThumbCache.clear()

	tmpDir := t.TempDir()
	imgDir := filepath.Join(tmpDir, "clipboard_images")
	if err := os.MkdirAll(imgDir, 0o755); err != nil {
		t.Fatalf("mkdir failed: %v", err)
	}
	imgPath := filepath.Join(imgDir, "sample.png")
	src := image.NewRGBA(image.Rect(0, 0, 240, 160))
	for y := 0; y < 160; y++ {
		for x := 0; x < 240; x++ {
			src.SetRGBA(x, y, color.RGBA{R: 40, G: 120, B: 220, A: 255})
		}
	}
	f, err := os.Create(imgPath)
	if err != nil {
		t.Fatalf("create sample png: %v", err)
	}
	if err := png.Encode(f, src); err != nil {
		f.Close()
		t.Fatalf("encode sample png: %v", err)
	}
	f.Close()

	var onMainCalled atomic.Bool
	var bitmapCreatedOnMain atomic.Bool
	done := make(chan struct{}, 1)

	origNewBitmap := clipThumbNewBitmap
	defer func() { clipThumbNewBitmap = origNewBitmap }()
	clipThumbNewBitmap = func(img image.Image) *ui.Bitmap {
		if onMainCalled.Load() {
			bitmapCreatedOnMain.Store(true)
		}
		if img.Bounds().Dx() > clipThumbMaxWidth || img.Bounds().Dy() > clipThumbMaxHeight {
			t.Errorf("thumbnail exceeds max bounds: %v", img.Bounds())
		}
		return &ui.Bitmap{}
	}

	app := &App{
		Data: tmpDir,
		onApplyAsync: func(fn func()) {
			onMainCalled.Store(true)
			fn()
			select {
			case done <- struct{}{}:
			default:
			}
		},
	}

	if bmp := app.clipboardThumbnailBitmap("clipboard_images/sample.png", "hash1"); bmp != nil {
		t.Fatalf("expected first call to schedule async decode and return nil")
	}

	select {
	case <-done:
	case <-time.After(3 * time.Second):
		t.Fatalf("timed out waiting for async thumbnail decode")
	}

	if !bitmapCreatedOnMain.Load() {
		t.Fatalf("expected ui.NewBitmap to be invoked strictly inside main-thread callback")
	}
	if bmp := app.clipboardThumbnailBitmap("clipboard_images/sample.png", "hash1"); bmp == nil {
		t.Fatalf("expected cached thumbnail bitmap on second call")
	}
	// 路径穿越必须被拒绝
	if resolved := app.resolveClipboardImagePath("../secret.png"); resolved != "" {
		t.Fatalf("expected traversal path rejected, got %q", resolved)
	}
	if resolved := app.resolveClipboardImagePath(imgPath); resolved != "" {
		t.Fatalf("剪贴板缓存应只接受相对路径，实际为 %q", resolved)
	}
}

func TestClipboardLongTextExpandAndWrap(t *testing.T) {
	if isLongClipboardText("短文本") {
		t.Fatalf("short single-line text should not be marked expandable")
	}
	multi := "第一行内容\n第二行内容\n第三行内容"
	if !isLongClipboardText(multi) {
		t.Fatalf("multiline text should be expandable")
	}
	longOneLine := strings.Repeat("点屿剪贴板测试", 16)
	if !isLongClipboardText(longOneLine) {
		t.Fatalf("long single-line text should be expandable")
	}
	lines := wrapClipboardFullLines(longOneLine, 260, 10)
	if len(lines) < 2 {
		t.Fatalf("expected long text to wrap into multiple lines, got %d", len(lines))
	}

	app := &App{}
	if app.isClipboardItemExpanded("cb-1") {
		t.Fatalf("item should start collapsed")
	}
	if !app.toggleClipboardItemExpanded("cb-1") || !app.isClipboardItemExpanded("cb-1") {
		t.Fatalf("toggle should expand cb-1")
	}
	if app.toggleClipboardItemExpanded("cb-1") || app.isClipboardItemExpanded("cb-1") {
		t.Fatalf("second toggle should collapse cb-1")
	}
}
