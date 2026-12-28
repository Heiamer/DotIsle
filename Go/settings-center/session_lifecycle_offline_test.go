package main

import (
	"sync/atomic"
	"testing"
)

type stubLocalAPI struct {
	published atomic.Int32
	closed    atomic.Int32
}

func (s *stubLocalAPI) Publish(map[string]any) { s.published.Add(1) }
func (s *stubLocalAPI) Close()                 { s.closed.Add(1) }

func TestLocalAPILifecycleEnsureStartedForOfflineDiagnostics(t *testing.T) {
	var starts atomic.Int32
	stub := &stubLocalAPI{}
	lc := &localAPILifecycle{
		startFn: func() (localAPIService, error) {
			starts.Add(1)
			return stub, nil
		},
	}

	ok, err := lc.EnsureStarted(nil)
	if err != nil || !ok {
		t.Fatalf("EnsureStarted failed: ok=%v err=%v", ok, err)
	}
	if starts.Load() != 1 {
		t.Fatalf("expected 1 start, got %d", starts.Load())
	}

	// Subsequent EnsureStarted and Publish reuse the same server instance.
	ok, err = lc.EnsureStarted(nil)
	if err != nil || !ok || starts.Load() != 1 {
		t.Fatalf("second EnsureStarted unexpectedly restarted: ok=%v err=%v starts=%d", ok, err, starts.Load())
	}
	if _, err := lc.Publish(map[string]any{"ok": true}, nil); err != nil {
		t.Fatalf("Publish failed: %v", err)
	}
	if starts.Load() != 1 || stub.published.Load() != 1 {
		t.Fatalf("expected 1 start and 1 publish, got starts=%d published=%d", starts.Load(), stub.published.Load())
	}

	lc.Close()
	if stub.closed.Load() != 1 {
		t.Fatalf("expected Close to be called once, got %d", stub.closed.Load())
	}
	// After Close, EnsureStarted must not restart.
	ok, err = lc.EnsureStarted(nil)
	if err != nil || ok || starts.Load() != 1 {
		t.Fatalf("EnsureStarted after Close must be a no-op: ok=%v err=%v starts=%d", ok, err, starts.Load())
	}
}
