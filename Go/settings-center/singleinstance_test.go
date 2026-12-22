package main

import (
	"errors"
	"sync"
	"testing"
	"time"
)

// simulatedKernelMutex models Windows named mutex lifetime semantics:
// the kernel object stays alive as long as at least one open handle refers to it.
type simulatedKernelMutex struct {
	mu          sync.Mutex
	nextHandle  uintptr
	openHandles map[uintptr]struct{}
	closedCount int
}

func newSimulatedKernelMutex() *simulatedKernelMutex {
	return &simulatedKernelMutex{
		nextHandle:  100,
		openHandles: make(map[uintptr]struct{}),
	}
}

func (m *simulatedKernelMutex) create() (uintptr, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	existed := len(m.openHandles) > 0
	m.nextHandle++
	h := m.nextHandle
	m.openHandles[h] = struct{}{}
	if existed {
		return h, errMutexAlreadyExists
	}
	return h, nil
}

func (m *simulatedKernelMutex) close(h uintptr) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	if _, ok := m.openHandles[h]; !ok {
		return errors.New("closing unknown or already-closed handle")
	}
	delete(m.openHandles, h)
	m.closedCount++
	return nil
}

func (m *simulatedKernelMutex) openCount() int {
	m.mu.Lock()
	defer m.mu.Unlock()
	return len(m.openHandles)
}

func (m *simulatedKernelMutex) closed() int {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.closedCount
}

func TestAcquireSingleInstanceInitialSuccessKeepsHandle(t *testing.T) {
	kernel := newSimulatedKernelMutex()
	pidWritten := 0
	wakeCalled := 0
	killCalled := 0

	ok := acquireSingleInstanceWithOps(singleInstanceOps{
		createMutex:  kernel.create,
		closeHandle:  kernel.close,
		wakeAndAwait: func() bool { wakeCalled++; return false },
		killStale:    func() { killCalled++ },
		writePid:     func() { pidWritten++ },
		waitTimeout:  2500 * time.Millisecond,
		pollInterval: 100 * time.Millisecond,
	})
	if !ok {
		t.Fatal("expected initial acquisition to succeed")
	}
	if pidWritten != 1 {
		t.Fatalf("expected writePid once, got %d", pidWritten)
	}
	if wakeCalled != 0 || killCalled != 0 {
		t.Fatalf("unexpected wake=%d kill=%d", wakeCalled, killCalled)
	}
	if got := kernel.openCount(); got != 1 {
		t.Fatalf("expected exactly 1 live handle held by process, got %d", got)
	}
	if got := kernel.closed(); got != 0 {
		t.Fatalf("expected 0 closed handles, got %d", got)
	}
}

func TestAcquireSingleInstanceResidentWakesClosesDuplicateHandle(t *testing.T) {
	kernel := newSimulatedKernelMutex()
	staleHandle, err := kernel.create()
	if err != nil {
		t.Fatalf("seed resident handle: %v", err)
	}

	pidWritten := 0
	killCalled := 0

	ok := acquireSingleInstanceWithOps(singleInstanceOps{
		createMutex:  kernel.create,
		closeHandle:  kernel.close,
		wakeAndAwait: func() bool { return true },
		killStale:    func() { killCalled++ },
		writePid:     func() { pidWritten++ },
		waitTimeout:  2500 * time.Millisecond,
		pollInterval: 100 * time.Millisecond,
	})
	if ok {
		t.Fatal("expected false when resident window acknowledged wake")
	}
	if pidWritten != 0 || killCalled != 0 {
		t.Fatalf("unexpected pidWritten=%d killCalled=%d", pidWritten, killCalled)
	}
	if got := kernel.openCount(); got != 1 {
		t.Fatalf("expected only resident handle open, got %d", got)
	}
	if err := kernel.close(staleHandle); err != nil {
		t.Fatalf("close resident handle: %v", err)
	}
	if got := kernel.openCount(); got != 0 {
		t.Fatalf("leaked handles remaining: %d", got)
	}
}

func TestAcquireSingleInstancePollingClosesEveryAlreadyExistsHandleAndTakesOver(t *testing.T) {
	kernel := newSimulatedKernelMutex()
	staleHandle, err := kernel.create()
	if err != nil {
		t.Fatalf("seed stale handle: %v", err)
	}

	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	pollCount := 0
	killCalled := 0
	pidWritten := 0

	ok := acquireSingleInstanceWithOps(singleInstanceOps{
		createMutex: kernel.create,
		closeHandle: kernel.close,
		wakeAndAwait: func() bool {
			return false
		},
		killStale: func() {
			killCalled++
		},
		writePid: func() {
			pidWritten++
		},
		now: func() time.Time { return now },
		sleep: func(d time.Duration) {
			now = now.Add(d)
			pollCount++
			// Simulate the stale process exiting after 3 poll attempts.
			// If any previous ERROR_ALREADY_EXISTS handle had been leaked,
			// kernel.openHandles would still be non-empty and takeover would fail.
			if pollCount == 4 {
				if err := kernel.close(staleHandle); err != nil {
					t.Errorf("close stale handle: %v", err)
				}
			}
		},
		waitTimeout:  2500 * time.Millisecond,
		pollInterval: 100 * time.Millisecond,
	})
	if !ok {
		t.Fatal("expected takeover to succeed after stale holder released mutex")
	}
	if killCalled != 1 {
		t.Fatalf("expected killStale once, got %d", killCalled)
	}
	if pidWritten != 1 {
		t.Fatalf("expected writePid once, got %d", pidWritten)
	}
	if pollCount != 4 {
		t.Fatalf("expected 4 poll iterations, got %d", pollCount)
	}
	// Only the newly acquired resident handle should remain open (zero leak).
	if got := kernel.openCount(); got != 1 {
		t.Fatalf("expected exactly 1 open handle after takeover, got %d", got)
	}
	// 1 initial duplicate + 3 polling duplicates + 1 stale handle = 5 closes.
	if got := kernel.closed(); got != 5 {
		t.Fatalf("expected 5 total closed handles, got %d", got)
	}
}

func TestAcquireSingleInstanceTimeoutClosesAllDuplicateHandles(t *testing.T) {
	kernel := newSimulatedKernelMutex()
	staleHandle, err := kernel.create()
	if err != nil {
		t.Fatalf("seed stale handle: %v", err)
	}

	now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
	polls := 0
	pidWritten := 0

	ok := acquireSingleInstanceWithOps(singleInstanceOps{
		createMutex:  kernel.create,
		closeHandle:  kernel.close,
		wakeAndAwait: func() bool { return false },
		killStale:    func() {},
		writePid:     func() { pidWritten++ },
		now:          func() time.Time { return now },
		sleep: func(d time.Duration) {
			now = now.Add(d)
			polls++
		},
		waitTimeout:  500 * time.Millisecond,
		pollInterval: 100 * time.Millisecond,
	})
	if ok {
		t.Fatal("expected false on takeover timeout")
	}
	if pidWritten != 0 {
		t.Fatalf("expected writePid not called on timeout, got %d", pidWritten)
	}
	if polls != 5 {
		t.Fatalf("expected 5 polls for 500ms/100ms, got %d", polls)
	}
	// Only the stale owner's handle should still be open.
	if got := kernel.openCount(); got != 1 {
		t.Fatalf("expected 1 open handle (stale owner only), got %d", got)
	}
	if err := kernel.close(staleHandle); err != nil {
		t.Fatalf("close stale handle: %v", err)
	}
	if got := kernel.openCount(); got != 0 {
		t.Fatalf("leaked handles after timeout: %d", got)
	}
}

func TestAcquireSingleInstanceRealSystemErrorsCloseAnyHandleAndFailOpen(t *testing.T) {
	sysErr := errors.New("access denied")

	t.Run("initial system error", func(t *testing.T) {
		var closed []uintptr
		ok := acquireSingleInstanceWithOps(singleInstanceOps{
			createMutex: func() (uintptr, error) { return 77, sysErr },
			closeHandle: func(h uintptr) error { closed = append(closed, h); return nil },
		})
		if !ok {
			t.Fatal("expected fail-open true on non-ERROR_ALREADY_EXISTS error")
		}
		if len(closed) != 1 || closed[0] != 77 {
			t.Fatalf("expected handle 77 closed, got %v", closed)
		}
	})

	t.Run("polling system error", func(t *testing.T) {
		now := time.Date(2026, 12, 21, 12, 0, 0, 0, time.UTC)
		calls := 0
		var closed []uintptr
		ok := acquireSingleInstanceWithOps(singleInstanceOps{
			createMutex: func() (uintptr, error) {
				calls++
				if calls == 1 {
					return 10, errMutexAlreadyExists
				}
				if calls == 2 {
					return 20, errMutexAlreadyExists
				}
				return 30, sysErr
			},
			closeHandle:  func(h uintptr) error { closed = append(closed, h); return nil },
			wakeAndAwait: func() bool { return false },
			killStale:    func() {},
			now:          func() time.Time { return now },
			sleep:        func(d time.Duration) { now = now.Add(d) },
			waitTimeout:  500 * time.Millisecond,
			pollInterval: 100 * time.Millisecond,
		})
		if !ok {
			t.Fatal("expected fail-open true on polling system error")
		}
		if len(closed) != 3 || closed[0] != 10 || closed[1] != 20 || closed[2] != 30 {
			t.Fatalf("expected handles [10 20 30] closed, got %v", closed)
		}
	})
}
