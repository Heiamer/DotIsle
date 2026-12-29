package main

import (
	"errors"
	"sync"
	"sync/atomic"
	"testing"
)

type stubLocalAPI struct {
	published    atomic.Int32
	publishedRaw atomic.Int32
	closed       atomic.Int32
}

func (s *stubLocalAPI) Publish(map[string]any) { s.published.Add(1) }
func (s *stubLocalAPI) PublishRaw([]byte)      { s.publishedRaw.Add(1) }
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

func TestLocalAPILifecycleOnStartedCallbackAcrossPrestartAndLazyPublish(t *testing.T) {
	t.Run("eager EnsureStarted fires onStarted once and subsequent PublishRaw does not duplicate", func(t *testing.T) {
		var allowIdleExit atomic.Bool
		allowIdleExit.Store(true)
		var onStartedCalls atomic.Int32
		stub := &stubLocalAPI{}
		lc := &localAPILifecycle{
			startFn: func() (localAPIService, error) {
				return stub, nil
			},
			onStarted: func() {
				onStartedCalls.Add(1)
				allowIdleExit.Store(false)
			},
		}

		if ok, err := lc.EnsureStarted(nil); err != nil || !ok {
			t.Fatalf("EnsureStarted failed: ok=%v err=%v", ok, err)
		}
		if allowIdleExit.Load() {
			t.Fatal("allowIdleExit must be disabled immediately after eager EnsureStarted succeeds")
		}
		if onStartedCalls.Load() != 1 {
			t.Fatalf("expected onStarted once, got %d", onStartedCalls.Load())
		}

		// Subsequent Publish / PublishRaw reuse existing instance without duplicating onStarted.
		for i := 0; i < 3; i++ {
			if ok, err := lc.PublishRaw([]byte(`{"ok":true}`), nil, nil); err != nil || !ok {
				t.Fatalf("PublishRaw #%d failed: ok=%v err=%v", i, ok, err)
			}
		}
		if onStartedCalls.Load() != 1 {
			t.Fatalf("expected onStarted to stay 1 after PublishRaw, got %d", onStartedCalls.Load())
		}
		if stub.publishedRaw.Load() != 3 {
			t.Fatalf("expected 3 raw publishes, got %d", stub.publishedRaw.Load())
		}
	})

	t.Run("failed prestart preserves allowIdleExit until subsequent PublishRaw succeeds", func(t *testing.T) {
		var allowIdleExit atomic.Bool
		allowIdleExit.Store(true)
		var onStartedCalls atomic.Int32
		var attempt atomic.Int32
		stub := &stubLocalAPI{}
		lc := &localAPILifecycle{
			startFn: func() (localAPIService, error) {
				if attempt.Add(1) == 1 {
					return nil, errors.New("port temporarily busy")
				}
				return stub, nil
			},
			onStarted: func() {
				onStartedCalls.Add(1)
				allowIdleExit.Store(false)
			},
		}

		if ok, err := lc.EnsureStarted(nil); err == nil || ok {
			t.Fatalf("expected first EnsureStarted to fail, got ok=%v err=%v", ok, err)
		}
		if !allowIdleExit.Load() || onStartedCalls.Load() != 0 {
			t.Fatalf("failed EnsureStarted must not trigger onStarted: allowIdleExit=%v calls=%d",
				allowIdleExit.Load(), onStartedCalls.Load())
		}

		if ok, err := lc.PublishRaw([]byte(`{"recovered":true}`), nil, nil); err != nil || !ok {
			t.Fatalf("lazy PublishRaw after transient error failed: ok=%v err=%v", ok, err)
		}
		if allowIdleExit.Load() || onStartedCalls.Load() != 1 {
			t.Fatalf("expected lazy PublishRaw to disable allowIdleExit once: allowIdleExit=%v calls=%d",
				allowIdleExit.Load(), onStartedCalls.Load())
		}
	})

	t.Run("Close rejects startup and never fires onStarted", func(t *testing.T) {
		var onStartedCalls atomic.Int32
		var startCalls atomic.Int32
		lc := &localAPILifecycle{
			startFn: func() (localAPIService, error) {
				startCalls.Add(1)
				return &stubLocalAPI{}, nil
			},
			onStarted: func() {
				onStartedCalls.Add(1)
			},
		}
		lc.Close()
		if ok, err := lc.EnsureStarted(nil); err != nil || ok {
			t.Fatalf("EnsureStarted after Close must return false,nil: ok=%v err=%v", ok, err)
		}
		if ok, err := lc.PublishRaw([]byte(`{}`), nil, nil); err != nil || ok {
			t.Fatalf("PublishRaw after Close must return false,nil: ok=%v err=%v", ok, err)
		}
		if startCalls.Load() != 0 || onStartedCalls.Load() != 0 {
			t.Fatalf("closed lifecycle must not start or fire onStarted: starts=%d callbacks=%d",
				startCalls.Load(), onStartedCalls.Load())
		}
	})

	t.Run("concurrent EnsureStarted PublishRaw and Close invoke onStarted at most once and leak zero servers", func(t *testing.T) {
		var createdMu sync.Mutex
		var created []*stubLocalAPI
		var onStartedCalls atomic.Int32
		lc := &localAPILifecycle{
			startFn: func() (localAPIService, error) {
				s := &stubLocalAPI{}
				createdMu.Lock()
				created = append(created, s)
				createdMu.Unlock()
				return s, nil
			},
			onStarted: func() {
				onStartedCalls.Add(1)
			},
		}
		var wg sync.WaitGroup
		for i := 0; i < 8; i++ {
			wg.Add(1)
			go func(id int) {
				defer wg.Done()
				if id%2 == 0 {
					_, _ = lc.EnsureStarted(nil)
				} else {
					_, _ = lc.PublishRaw([]byte(`{"ok":true}`), nil, nil)
				}
			}(i)
		}
		wg.Wait()
		lc.Close()

		if onStartedCalls.Load() != 1 {
			t.Fatalf("expected onStarted to run exactly once under concurrency, got %d", onStartedCalls.Load())
		}
		createdMu.Lock()
		for i, s := range created {
			if s.closed.Load() != 1 {
				t.Fatalf("created server #%d leaked (closed=%d)", i, s.closed.Load())
			}
		}
		createdMu.Unlock()
	})
}
