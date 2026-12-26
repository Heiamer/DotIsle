package ui

import (
	"runtime"
	"testing"
	"time"
)

func TestV1SignalsReuseAndExplicitRelease(t *testing.T) {
	app := &App{Page: PageIsland60}
	s1 := app.signals()
	if s1 == nil {
		t.Fatalf("expected non-nil signals")
	}
	s2 := app.signals()
	if s1 != s2 {
		t.Fatalf("expected repeated signals() calls to return the same entry")
	}
	app.releaseSignals()
	// Re-acquiring after release allocates a fresh signal state.
	s3 := app.signals()
	if s3 == nil || s3 == s1 {
		t.Fatalf("expected fresh signals entry after releaseSignals()")
	}
	app.releaseSignals()
	// Nil receiver must be a safe no-op.
	var nilApp *App
	nilApp.releaseSignals()
}

func TestV1SignalsAutoCleanupOnGC(t *testing.T) {
	before := v1SignalsCount()
	const batch = 32
	func() {
		for i := 0; i < batch; i++ {
			a := &App{Page: PageFocus60}
			_ = a.signals()
		}
	}()

	deadline := time.Now().Add(3 * time.Second)
	for time.Now().Before(deadline) {
		runtime.GC()
		runtime.Gosched()
		if v1SignalsCount() <= before {
			return
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Fatalf("v1Signals leaked after GC: before=%d after=%d", before, v1SignalsCount())
}
