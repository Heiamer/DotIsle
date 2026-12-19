package ui

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func resetCoverCacheForTest(t testing.TB) {
	t.Helper()
	clearCoverCache()
	coverLoadAttempts.Store(0)
	frostComputeCount.Store(0)
	t.Cleanup(func() {
		clearCoverCache()
	})
}

func waitAsyncIdle(t testing.TB, a *App) {
	t.Helper()
	deadline := time.Now().Add(3 * time.Second)
	for a.asyncRequests.Load() != 0 {
		if time.Now().After(deadline) {
			t.Fatalf("timed out waiting for asyncRequests to drain (remaining=%d)", a.asyncRequests.Load())
		}
		time.Sleep(2 * time.Millisecond)
	}
}

func writeTestCoverPNG(t testing.TB, path string, c color.NRGBA, size int) {
	t.Helper()
	im := image.NewNRGBA(image.Rect(0, 0, size, size))
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			im.SetNRGBA(x, y, c)
		}
	}
	f, err := os.Create(path)
	if err != nil {
		t.Fatalf("create %s: %v", path, err)
	}
	if err := png.Encode(f, im); err != nil {
		f.Close()
		t.Fatalf("encode %s: %v", path, err)
	}
	if err := f.Close(); err != nil {
		t.Fatalf("close %s: %v", path, err)
	}
}

func TestCoverBitmapAsyncLoad(t *testing.T) {
	resetCoverCacheForTest(t)
	a := newTestApp(t)
	path := filepath.Join(t.TempDir(), "cover.png")
	writeTestCoverPNG(t, path, color.NRGBA{R: 40, G: 120, B: 220, A: 255}, 64)
	a.State["musicPreview"] = map[string]any{"coverPath": path}

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatal("first coverBitmap call should return nil while decoding asynchronously")
	}
	waitAsyncIdle(t, a)

	bmp := a.coverBitmap()
	if bmp == nil {
		t.Fatal("coverBitmap returned nil after async decode completed")
	}
	if seed := coverSeed(); seed == 0 {
		t.Fatal("expected non-zero album seed after async decode")
	}
	if got := coverLoadAttempts.Load(); got != 1 {
		t.Fatalf("coverLoadAttempts = %d, want 1", got)
	}
	if got := frostComputeCount.Load(); got != 0 {
		t.Fatalf("frostComputeCount = %d, want 0 during sharp cover load", got)
	}
	// Repeated calls hit the cache without re-decoding.
	for i := 0; i < 10; i++ {
		if got := a.coverBitmap(); got != bmp {
			t.Fatalf("call %d returned different bitmap", i)
		}
	}
	if got := coverLoadAttempts.Load(); got != 1 {
		t.Fatalf("coverLoadAttempts after cache hits = %d, want 1", got)
	}
}

func TestCoverBitmapNegativeCache(t *testing.T) {
	t.Run("missing-file", func(t *testing.T) {
		resetCoverCacheForTest(t)
		a := newTestApp(t)
		missing := filepath.Join(t.TempDir(), "absent.png")
		a.State["musicPreview"] = map[string]any{"coverPath": missing}

		if bmp := a.coverBitmap(); bmp != nil {
			t.Fatal("missing cover returned non-nil bitmap")
		}
		waitAsyncIdle(t, a)

		// Simulate repeated 90 ms playback polls: negative cache prevents retries.
		for i := 0; i < 20; i++ {
			if bmp := a.coverBitmap(); bmp != nil {
				t.Fatalf("poll %d returned non-nil bitmap for missing file", i)
			}
		}
		waitAsyncIdle(t, a)
		if got := coverLoadAttempts.Load(); got != 1 {
			t.Fatalf("coverLoadAttempts = %d, want 1", got)
		}
	})

	t.Run("corrupt-file", func(t *testing.T) {
		resetCoverCacheForTest(t)
		a := newTestApp(t)
		corrupt := filepath.Join(t.TempDir(), "corrupt.png")
		if err := os.WriteFile(corrupt, []byte("not-a-valid-image"), 0644); err != nil {
			t.Fatal(err)
		}
		a.State["musicPreview"] = map[string]any{"coverPath": corrupt}

		if bmp := a.coverBitmap(); bmp != nil {
			t.Fatal("corrupt cover returned non-nil bitmap")
		}
		waitAsyncIdle(t, a)

		for i := 0; i < 20; i++ {
			if bmp := a.coverBitmap(); bmp != nil {
				t.Fatalf("poll %d returned non-nil bitmap for corrupt file", i)
			}
		}
		waitAsyncIdle(t, a)
		if got := coverLoadAttempts.Load(); got != 1 {
			t.Fatalf("coverLoadAttempts = %d, want 1", got)
		}
	})
}

func TestCoverBitmapReloadsOnMtimeChange(t *testing.T) {
	resetCoverCacheForTest(t)
	a := newTestApp(t)
	path := filepath.Join(t.TempDir(), "in-place.png")
	if err := os.WriteFile(path, []byte("broken"), 0644); err != nil {
		t.Fatal(err)
	}
	t1 := time.Now().Add(-10 * time.Second).Truncate(time.Second)
	if err := os.Chtimes(path, t1, t1); err != nil {
		t.Fatal(err)
	}
	a.State["musicPreview"] = map[string]any{"coverPath": path}

	_ = a.coverBitmap()
	waitAsyncIdle(t, a)
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatal("expected nil for broken file")
	}
	if got := coverLoadAttempts.Load(); got != 1 {
		t.Fatalf("coverLoadAttempts = %d, want 1", got)
	}

	// Replace with a valid image and advance mtime: should invalidate negative cache.
	writeTestCoverPNG(t, path, color.NRGBA{R: 220, G: 80, B: 60, A: 255}, 48)
	t2 := t1.Add(5 * time.Second)
	if err := os.Chtimes(path, t2, t2); err != nil {
		t.Fatal(err)
	}

	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatal("expected nil while reloading updated mtime asynchronously")
	}
	waitAsyncIdle(t, a)
	bmp1 := a.coverBitmap()
	if bmp1 == nil {
		t.Fatal("expected reloaded bitmap after replacing broken file")
	}
	if got := coverLoadAttempts.Load(); got != 2 {
		t.Fatalf("coverLoadAttempts = %d, want 2", got)
	}

	// Overwrite valid cover in place with a new mtime: should reload again.
	writeTestCoverPNG(t, path, color.NRGBA{R: 50, G: 200, B: 100, A: 255}, 48)
	t3 := t2.Add(5 * time.Second)
	if err := os.Chtimes(path, t3, t3); err != nil {
		t.Fatal(err)
	}
	if bmp := a.coverBitmap(); bmp != nil {
		t.Fatal("expected nil while reloading overwritten valid cover")
	}
	waitAsyncIdle(t, a)
	bmp2 := a.coverBitmap()
	if bmp2 == nil || bmp2 == bmp1 {
		t.Fatal("expected new bitmap instance after in-place cover overwrite")
	}
	if got := coverLoadAttempts.Load(); got != 3 {
		t.Fatalf("coverLoadAttempts = %d, want 3", got)
	}
}

func TestCoverFrostLazyAndZeroInShell60(t *testing.T) {
	resetCoverCacheForTest(t)
	a := musicOverview60TestApp(t)
	path := filepath.Join(t.TempDir(), "shell60-cover.png")
	writeTestCoverPNG(t, path, color.NRGBA{R: 70, G: 130, B: 210, A: 255}, 96)
	a.State["musicPreview"] = map[string]any{"coverPath": path}

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	waitAsyncIdle(t, a)
	tt.Frame()

	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected Shell60 cover bitmap to be loaded")
	}
	if got := frostComputeCount.Load(); got != 0 {
		t.Fatalf("Shell60 triggered frostPixels %d times, want 0", got)
	}

	// Requesting frost from a legacy surface computes it lazily and releases pixels.
	if frost := a.coverFrost(); frost != nil {
		t.Fatal("first coverFrost call should return nil while computing asynchronously")
	}
	waitAsyncIdle(t, a)
	if frost := a.coverFrost(); frost == nil {
		t.Fatal("expected frosted bitmap after lazy async computation")
	}
	if got := frostComputeCount.Load(); got != 1 {
		t.Fatalf("frostComputeCount = %d, want 1", got)
	}
	coverCacheMu.Lock()
	pixels := coverCache.pixels
	coverCacheMu.Unlock()
	if pixels != nil {
		t.Fatal("expected coverCache.pixels to be released after frost computation")
	}
	if !a.musicCardPalette().Dark {
		t.Fatal("expected musicCardPalette to switch to dark once frost is ready")
	}
}

func TestCoverBitmapRapidTrackSwitchDiscardsStale(t *testing.T) {
	resetCoverCacheForTest(t)
	a := newTestApp(t)
	dir := t.TempDir()
	pathA := filepath.Join(dir, "track-a.png")
	pathB := filepath.Join(dir, "track-b.png")
	writeTestCoverPNG(t, pathA, color.NRGBA{R: 220, G: 40, B: 40, A: 255}, 64)
	writeTestCoverPNG(t, pathB, color.NRGBA{R: 40, G: 40, B: 220, A: 255}, 64)

	a.State["musicPreview"] = map[string]any{"coverPath": pathA}
	_ = a.coverBitmap()
	// Switch immediately to track B before track A finishes.
	a.State["musicPreview"] = map[string]any{"coverPath": pathB}
	_ = a.coverBitmap()
	waitAsyncIdle(t, a)

	if bmp := a.coverBitmap(); bmp == nil {
		t.Fatal("expected track B bitmap after rapid switch")
	}
	coverCacheMu.Lock()
	gotPath := coverCache.path
	coverCacheMu.Unlock()
	if gotPath != pathB {
		t.Fatalf("coverCache.path = %q, want %q", gotPath, pathB)
	}
}

func BenchmarkCoverBitmapRenderPath(b *testing.B) {
	dir := b.TempDir()
	validA := filepath.Join(dir, "track-a.png")
	validB := filepath.Join(dir, "track-b.png")
	broken := filepath.Join(dir, "broken.png")
	writeTestCoverPNG(b, validA, color.NRGBA{R: 40, G: 100, B: 200, A: 255}, 256)
	writeTestCoverPNG(b, validB, color.NRGBA{R: 200, G: 80, B: 120, A: 255}, 256)
	if err := os.WriteFile(broken, []byte("corrupt-cover-data"), 0644); err != nil {
		b.Fatal(err)
	}

	b.Run("BrokenFilePoll", func(b *testing.B) {
		resetCoverCacheForTest(b)
		a := &App{State: map[string]any{"musicPreview": map[string]any{"coverPath": broken}}}
		_ = a.coverBitmap()
		waitAsyncIdle(b, a)
		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			_ = a.coverBitmap()
		}
		b.StopTimer()
		waitAsyncIdle(b, a)
	})

	b.Run("TrackChange", func(b *testing.B) {
		resetCoverCacheForTest(b)
		a := &App{State: map[string]any{"musicPreview": map[string]any{"coverPath": validA}}}
		paths := [2]string{validA, validB}
		b.ResetTimer()
		for i := 0; i < b.N; i++ {
			a.State["musicPreview"] = map[string]any{"coverPath": paths[i&1]}
			_ = a.coverBitmap()
		}
		b.StopTimer()
		waitAsyncIdle(b, a)
	})
}
