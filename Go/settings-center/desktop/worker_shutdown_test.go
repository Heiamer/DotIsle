package desktop

import (
	"sync/atomic"
	"testing"
	"time"
)

func TestWaitWorkerShutdownGracefulExit(t *testing.T) {
	done := make(chan error, 1)
	go func() {
		time.Sleep(20 * time.Millisecond)
		done <- nil
	}()
	var killed atomic.Bool
	start := time.Now()
	out := waitWorkerShutdown(done, func() { killed.Store(true) }, 300*time.Millisecond, 300*time.Millisecond)
	if !out.Graceful || out.Killed || out.TimedOut || killed.Load() {
		t.Fatalf("expected graceful shutdown without kill, got %+v killed=%v", out, killed.Load())
	}
	if time.Since(start) > 250*time.Millisecond {
		t.Fatalf("expected fast graceful exit, took %v", time.Since(start))
	}
}

func TestWaitWorkerShutdownKillsAfterGraceAndCompletes(t *testing.T) {
	done := make(chan error, 1)
	var killed atomic.Bool
	out := waitWorkerShutdown(done, func() {
		killed.Store(true)
		go func() {
			time.Sleep(20 * time.Millisecond)
			done <- nil
		}()
	}, 40*time.Millisecond, 300*time.Millisecond)
	if out.Graceful || !out.Killed || out.TimedOut || !killed.Load() {
		t.Fatalf("expected killed shutdown without tail timeout, got %+v killed=%v", out, killed.Load())
	}
}

func TestWaitWorkerShutdownBoundedEvenWhenStuck8Seconds(t *testing.T) {
	done := make(chan error) // never completes (simulating an 8s blocked pipe)
	var killed atomic.Bool
	start := time.Now()
	out := waitWorkerShutdown(done, func() { killed.Store(true) }, 50*time.Millisecond, 50*time.Millisecond)
	elapsed := time.Since(start)
	if !out.Killed || !out.TimedOut || !killed.Load() {
		t.Fatalf("expected bounded timeout after kill, got %+v killed=%v", out, killed.Load())
	}
	if elapsed > 400*time.Millisecond {
		t.Fatalf("expected bounded shutdown under 400ms, took %v", elapsed)
	}
}
