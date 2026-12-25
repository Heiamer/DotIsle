package ui

import (
	"bytes"
	"compress/zlib"
	"encoding/binary"
	"errors"
	"hash/crc32"
	"image"
	"image/color"
	"image/png"
	"io"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/egoist/mygo"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func TestAlbumMaterialHasNoWhiteCornerCrescents(t *testing.T) {
	saved := coverCache
	defer func() { coverCache = saved }()
	album := image.NewNRGBA(image.Rect(0, 0, 32, 32))
	for y := 0; y < 32; y++ {
		for x := 0; x < 32; x++ {
			album.SetNRGBA(x, y, color.NRGBA{20, 40, 70, 255})
		}
	}
	coverCache.path = "corner-fixture"
	coverCache.bmp, coverCache.frost = ui.NewBitmap(album), ui.NewBitmap(album)
	a := newTestApp(t)
	a.State["musicPreview"] = map[string]any{"coverPath": "corner-fixture"}
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	tt := ui.NewTester(func() {
		ui.Box().Style(s.Position(s.Absolute), s.Width(s.Fill), s.Height(s.Fill), s.Background(Col(0xf5f5f5)))
		a.overviewCardSurface(overviewRect{"music", 20, 20, 280, 264})
	}, 320, 304)
	tt.Frame()
	// These pixels are inside the continuous curve, outside the old circular clip.
	for _, pt := range []image.Point{{22, 32}, {297, 32}, {22, 271}, {297, 271}} {
		r, g, b, _ := tt.Image().At(pt.X, pt.Y).RGBA()
		if r > 0x9000 || g > 0x9000 || b > 0x9000 {
			t.Fatalf("bright corner crescent at %v: %d/%d/%d", pt, r, g, b)
		}
	}
}

func resetCoverHooksForTest(tb testing.TB) func() {
	tb.Helper()
	clearCoverCache()
	origRunOnMain := coverRunOnMain
	origNow := coverNow
	origStat := coverStatFile
	origOpen := coverOpenFile
	origReadAll := coverReadAll
	origDecode := coverDecodeImage
	origNotify := coverNotifyRefresh

	coverRunOnMain = func(fn func()) { fn() }

	return func() {
		clearCoverCache()
		coverRunOnMain = origRunOnMain
		coverNow = origNow
		coverStatFile = origStat
		coverOpenFile = origOpen
		coverReadAll = origReadAll
		coverDecodeImage = origDecode
		coverNotifyRefresh = origNotify
	}
}

func waitAppAsyncIdle(tb testing.TB, a *App) {
	tb.Helper()
	deadline := time.Now().Add(5 * time.Second)
	for a.asyncRequests.Load() > 0 {
		if time.Now().After(deadline) {
			tb.Fatalf("timed out waiting for %d async cover worker(s)", a.asyncRequests.Load())
		}
		time.Sleep(time.Millisecond)
	}
}

func writeSolidCoverPNG(tb testing.TB, path string, w, h int, c color.NRGBA) {
	tb.Helper()
	img := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			img.SetNRGBA(x, y, c)
		}
	}
	f, err := os.Create(path)
	if err != nil {
		tb.Fatalf("create cover png: %v", err)
	}
	if err := png.Encode(f, img); err != nil {
		f.Close()
		tb.Fatalf("encode cover png: %v", err)
	}
	if err := f.Close(); err != nil {
		tb.Fatalf("close cover png: %v", err)
	}
}

func TestCoverBitmapMissingFileNegativeCacheAndRecovery(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	var clockMu sync.Mutex
	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	coverNow = func() time.Time {
		clockMu.Lock()
		defer clockMu.Unlock()
		return now
	}
	advance := func(d time.Duration) {
		clockMu.Lock()
		now = now.Add(d)
		clockMu.Unlock()
	}

	var statCalls, openCalls, refreshCalls atomic.Int32
	coverStatFile = func(name string) (os.FileInfo, error) {
		statCalls.Add(1)
		return os.Stat(name)
	}
	coverOpenFile = func(name string) (*os.File, error) {
		openCalls.Add(1)
		return os.Open(name)
	}
	coverNotifyRefresh = func(*App) {
		refreshCalls.Add(1)
	}

	a := newTestApp(t)
	missingPath := filepath.Join(t.TempDir(), "missing-cover.png")
	a.State["musicPreview"] = map[string]any{"coverPath": missingPath}

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil on initial missing cover miss, got %v", bmp)
	}
	waitAppAsyncIdle(t, a)
	if statCalls.Load() != 1 || openCalls.Load() != 0 {
		t.Fatalf("initial missing cover I/O = stat:%d open:%d, want stat:1 open:0", statCalls.Load(), openCalls.Load())
	}
	coverCacheMu.Lock()
	gotKind := coverCache.failedKind
	coverCacheMu.Unlock()
	if gotKind != coverFailureMissing {
		t.Fatalf("missing cover failedKind = %v, want %v", gotKind, coverFailureMissing)
	}

	// Simulate 10 consecutive 90ms playback refreshes (900ms < 1s retry window).
	for i := 0; i < 10; i++ {
		advance(90 * time.Millisecond)
		if bmp := a.coverBitmap(); bmp != nil {
			t.Fatalf("expected nil during negative-cache window at step %d", i)
		}
	}
	waitAppAsyncIdle(t, a)
	if statCalls.Load() != 1 || openCalls.Load() != 0 {
		t.Fatalf("90ms polling triggered repeated disk I/O: stat:%d open:%d, want stat:1 open:0", statCalls.Load(), openCalls.Load())
	}
	if refreshCalls.Load() != 0 {
		t.Fatalf("expected 0 refreshes for missing cover, got %d", refreshCalls.Load())
	}

	// File appears on disk; once retry window elapses it must recover automatically.
	writeSolidCoverPNG(t, missingPath, 64, 64, color.NRGBA{R: 220, G: 70, B: 90, A: 255})
	advance(200 * time.Millisecond) // total elapsed = 1100ms > 1s
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected non-blocking nil while recovery decode runs")
	}
	waitAppAsyncIdle(t, a)

	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected valid bitmap after missing file was created and decoded")
	}
	if coverFrostBitmap() == nil {
		t.Fatal("expected frosted bitmap after recovery")
	}
	if coverSeedColor() == 0 {
		t.Fatal("expected non-zero album seed after recovery")
	}
	if refreshCalls.Load() != 1 {
		t.Fatalf("expected 1 refresh after recovery, got %d", refreshCalls.Load())
	}
}

func TestCoverBitmapCorruptFileNegativeCacheAndRecovery(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	var clockMu sync.Mutex
	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	coverNow = func() time.Time {
		clockMu.Lock()
		defer clockMu.Unlock()
		return now
	}
	advance := func(d time.Duration) {
		clockMu.Lock()
		now = now.Add(d)
		clockMu.Unlock()
	}

	var statCalls, openCalls, refreshCalls atomic.Int32
	coverStatFile = func(name string) (os.FileInfo, error) {
		statCalls.Add(1)
		return os.Stat(name)
	}
	coverOpenFile = func(name string) (*os.File, error) {
		openCalls.Add(1)
		return os.Open(name)
	}
	coverNotifyRefresh = func(*App) {
		refreshCalls.Add(1)
	}

	a := newTestApp(t)
	corruptPath := filepath.Join(t.TempDir(), "corrupt-cover.png")
	if err := os.WriteFile(corruptPath, []byte("not-a-valid-image"), 0644); err != nil {
		t.Fatalf("write corrupt cover: %v", err)
	}
	a.State["musicPreview"] = map[string]any{"coverPath": corruptPath}

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil on initial corrupt cover miss, got %v", bmp)
	}
	waitAppAsyncIdle(t, a)
	if statCalls.Load() != 1 || openCalls.Load() != 1 {
		t.Fatalf("initial corrupt cover I/O = stat:%d open:%d, want stat:1 open:1", statCalls.Load(), openCalls.Load())
	}
	coverCacheMu.Lock()
	gotKind := coverCache.failedKind
	coverCacheMu.Unlock()
	if gotKind != coverFailureCorrupt {
		t.Fatalf("corrupt cover failedKind = %v, want %v", gotKind, coverFailureCorrupt)
	}

	// Simulate 10 consecutive 90ms updates within negative-cache window.
	for i := 0; i < 10; i++ {
		advance(90 * time.Millisecond)
		if bmp := a.coverBitmap(); bmp != nil {
			t.Fatalf("expected nil during corrupt negative-cache window at step %d", i)
		}
	}
	waitAppAsyncIdle(t, a)
	if statCalls.Load() != 1 || openCalls.Load() != 1 {
		t.Fatalf("90ms polling repeated disk reads on corrupt cover: stat:%d open:%d, want stat:1 open:1", statCalls.Load(), openCalls.Load())
	}

	// Retry window expires, but corrupt file metadata is unchanged: must NOT re-open/decode.
	advance(200 * time.Millisecond)
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil when rechecking unchanged corrupt file")
	}
	waitAppAsyncIdle(t, a)
	if statCalls.Load() != 2 || openCalls.Load() != 1 {
		t.Fatalf("unchanged corrupt cover re-opened file: stat:%d open:%d, want stat:2 open:1", statCalls.Load(), openCalls.Load())
	}

	// Replace corrupt file with a valid PNG and advance past retry window.
	writeSolidCoverPNG(t, corruptPath, 64, 64, color.NRGBA{R: 50, G: 180, B: 120, A: 255})
	future := time.Now().Add(2 * time.Second)
	_ = os.Chtimes(corruptPath, future, future)
	advance(coverNegativeRetryWindow + 50*time.Millisecond)

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected non-blocking nil while valid replacement decodes")
	}
	waitAppAsyncIdle(t, a)

	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected valid bitmap after corrupt file was replaced")
	}
	if openCalls.Load() != 2 {
		t.Fatalf("expected openCalls=2 after replacement, got %d", openCalls.Load())
	}
	if refreshCalls.Load() != 1 {
		t.Fatalf("expected 1 refresh after recovery, got %d", refreshCalls.Load())
	}
}

func TestCoverBitmapRapidTrackSwitchDropsStaleGeneration(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	dir := t.TempDir()
	coverA := filepath.Join(dir, "track-a.png")
	coverB := filepath.Join(dir, "track-b.png")
	writeSolidCoverPNG(t, coverA, 64, 64, color.NRGBA{R: 230, G: 40, B: 40, A: 255})
	writeSolidCoverPNG(t, coverB, 64, 64, color.NRGBA{R: 40, G: 90, B: 230, A: 255})

	expectedB := decodeCoverAsync(coverB, coverFailureNone, 0, time.Time{})
	if !expectedB.ok || expectedB.seed == 0 {
		t.Fatal("failed to prepare expected coverB seed")
	}

	enteredA := make(chan struct{})
	releaseA := make(chan struct{})
	var refreshCalls atomic.Int32
	coverNotifyRefresh = func(*App) {
		refreshCalls.Add(1)
	}
	coverOpenFile = func(name string) (*os.File, error) {
		if name == coverA {
			close(enteredA)
			<-releaseA
		}
		return os.Open(name)
	}

	a := newTestApp(t)
	a.State["musicPreview"] = map[string]any{"coverPath": coverA}
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatal("expected nil on coverA miss")
	}
	<-enteredA

	// Switch rapidly to track B before track A finishes decoding.
	a.State["musicPreview"] = map[string]any{"coverPath": coverB}
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatal("expected nil on coverB miss")
	}

	// Wait for coverB to finish while coverA is still blocked.
	deadline := time.Now().Add(5 * time.Second)
	for a.coverBitmap() == nil {
		if time.Now().After(deadline) {
			close(releaseA)
			t.Fatal("timed out waiting for coverB decode")
		}
		time.Sleep(time.Millisecond)
	}
	if got := coverSeedColor(); got != expectedB.seed {
		close(releaseA)
		t.Fatalf("seed after coverB = %#x, want %#x", got, expectedB.seed)
	}

	// Release stale worker A and confirm its result is dropped.
	close(releaseA)
	waitAppAsyncIdle(t, a)

	coverCacheMu.Lock()
	cachedPath := coverCache.path
	coverCacheMu.Unlock()
	if cachedPath != coverB {
		t.Fatalf("stale coverA overwrote coverCache.path: got %q, want %q", cachedPath, coverB)
	}
	if got := coverSeedColor(); got != expectedB.seed {
		t.Fatalf("stale coverA overwrote seed: got %#x, want %#x", got, expectedB.seed)
	}
	if refreshCalls.Load() != 1 {
		t.Fatalf("stale coverA triggered extra refresh: got %d, want 1", refreshCalls.Load())
	}
}

func TestCoverBitmapValidOutputPreservesCapAndSeed(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	path := filepath.Join(t.TempDir(), "large-cover.png")
	writeSolidCoverPNG(t, path, 1400, 700, color.NRGBA{R: 60, G: 130, B: 220, A: 255})

	res := decodeCoverAsync(path, coverFailureNone, 0, time.Time{})
	if !res.ok {
		t.Fatal("expected decodeCoverAsync to succeed")
	}
	if res.coverPixels.Bounds().Dx() != 1024 || res.coverPixels.Bounds().Dy() != 512 {
		t.Fatalf("cover cap = %dx%d, want 1024x512", res.coverPixels.Bounds().Dx(), res.coverPixels.Bounds().Dy())
	}
	if res.frostPixels.Bounds().Dx() != 512 || res.frostPixels.Bounds().Dy() != 256 {
		t.Fatalf("frost cap = %dx%d, want 512x256", res.frostPixels.Bounds().Dx(), res.frostPixels.Bounds().Dy())
	}
	_, wantSeed := prepareFrostPixels(res.coverPixels)
	if res.seed != wantSeed || res.seed == 0 {
		t.Fatalf("seed = %#x, want non-zero %#x", res.seed, wantSeed)
	}
}

func TestCoverBitmapConcurrentAccessRaceFree(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	dir := t.TempDir()
	validPath := filepath.Join(dir, "valid.png")
	corruptPath := filepath.Join(dir, "corrupt.png")
	missingPath := filepath.Join(dir, "missing.png")
	writeSolidCoverPNG(t, validPath, 64, 64, color.NRGBA{R: 100, G: 160, B: 210, A: 255})
	if err := os.WriteFile(corruptPath, []byte("bad"), 0644); err != nil {
		t.Fatalf("write corrupt: %v", err)
	}

	paths := []string{validPath, corruptPath, missingPath}
	var wg sync.WaitGroup
	apps := make([]*App, len(paths))
	for i, p := range paths {
		a := newTestApp(t)
		a.State["musicPreview"] = map[string]any{"coverPath": p}
		apps[i] = a
		wg.Add(1)
		go func(app *App) {
			defer wg.Done()
			for j := 0; j < 40; j++ {
				_ = app.coverBitmap()
				_ = coverFrostBitmap()
				_ = coverSeedColor()
				if j%15 == 0 {
					clearCoverCache()
				}
			}
		}(a)
	}
	wg.Wait()
	for _, a := range apps {
		waitAppAsyncIdle(t, a)
	}
}

func TestCoverBitmapTransientOpenErrorRecoversWithUnchangedMetadata(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	var clockMu sync.Mutex
	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	coverNow = func() time.Time {
		clockMu.Lock()
		defer clockMu.Unlock()
		return now
	}
	advance := func(d time.Duration) {
		clockMu.Lock()
		now = now.Add(d)
		clockMu.Unlock()
	}

	validPath := filepath.Join(t.TempDir(), "transient-open.png")
	writeSolidCoverPNG(t, validPath, 64, 64, color.NRGBA{R: 70, G: 150, B: 230, A: 255})

	var openCalls, refreshCalls atomic.Int32
	coverOpenFile = func(name string) (*os.File, error) {
		if openCalls.Add(1) == 1 {
			return nil, &os.PathError{Op: "open", Path: name, Err: errors.New("simulated transient sharing violation")}
		}
		return os.Open(name)
	}
	coverNotifyRefresh = func(*App) {
		refreshCalls.Add(1)
	}

	a := newTestApp(t)
	a.State["musicPreview"] = map[string]any{"coverPath": validPath}

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil on initial transient open miss, got %v", bmp)
	}
	waitAppAsyncIdle(t, a)
	if openCalls.Load() != 1 {
		t.Fatalf("openCalls after transient open failure = %d, want 1", openCalls.Load())
	}
	coverCacheMu.Lock()
	gotKind := coverCache.failedKind
	coverCacheMu.Unlock()
	if gotKind != coverFailureTransientIO {
		t.Fatalf("transient open failedKind = %v, want %v", gotKind, coverFailureTransientIO)
	}

	// Within the retry window, polling must back off without calling os.Open again.
	for i := 0; i < 5; i++ {
		advance(90 * time.Millisecond)
		if bmp := a.coverBitmap(); bmp != nil {
			t.Fatalf("expected nil during backoff window at step %d", i)
		}
	}
	waitAppAsyncIdle(t, a)
	if openCalls.Load() != 1 {
		t.Fatalf("openCalls during backoff window = %d, want 1", openCalls.Load())
	}

	// Once retry window expires, file size/modTime are UNCHANGED, yet it MUST retry os.Open and recover.
	advance(coverNegativeRetryWindow)
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected non-blocking nil while recovery decode runs")
	}
	waitAppAsyncIdle(t, a)

	if openCalls.Load() != 2 {
		t.Fatalf("openCalls after retry window = %d, want 2 (transient open error must not poison corrupt cache)", openCalls.Load())
	}
	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected valid bitmap after transient open error recovered with unchanged file metadata")
	}
	if coverFrostBitmap() == nil || coverSeedColor() == 0 {
		t.Fatal("expected frosted bitmap and non-zero seed after transient open recovery")
	}
	if refreshCalls.Load() != 1 {
		t.Fatalf("expected 1 refresh after recovery, got %d", refreshCalls.Load())
	}
}

func TestCoverBitmapTransientReadErrorRecoversWithUnchangedMetadata(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	var clockMu sync.Mutex
	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	coverNow = func() time.Time {
		clockMu.Lock()
		defer clockMu.Unlock()
		return now
	}
	advance := func(d time.Duration) {
		clockMu.Lock()
		now = now.Add(d)
		clockMu.Unlock()
	}

	validPath := filepath.Join(t.TempDir(), "transient-read.png")
	writeSolidCoverPNG(t, validPath, 64, 64, color.NRGBA{R: 190, G: 95, B: 210, A: 255})

	var openCalls, readCalls, refreshCalls atomic.Int32
	coverOpenFile = func(name string) (*os.File, error) {
		openCalls.Add(1)
		return os.Open(name)
	}
	coverReadAll = func(r io.Reader) ([]byte, error) {
		if readCalls.Add(1) == 1 {
			return nil, &os.PathError{Op: "read", Path: validPath, Err: errors.New("simulated transient read I/O error")}
		}
		return io.ReadAll(r)
	}
	coverNotifyRefresh = func(*App) {
		refreshCalls.Add(1)
	}

	a := newTestApp(t)
	a.State["musicPreview"] = map[string]any{"coverPath": validPath}

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil on initial transient read miss, got %v", bmp)
	}
	waitAppAsyncIdle(t, a)
	if openCalls.Load() != 1 || readCalls.Load() != 1 {
		t.Fatalf("initial transient read calls = open:%d read:%d, want 1/1", openCalls.Load(), readCalls.Load())
	}
	coverCacheMu.Lock()
	gotKind := coverCache.failedKind
	coverCacheMu.Unlock()
	if gotKind != coverFailureTransientIO {
		t.Fatalf("transient read failedKind = %v, want %v", gotKind, coverFailureTransientIO)
	}

	// Advance past retry window without touching file size or modTime.
	advance(coverNegativeRetryWindow + 50*time.Millisecond)
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected non-blocking nil while recovery decode runs")
	}
	waitAppAsyncIdle(t, a)

	if openCalls.Load() != 2 || readCalls.Load() != 2 {
		t.Fatalf("recovery calls = open:%d read:%d, want 2/2", openCalls.Load(), readCalls.Load())
	}
	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected valid bitmap after transient read error recovered with unchanged file metadata")
	}
	if refreshCalls.Load() != 1 {
		t.Fatalf("expected 1 refresh after recovery, got %d", refreshCalls.Load())
	}
}

func TestCenterColorSeedRegistersRealAppRefreshNotifier(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	dir := t.TempDir()
	validPathA := filepath.Join(dir, "seed-notifier-a.png")
	validPathB := filepath.Join(dir, "seed-notifier-b.png")
	writeSolidCoverPNG(t, validPathA, 64, 64, color.NRGBA{R: 230, G: 80, B: 60, A: 255})
	writeSolidCoverPNG(t, validPathB, 64, 64, color.NRGBA{R: 60, G: 190, B: 140, A: 255})

	var notifiedMu sync.Mutex
	var notified []*App
	coverNotifyRefresh = func(a *App) {
		notifiedMu.Lock()
		notified = append(notified, a)
		notifiedMu.Unlock()
	}

	realApp := newTestApp(t)
	realApp.Win = new(mygo.Window)
	realApp.settings()["ControlCenterDynamicColorEnabled"] = true
	realApp.settings()["ControlCenterColorSource"] = "Content"
	realApp.State["musicPreview"] = map[string]any{"coverPath": validPathA}

	windowlessApp := &App{State: realApp.State}

	// 1. Stateless BuildPalette / centerColorSeed without an App must NOT schedule a side-effectful decode with a windowless temp App.
	_ = BuildPalette(&realApp.Prefs, realApp.settings(), realApp.State)
	coverCacheMu.Lock()
	if coverCache.inFlight || coverCache.refreshApp != nil {
		coverCacheMu.Unlock()
		t.Fatal("stateless BuildPalette must not register a temporary windowless App")
	}
	coverCacheMu.Unlock()

	// 2. Real App starts decode; while in-flight, a windowless App and stateless centerColorSeed interleave.
	// The real App must NOT be overwritten and must receive the Refresh() notification.
	enteredA := make(chan struct{})
	releaseA := make(chan struct{})
	coverOpenFile = func(name string) (*os.File, error) {
		if name == validPathA {
			close(enteredA)
			<-releaseA
		}
		return os.Open(name)
	}

	_ = centerColorSeedForApp(realApp, realApp.settings(), realApp.State, false)
	<-enteredA
	_ = windowlessApp.coverBitmap()
	_ = centerColorSeed(realApp.settings(), realApp.State, false)
	close(releaseA)
	waitAppAsyncIdle(t, realApp)

	notifiedMu.Lock()
	if len(notified) != 1 || notified[0] != realApp {
		notifiedMu.Unlock()
		t.Fatalf("interleaved windowless call clobbered real App notifier: got %v, want [%p]", notified, realApp)
	}
	notified = nil
	notifiedMu.Unlock()
	if seed := coverSeedColor(); seed == 0 {
		t.Fatal("expected non-zero cover seed after real App decode")
	}

	// 3. Reverse interleaving: windowless App starts decode on a new track, then real App joins while in-flight.
	// The real App must upgrade refreshApp and receive Refresh().
	realApp.State["musicPreview"] = map[string]any{"coverPath": validPathB}
	enteredB := make(chan struct{})
	releaseB := make(chan struct{})
	coverOpenFile = func(name string) (*os.File, error) {
		if name == validPathB {
			close(enteredB)
			<-releaseB
		}
		return os.Open(name)
	}

	_ = windowlessApp.coverBitmap()
	<-enteredB
	_ = centerColorSeedForApp(realApp, realApp.settings(), realApp.State, false)
	close(releaseB)
	waitAppAsyncIdle(t, windowlessApp)
	waitAppAsyncIdle(t, realApp)

	notifiedMu.Lock()
	defer notifiedMu.Unlock()
	if len(notified) != 1 || notified[0] != realApp {
		t.Fatalf("real App did not upgrade windowless notifier: got %v, want [%p]", notified, realApp)
	}
}

func appendPNGChunk(dst *bytes.Buffer, chunkType string, payload []byte) {
	var lenBuf [4]byte
	binary.BigEndian.PutUint32(lenBuf[:], uint32(len(payload)))
	dst.Write(lenBuf[:])
	dst.WriteString(chunkType)
	dst.Write(payload)
	crc := crc32.NewIEEE()
	_, _ = crc.Write([]byte(chunkType))
	_, _ = crc.Write(payload)
	var crcBuf [4]byte
	binary.BigEndian.PutUint32(crcBuf[:], crc.Sum32())
	dst.Write(crcBuf[:])
}

// buildMinimalGrayPNG builds a valid 1-bit grayscale PNG of size w×h with
// optional zlib-compressed zero scanlines. Even at 8192×8192 it compresses to
// only a few KiB on disk while representing 64 MiP if decoded.
func buildMinimalGrayPNG(tb testing.TB, w, h uint32, includeIDAT bool) []byte {
	tb.Helper()
	var out bytes.Buffer
	out.Write([]byte{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'})

	var ihdr [13]byte
	binary.BigEndian.PutUint32(ihdr[0:4], w)
	binary.BigEndian.PutUint32(ihdr[4:8], h)
	ihdr[8] = 1 // 1-bit depth
	ihdr[9] = 0 // grayscale
	appendPNGChunk(&out, "IHDR", ihdr[:])

	if includeIDAT {
		var zbuf bytes.Buffer
		zw, err := zlib.NewWriterLevel(&zbuf, zlib.BestSpeed)
		if err != nil {
			tb.Fatalf("zlib writer: %v", err)
		}
		rowBytes := int((w+7)/8) + 1 // filter byte + packed 1-bit pixels
		row := make([]byte, rowBytes)
		for y := uint32(0); y < h; y++ {
			if _, err := zw.Write(row); err != nil {
				tb.Fatalf("zlib write row: %v", err)
			}
		}
		if err := zw.Close(); err != nil {
			tb.Fatalf("zlib close: %v", err)
		}
		appendPNGChunk(&out, "IDAT", zbuf.Bytes())
	}
	appendPNGChunk(&out, "IEND", nil)
	return out.Bytes()
}

type fakeCoverFileInfo struct {
	os.FileInfo
	size int64
}

func (f fakeCoverFileInfo) Size() int64 { return f.size }

func TestCoverBitmapRejectsOversizedDimensionsAndPixelBombsBeforeDecode(t *testing.T) {
	restore := resetCoverHooksForTest(t)
	defer restore()

	var clockMu sync.Mutex
	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	coverNow = func() time.Time {
		clockMu.Lock()
		defer clockMu.Unlock()
		return now
	}
	advance := func(d time.Duration) {
		clockMu.Lock()
		now = now.Add(d)
		clockMu.Unlock()
	}

	dir := t.TempDir()

	// Case 1: Tiny PNG header claiming 65535×65535 (exceeds coverMaxDecodeDim).
	// Must be rejected via image.DecodeConfig without calling image.Decode.
	headerBombPath := filepath.Join(dir, "header-bomb.png")
	headerBombBytes := buildMinimalGrayPNG(t, 65535, 65535, false)
	if len(headerBombBytes) >= 1024 {
		t.Fatalf("expected tiny header bomb fixture, got %d bytes", len(headerBombBytes))
	}
	if err := os.WriteFile(headerBombPath, headerBombBytes, 0644); err != nil {
		t.Fatalf("write header bomb: %v", err)
	}

	var decodeCalls atomic.Int32
	coverDecodeImage = func(r io.Reader) (image.Image, string, error) {
		decodeCalls.Add(1)
		return image.Decode(r)
	}

	res := decodeCoverAsync(headerBombPath, coverFailureNone, 0, time.Time{})
	if res.ok || res.failure != coverFailureCorrupt {
		t.Fatalf("header bomb result = {ok:%v failure:%v}, want corrupt failure", res.ok, res.failure)
	}
	if decodeCalls.Load() != 0 {
		t.Fatalf("header bomb invoked full image.Decode %d times, want 0", decodeCalls.Load())
	}

	// Case 2: Valid, highly compressed 8192×8192 PNG (< 32 KiB on disk, within
	// coverMaxDecodeDim on each side, but 64 MiP > coverMaxDecodePixels).
	// Must be rejected before full decode, cached as coverFailureCorrupt with
	// fast-path skip while unchanged, and recover when replaced by a valid cover.
	pixelBombPath := filepath.Join(dir, "pixel-bomb-8192x8192.png")
	pixelBombBytes := buildMinimalGrayPNG(t, 8192, 8192, true)
	if int64(len(pixelBombBytes)) >= 128<<10 {
		t.Fatalf("expected highly compressed 8192×8192 PNG (<128 KiB), got %d bytes", len(pixelBombBytes))
	}
	if err := os.WriteFile(pixelBombPath, pixelBombBytes, 0644); err != nil {
		t.Fatalf("write pixel bomb: %v", err)
	}

	var statCalls, openCalls, refreshCalls atomic.Int32
	coverStatFile = func(name string) (os.FileInfo, error) {
		statCalls.Add(1)
		return os.Stat(name)
	}
	coverOpenFile = func(name string) (*os.File, error) {
		openCalls.Add(1)
		return os.Open(name)
	}
	coverNotifyRefresh = func(*App) {
		refreshCalls.Add(1)
	}

	a := newTestApp(t)
	a.State["musicPreview"] = map[string]any{"coverPath": pixelBombPath}
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil for pixel-bomb cover, got %v", bmp)
	}
	waitAppAsyncIdle(t, a)

	if decodeCalls.Load() != 0 {
		t.Fatalf("pixel bomb invoked full image.Decode %d times, want 0", decodeCalls.Load())
	}
	if statCalls.Load() != 1 || openCalls.Load() != 1 {
		t.Fatalf("pixel bomb initial I/O = stat:%d open:%d, want 1/1", statCalls.Load(), openCalls.Load())
	}
	coverCacheMu.Lock()
	gotKind := coverCache.failedKind
	coverCacheMu.Unlock()
	if gotKind != coverFailureCorrupt {
		t.Fatalf("pixel bomb failedKind = %v, want %v", gotKind, coverFailureCorrupt)
	}

	// After retry window expires with unchanged metadata, fast-path must skip open & decode.
	advance(coverNegativeRetryWindow + 50*time.Millisecond)
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatalf("expected nil on unchanged pixel bomb recheck")
	}
	waitAppAsyncIdle(t, a)
	if statCalls.Load() != 2 || openCalls.Load() != 1 || decodeCalls.Load() != 0 {
		t.Fatalf("unchanged pixel bomb re-opened/decoded: stat:%d open:%d decode:%d, want 2/1/0",
			statCalls.Load(), openCalls.Load(), decodeCalls.Load())
	}

	// Replacing with a normal cover recovers cleanly.
	writeSolidCoverPNG(t, pixelBombPath, 64, 64, color.NRGBA{R: 90, G: 170, B: 220, A: 255})
	future := time.Now().Add(2 * time.Second)
	_ = os.Chtimes(pixelBombPath, future, future)
	advance(coverNegativeRetryWindow + 50*time.Millisecond)
	_ = a.coverBitmap()
	waitAppAsyncIdle(t, a)
	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected valid bitmap after replacing pixel bomb with normal cover")
	}
	if decodeCalls.Load() != 1 || refreshCalls.Load() != 1 {
		t.Fatalf("after replacement: decode=%d refresh=%d, want 1/1", decodeCalls.Load(), refreshCalls.Load())
	}

	// Case 3: File size exceeding coverMaxFileBytes is rejected at stat without opening or decoding.
	oversizedPath := filepath.Join(dir, "oversized-bytes.png")
	writeSolidCoverPNG(t, oversizedPath, 16, 16, color.NRGBA{R: 10, G: 20, B: 30, A: 255})
	var oversizedOpens atomic.Int32
	coverStatFile = func(name string) (os.FileInfo, error) {
		info, err := os.Stat(name)
		if err != nil {
			return nil, err
		}
		return fakeCoverFileInfo{FileInfo: info, size: coverMaxFileBytes + 1}, nil
	}
	coverOpenFile = func(name string) (*os.File, error) {
		oversizedOpens.Add(1)
		return os.Open(name)
	}
	res = decodeCoverAsync(oversizedPath, coverFailureNone, 0, time.Time{})
	if res.ok || res.failure != coverFailureCorrupt {
		t.Fatalf("oversized file result = {ok:%v failure:%v}, want corrupt failure", res.ok, res.failure)
	}
	if oversizedOpens.Load() != 0 {
		t.Fatalf("oversized file was opened %d times, want 0", oversizedOpens.Load())
	}
}

func BenchmarkCoverBitmapUIThreadBlockingTime(b *testing.B) {
	restore := resetCoverHooksForTest(b)
	defer restore()

	dir := b.TempDir()
	validPath := filepath.Join(dir, "valid-bench.png")
	corruptPath := filepath.Join(dir, "corrupt-bench.png")
	missingPath := filepath.Join(dir, "missing-bench.png")
	writeSolidCoverPNG(b, validPath, 256, 256, color.NRGBA{R: 80, G: 120, B: 200, A: 255})
	if err := os.WriteFile(corruptPath, []byte("corrupt-bench-data"), 0644); err != nil {
		b.Fatalf("write corrupt bench file: %v", err)
	}

	newBenchApp := func(coverPath string) *App {
		return &App{
			State: map[string]any{
				"musicPreview": map[string]any{"coverPath": coverPath},
			},
		}
	}

	b.Run("UIBlockInFlight", func(b *testing.B) {
		clearCoverCache()
		block := make(chan struct{})
		origOpen := coverOpenFile
		coverOpenFile = func(name string) (*os.File, error) {
			<-block
			return origOpen(name)
		}
		a := newBenchApp(validPath)
		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			_ = a.coverBitmap()
		}
		b.StopTimer()
		close(block)
		waitAppAsyncIdle(b, a)
		coverOpenFile = origOpen
	})

	b.Run("UIBlockNegativeCacheMissing", func(b *testing.B) {
		clearCoverCache()
		a := newBenchApp(missingPath)
		_ = a.coverBitmap()
		waitAppAsyncIdle(b, a)
		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			_ = a.coverBitmap()
		}
		b.StopTimer()
		waitAppAsyncIdle(b, a)
	})

	b.Run("UIBlockNegativeCacheCorrupt", func(b *testing.B) {
		clearCoverCache()
		a := newBenchApp(corruptPath)
		_ = a.coverBitmap()
		waitAppAsyncIdle(b, a)
		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			_ = a.coverBitmap()
		}
		b.StopTimer()
		waitAppAsyncIdle(b, a)
	})
}

func BenchmarkCoverDecodeAsyncBackground(b *testing.B) {
	restore := resetCoverHooksForTest(b)
	defer restore()

	validPath := filepath.Join(b.TempDir(), "bg-decode-bench.png")
	writeSolidCoverPNG(b, validPath, 256, 256, color.NRGBA{R: 80, G: 120, B: 200, A: 255})

	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		res := decodeCoverAsync(validPath, coverFailureNone, 0, time.Time{})
		if !res.ok {
			b.Fatal("decodeCoverAsync failed in benchmark")
		}
	}
}
