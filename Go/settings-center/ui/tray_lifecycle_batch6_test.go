package ui

import (
	"encoding/json"
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

func TestReleaseCenterCachesClearsClipThumbLightFieldAndGallery(t *testing.T) {
	globalClipThumbCache.clear()
	defer globalClipThumbCache.clear()

	globalClipThumbCache.put("k1", &ui.Bitmap{})
	if globalClipThumbCache.len() != 1 {
		t.Fatalf("expected 1 cached thumb, got %d", globalClipThumbCache.len())
	}

	app := &App{Data: t.TempDir()}
	app.lightField.canvas = &ui.Canvas{}
	app.lightField.hasLast = true
	app.widgetExamples = &App{State: map[string]any{"today": "2026-12-30"}}
	app.widgetLibrary = &widgetLibraryState{
		slotSigs: map[string]*ui.Signal[uint64]{
			"clock": ui.NewSignal(uint64(1)),
		},
		sched: &widgetPreviewScheduler{
			inFlight:    map[widgetPreviewKey]bool{},
			exampleDay:  "2026-12-30",
			exampleJSON: json.RawMessage(`{"today":"2026-12-30"}`),
		},
	}

	app.ReleaseCenterCaches()

	if globalClipThumbCache.len() != 0 {
		t.Fatalf("expected globalClipThumbCache cleared, got %d", globalClipThumbCache.len())
	}
	if app.lightField.canvas != nil || app.lightField.hasLast {
		t.Fatalf("expected lightField canvas=nil and hasLast=false")
	}
	if app.widgetExamples != nil {
		t.Fatalf("expected widgetExamples=nil")
	}
	if len(app.widgetLibrary.slotSigs) != 0 {
		t.Fatalf("expected widgetLibrary.slotSigs cleared, got %d", len(app.widgetLibrary.slotSigs))
	}
	if app.widgetLibrary.sched.exampleDay != "" || app.widgetLibrary.sched.exampleJSON != nil {
		t.Fatalf("expected scheduler exampleDay/exampleJSON cleared")
	}
}

func TestClipThumbCacheFailedBoundedAndHiddenNoResurrect(t *testing.T) {
	cache := newClipThumbCache(8)
	for i := 0; i < cache.failedMaxCap+50; i++ {
		cache.markFailed(filepath.Join("img", string(rune('a'+(i%26))), time.Duration(i).String()))
	}
	if cache.failedLen() > cache.failedMaxCap {
		t.Fatalf("expected failedLen <= %d, got %d", cache.failedMaxCap, cache.failedLen())
	}

	// Verify hidden center discards async clipboard thumbnail callback without building bitmap.
	dir := t.TempDir()
	imgPath := filepath.Join(dir, "clip.png")
	img := image.NewRGBA(image.Rect(0, 0, 16, 16))
	img.Set(0, 0, color.RGBA{R: 200, G: 100, B: 50, A: 255})
	f, err := os.Create(imgPath)
	if err != nil {
		t.Fatalf("create png: %v", err)
	}
	if err := png.Encode(f, img); err != nil {
		_ = f.Close()
		t.Fatalf("encode png: %v", err)
	}
	_ = f.Close()

	globalClipThumbCache.clear()
	defer globalClipThumbCache.clear()

	origNewBitmap := clipThumbNewBitmap
	defer func() { clipThumbNewBitmap = origNewBitmap }()
	var bitmapCalls atomic.Int32
	clipThumbNewBitmap = func(image.Image) *ui.Bitmap {
		bitmapCalls.Add(1)
		return &ui.Bitmap{}
	}

	app := &App{Data: dir}
	app.Win = &mygo.Window{}
	app.ShowCenter = func() {}
	app.centerVisible = false // hidden in tray

	done := make(chan struct{})
	app.onApplyAsync = func(fn func()) {
		fn()
		close(done)
	}

	_ = app.clipboardThumbnailBitmap("clip.png", "h1")
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for clipboard thumb callback")
	}
	if bitmapCalls.Load() != 0 {
		t.Fatalf("expected 0 GPU bitmap builds while hidden, got %d", bitmapCalls.Load())
	}
	if globalClipThumbCache.len() != 0 {
		t.Fatalf("expected 0 cached thumbs while hidden, got %d", globalClipThumbCache.len())
	}
}

func TestProgressPreviewHiddenNoResurrectAndCollapseHiddenView(t *testing.T) {
	app := &App{Data: t.TempDir()}
	app.Connected = true
	app.Page = PageSettings
	app.SettingsTab = 133
	app.Win = &mygo.Window{}
	app.ShowCenter = func() {}
	app.centerVisible = false

	done := make(chan struct{})
	app.onApplyAsync = func(fn func()) {
		fn()
		close(done)
	}

	key := progressPreviewKey{Width: 200, Bar: "Normal"}
	app.triggerProgressPreviewLoad(&app.progressPreview, key, time.Now(), func(progressPreviewKey) *ui.Bitmap {
		return &ui.Bitmap{}
	})
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for progress preview callback")
	}
	if app.progressPreview.bitmap != nil {
		t.Fatalf("expected progress preview bitmap not cached while hidden")
	}
	if app.progressPreview.loading {
		t.Fatalf("expected progress preview loading reset to false")
	}

	// Verify CollapseHiddenView marks dirtyWhileHidden and bumps rebuild rev.
	app.dirtyWhileHidden = false
	beforeRev := app.signals().rev.Peek()
	app.CollapseHiddenView()
	if !app.dirtyWhileHidden {
		t.Fatalf("expected dirtyWhileHidden=true after CollapseHiddenView")
	}
	if app.signals().rev.Peek() <= beforeRev {
		t.Fatalf("expected rev incremented after CollapseHiddenView")
	}
}

func TestReadBoundedRegularFileAndImportDialogReentrancy(t *testing.T) {
	dir := t.TempDir()
	// Reject oversized file (> 256 KiB for studio widget package)
	bigPath := filepath.Join(dir, "big.dotisle-widget")
	if err := os.WriteFile(bigPath, make([]byte, studioWidgetImportMaxBytes+1024), 0o644); err != nil {
		t.Fatalf("write big file: %v", err)
	}
	if _, err := readBoundedRegularFile(bigPath, studioWidgetImportMaxBytes); err == nil {
		t.Fatalf("expected oversized studio widget package to be rejected")
	}
	// Reject oversized deck (> 2 MiB)
	bigDeck := filepath.Join(dir, "big.dotisle-deck")
	if err := os.WriteFile(bigDeck, make([]byte, deckImportMaxBytes+1024), 0o644); err != nil {
		t.Fatalf("write big deck: %v", err)
	}
	if _, err := readBoundedRegularFile(bigDeck, deckImportMaxBytes); err == nil {
		t.Fatalf("expected oversized deck file to be rejected")
	}
	// Reject directory
	if _, err := readBoundedRegularFile(dir, deckImportMaxBytes); err == nil {
		t.Fatalf("expected directory to be rejected")
	}
	// Accept valid small regular file
	okPath := filepath.Join(dir, "ok.json")
	if err := os.WriteFile(okPath, []byte(`{"ok":true}`), 0o644); err != nil {
		t.Fatalf("write ok file: %v", err)
	}
	raw, err := readBoundedRegularFile(okPath, studioWidgetImportMaxBytes)
	if err != nil || string(raw) != `{"ok":true}` {
		t.Fatalf("expected valid small file read, got raw=%q err=%v", string(raw), err)
	}

	// Verify re-entrancy guard prevents concurrent modal dialogs.
	origDialog := studioOpenFileDialog
	defer func() { studioOpenFileDialog = origDialog }()
	entered := make(chan struct{})
	release := make(chan struct{})
	var openCalls atomic.Int32
	studioOpenFileDialog = func(uintptr, string, string, string) string {
		if openCalls.Add(1) == 1 {
			close(entered)
			<-release
		}
		return ""
	}
	app := &App{Data: dir}
	app.importDeckFromFile()
	<-entered
	app.importDeckFromFile()
	app.importStudioWidgetPackage()
	close(release)

	deadline := time.Now().Add(2 * time.Second)
	for app.widgetStudioState().importDialogOpen.Load() && time.Now().Before(deadline) {
		time.Sleep(10 * time.Millisecond)
	}
	if openCalls.Load() != 1 {
		t.Fatalf("expected exactly 1 modal dialog call under double-click reentrancy, got %d", openCalls.Load())
	}
}

func TestEndCenterVisitCancelsQuotaLoginAndSources(t *testing.T) {
	app := &App{Data: t.TempDir()}
	var loginCancelled atomic.Bool
	app.quotaLoginMu.Lock()
	app.quotaLoginCancel = func() { loginCancelled.Store(true) }
	app.quotaLoginMu.Unlock()

	var sourceCancelled atomic.Bool
	app.quotaSources.cancel = func() { sourceCancelled.Store(true) }

	app.EndCenterVisit()

	if !loginCancelled.Load() {
		t.Fatalf("expected EndCenterVisit to cancel in-flight quota login")
	}
	if !sourceCancelled.Load() {
		t.Fatalf("expected EndCenterVisit to cancel in-flight quota sources refresh")
	}
}
