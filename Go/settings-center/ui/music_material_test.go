package ui

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func waitCoverWorkerIdle() {
	for {
		coverLoader.mu.Lock()
		ch := coverLoader.doneCh
		running := coverLoader.running
		coverLoader.mu.Unlock()
		if !running || ch == nil {
			return
		}
		<-ch
	}
}

func resetCoverStateForTest(t testing.TB) func() {
	t.Helper()
	waitCoverWorkerIdle()
	savedCache := coverCache
	savedInterval := coverFailureRecheckInterval
	savedNow := coverNow
	savedRunOnMain := coverRunOnMain
	savedDecode := coverDecodeHook
	savedStat := coverStatHook
	clearCoverCache()
	return func() {
		waitCoverWorkerIdle()
		clearCoverCache()
		coverLoader.mu.Lock()
		coverDecodeHook = savedDecode
		coverRunOnMain = savedRunOnMain
		coverLoader.mu.Unlock()
		coverStatHook = savedStat
		coverNow = savedNow
		coverFailureRecheckInterval = savedInterval
		coverCache = savedCache
	}
}

func writeSolidPNG(t testing.TB, path string, w, h int, c color.NRGBA) {
	t.Helper()
	img := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			img.SetNRGBA(x, y, c)
		}
	}
	f, err := os.Create(path)
	if err != nil {
		t.Fatalf("create %s: %v", path, err)
	}
	if err := png.Encode(f, img); err != nil {
		f.Close()
		t.Fatalf("encode %s: %v", path, err)
	}
	if err := f.Close(); err != nil {
		t.Fatalf("close %s: %v", path, err)
	}
}

func TestAlbumMaterialHasNoWhiteCornerCrescents(t *testing.T) {
	defer resetCoverStateForTest(t)()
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
	tt := ui.NewTester(func(c *ui.Context) {
		ui.Box(c).Absolute().Fill().Background(Col(0xf5f5f5))
		a.overviewCardSurface(c, overviewRect{"music", 20, 20, 280, 264})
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

func TestCoverBitmapMissingAndCorruptNegativeCacheNoRetryStorm(t *testing.T) {
	cases := []struct {
		name  string
		setup func(t *testing.T, dir string) string
	}{
		{
			name: "missing",
			setup: func(t *testing.T, dir string) string {
				return filepath.Join(dir, "missing-cover.png")
			},
		},
		{
			name: "corrupt",
			setup: func(t *testing.T, dir string) string {
				p := filepath.Join(dir, "corrupt-cover.png")
				if err := os.WriteFile(p, []byte("not-a-valid-image-payload"), 0o600); err != nil {
					t.Fatalf("write corrupt cover: %v", err)
				}
				return p
			},
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			defer resetCoverStateForTest(t)()
			now := time.Date(2026, 12, 21, 10, 0, 0, 0, time.UTC)
			coverNow = func() time.Time { return now }

			var decodeCalls atomic.Int32
			var statCalls atomic.Int32
			coverDecodeHook = func(path string) (*image.NRGBA, *image.NRGBA, uint32, coverFailureMeta, bool) {
				decodeCalls.Add(1)
				return decodeCoverFile(path)
			}
			coverStatHook = func(path string) coverFailureMeta {
				statCalls.Add(1)
				return statCoverFile(path)
			}

			path := tc.setup(t, t.TempDir())
			a := newTestApp(t)
			a.State["musicPreview"] = map[string]any{"coverPath": path}

			// First frame schedules one background decode and returns nil without blocking.
			if bmp := a.coverBitmap(); bmp != nil {
				t.Fatalf("expected nil on initial async miss, got %v", bmp)
			}
			waitCoverWorkerIdle()
			// Drain negative cache result on the next frame.
			if bmp := a.coverBitmap(); bmp != nil {
				t.Fatalf("expected nil after failed decode, got %v", bmp)
			}
			if got := decodeCalls.Load(); got != 1 {
				t.Fatalf("initial decodeCalls = %d, want 1", got)
			}

			// Simulate 20 consecutive 90ms refreshes: must not re-open/re-decode.
			for i := 0; i < 20; i++ {
				now = now.Add(90 * time.Millisecond)
				if bmp := a.coverBitmap(); bmp != nil {
					t.Fatalf("refresh %d returned non-nil bitmap for %s cover", i, tc.name)
				}
			}
			waitCoverWorkerIdle()
			if got := decodeCalls.Load(); got != 1 {
				t.Fatalf("after 20 refreshes decodeCalls = %d, want 1", got)
			}
			if got := statCalls.Load(); got != 0 {
				t.Fatalf("within cooldown statCalls = %d, want 0", got)
			}

			// After cooldown elapses with unchanged metadata, only one stat runs and decode is still skipped.
			now = now.Add(coverFailureRecheckInterval + time.Second)
			if bmp := a.coverBitmap(); bmp != nil {
				t.Fatalf("expected nil after cooldown recheck for unchanged %s cover", tc.name)
			}
			waitCoverWorkerIdle()
			if got := statCalls.Load(); got != 1 {
				t.Fatalf("cooldown recheck statCalls = %d, want 1", got)
			}
			if got := decodeCalls.Load(); got != 1 {
				t.Fatalf("unchanged %s cover triggered extra decode: decodeCalls = %d, want 1", tc.name, got)
			}
		})
	}
}

func TestCoverBitmapNegativeCacheRecoversWhenReplaced(t *testing.T) {
	for _, startCorrupt := range []bool{false, true} {
		name := "missing-to-valid"
		if startCorrupt {
			name = "corrupt-to-valid"
		}
		t.Run(name, func(t *testing.T) {
			defer resetCoverStateForTest(t)()
			now := time.Date(2026, 12, 21, 10, 5, 0, 0, time.UTC)
			coverNow = func() time.Time { return now }

			path := filepath.Join(t.TempDir(), "cover.png")
			if startCorrupt {
				if err := os.WriteFile(path, []byte("corrupt"), 0o600); err != nil {
					t.Fatalf("write corrupt file: %v", err)
				}
			}

			a := newTestApp(t)
			a.State["musicPreview"] = map[string]any{"coverPath": path}

			// Trigger initial failure and record negative cache.
			if a.coverBitmap() != nil {
				t.Fatal("expected nil on initial request")
			}
			waitCoverWorkerIdle()
			if a.coverBitmap() != nil {
				t.Fatal("expected nil after initial failure")
			}
			if coverCache.failedPath != path {
				t.Fatalf("failedPath = %q, want %q", coverCache.failedPath, path)
			}

			// Replace the missing/corrupt file with a valid PNG and advance past recheck cooldown.
			writeSolidPNG(t, path, 64, 64, color.NRGBA{R: 30, G: 140, B: 220, A: 255})
			now = now.Add(coverFailureRecheckInterval + time.Second)

			// Recheck detects metadata change and schedules async decode.
			if bmp := a.coverBitmap(); bmp != nil {
				t.Fatal("expected non-blocking nil while recovery decode runs")
			}
			waitCoverWorkerIdle()

			bmp := a.coverBitmap()
			if bmp == nil {
				t.Fatal("expected recovered cover bitmap after valid file replaced failed path")
			}
			if coverCache.path != path || coverCache.frost == nil || coverCache.seed == 0 {
				t.Fatalf("incomplete recovered cache: path=%q frost=%v seed=%#x", coverCache.path, coverCache.frost != nil, coverCache.seed)
			}
			if coverCache.failedPath != "" {
				t.Fatalf("failedPath not cleared after recovery: %q", coverCache.failedPath)
			}
		})
	}
}

func TestCoverBitmapOutOfOrderStaleGenerationIgnored(t *testing.T) {
	defer resetCoverStateForTest(t)()
	dir := t.TempDir()
	pathA := filepath.Join(dir, "track-a.png")
	pathB := filepath.Join(dir, "track-b.png")
	writeSolidPNG(t, pathA, 64, 64, color.NRGBA{R: 220, G: 40, B: 40, A: 255})
	writeSolidPNG(t, pathB, 64, 64, color.NRGBA{R: 40, G: 90, B: 230, A: 255})

	a := newTestApp(t)

	// Start track A (gen1), then immediately switch to track B (gen2).
	a.State["musicPreview"] = map[string]any{"coverPath": pathA}
	_ = a.coverBitmap()
	genA := coverCache.gen

	a.State["musicPreview"] = map[string]any{"coverPath": pathB}
	_ = a.coverBitmap()
	genB := coverCache.gen
	if genB <= genA {
		t.Fatalf("expected strictly increasing generation: genA=%d genB=%d", genA, genB)
	}
	waitCoverWorkerIdle()

	bmpB := a.coverBitmap()
	if bmpB == nil {
		t.Fatal("expected track B bitmap after decode")
	}
	seedB := coverCache.seed
	if coverCache.path != pathB {
		t.Fatalf("cached path = %q, want %q", coverCache.path, pathB)
	}

	// Simulate stale out-of-order completion for track A arriving after track B is active.
	pixA, frostA, seedA, _, ok := decodeCoverFile(pathA)
	if !ok {
		t.Fatal("decodeCoverFile(pathA) failed")
	}
	if applied := applyCoverResult(&coverDecodeResult{
		gen:      genA,
		path:     pathA,
		coverPix: pixA,
		frostPix: frostA,
		seed:     seedA,
		notify:   a,
	}); applied {
		t.Fatal("stale generation result was erroneously applied")
	}
	if coverCache.path != pathB || coverCache.bmp != bmpB || coverCache.seed != seedB {
		t.Fatalf("stale result polluted active cover: path=%q seed=%#x want path=%q seed=%#x",
			coverCache.path, coverCache.seed, pathB, seedB)
	}

	// Clearing cover cache invalidates in-flight generation so late results cannot repopulate.
	clearCoverCache()
	if applied := applyCoverResult(&coverDecodeResult{
		gen:      genB,
		path:     pathB,
		coverPix: pixA,
		frostPix: frostA,
		seed:     seedA,
		notify:   a,
	}); applied {
		t.Fatal("result after clearCoverCache was erroneously applied")
	}
	if coverCache.bmp != nil || coverCache.path != "" {
		t.Fatalf("cleared cover cache was repopulated: path=%q bmp=%v", coverCache.path, coverCache.bmp)
	}
}

func TestCoverBitmapRapidTrackSwitchCoalescesWorker(t *testing.T) {
	defer resetCoverStateForTest(t)()
	dir := t.TempDir()
	pathA := filepath.Join(dir, "a.png")
	pathB := filepath.Join(dir, "b.png")
	pathC := filepath.Join(dir, "c.png")
	writeSolidPNG(t, pathA, 32, 32, color.NRGBA{R: 200, G: 60, B: 60, A: 255})
	writeSolidPNG(t, pathB, 32, 32, color.NRGBA{R: 60, G: 200, B: 60, A: 255})
	writeSolidPNG(t, pathC, 32, 32, color.NRGBA{R: 60, G: 60, B: 220, A: 255})

	enteredA := make(chan struct{})
	releaseA := make(chan struct{})
	var activeWorkers atomic.Int32
	var maxWorkers atomic.Int32
	var decodedB atomic.Bool

	coverDecodeHook = func(path string) (*image.NRGBA, *image.NRGBA, uint32, coverFailureMeta, bool) {
		cur := activeWorkers.Add(1)
		for {
			prev := maxWorkers.Load()
			if cur <= prev || maxWorkers.CompareAndSwap(prev, cur) {
				break
			}
		}
		defer activeWorkers.Add(-1)
		if path == pathA {
			close(enteredA)
			<-releaseA
		}
		if path == pathB {
			decodedB.Store(true)
		}
		return decodeCoverFile(path)
	}

	a := newTestApp(t)
	a.State["musicPreview"] = map[string]any{"coverPath": pathA}
	_ = a.coverBitmap()
	<-enteredA

	// Rapidly skip A -> B -> C while A is still decoding.
	a.State["musicPreview"] = map[string]any{"coverPath": pathB}
	_ = a.coverBitmap()
	a.State["musicPreview"] = map[string]any{"coverPath": pathC}
	_ = a.coverBitmap()

	close(releaseA)
	waitCoverWorkerIdle()

	bmp := a.coverBitmap()
	if bmp == nil || coverCache.path != pathC {
		t.Fatalf("expected coalesced cover C, got path=%q bmp=%v", coverCache.path, bmp)
	}
	if decodedB.Load() {
		t.Fatal("intermediate track B should have been coalesced without decoding")
	}
	if got := maxWorkers.Load(); got != 1 {
		t.Fatalf("max concurrent cover workers = %d, want 1", got)
	}
}

func BenchmarkCoverBitmapCacheMissAndFailedPath(b *testing.B) {
	b.Run("CacheMissNonBlocking", func(b *testing.B) {
		defer resetCoverStateForTest(b)()
		dir := b.TempDir()
		validPath := filepath.Join(dir, "valid.png")
		writeSolidPNG(b, validPath, 512, 512, color.NRGBA{R: 50, G: 120, B: 200, A: 255})

		a := &App{State: map[string]any{"musicPreview": map[string]any{"coverPath": validPath}}}
		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			clearCoverCache()
			_ = a.coverBitmap()
		}
		b.StopTimer()
		waitCoverWorkerIdle()
	})

	b.Run("FailedPathMissingRefresh", func(b *testing.B) {
		defer resetCoverStateForTest(b)()
		missingPath := filepath.Join(b.TempDir(), "missing.png")
		a := &App{State: map[string]any{"musicPreview": map[string]any{"coverPath": missingPath}}}
		_ = a.coverBitmap()
		waitCoverWorkerIdle()
		_ = a.coverBitmap()

		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			_ = a.coverBitmap()
		}
	})

	b.Run("FailedPathCorruptRefresh", func(b *testing.B) {
		defer resetCoverStateForTest(b)()
		corruptPath := filepath.Join(b.TempDir(), "corrupt.png")
		if err := os.WriteFile(corruptPath, []byte("corrupt-cover-data"), 0o600); err != nil {
			b.Fatalf("write corrupt cover: %v", err)
		}
		a := &App{State: map[string]any{"musicPreview": map[string]any{"coverPath": corruptPath}}}
		_ = a.coverBitmap()
		waitCoverWorkerIdle()
		_ = a.coverBitmap()

		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			_ = a.coverBitmap()
		}
	})
}
