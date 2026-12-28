package main

import (
	"errors"
	"sync/atomic"
	"testing"
	"time"
)

func TestOwnerWatcherReattachesAfterCrashSelfHealRestart(t *testing.T) {
	crashDone := make(chan struct{})
	manualDone := make(chan struct{})
	var manualStops atomic.Int32
	var watched []uint32

	w := &ownerWatcher{
		waitFn: func(pid uint32) (bool, func() ownerWaitResult) {
			watched = append(watched, pid)
			if pid == 1001 {
				return true, func() ownerWaitResult {
					<-crashDone
					return ownerWaitResult{exited: true, manualStop: false}
				}
			}
			return true, func() ownerWaitResult {
				<-manualDone
				return ownerWaitResult{exited: true, manualStop: true}
			}
		},
		onManualStop: func() {
			manualStops.Add(1)
		},
	}

	if !w.Watch(1001) {
		t.Fatal("expected initial Watch(1001) to start")
	}
	if w.Watch(1001) {
		t.Fatal("duplicate Watch(1001) must be ignored while active")
	}

	// 主进程 1001 崩溃（非手动退出），不得触发控制中心退出，且必须释放监视状态
	close(crashDone)
	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		w.mu.Lock()
		stillWatching := w.watching
		w.mu.Unlock()
		if !stillWatching {
			break
		}
		time.Sleep(10 * time.Millisecond)
	}
	if manualStops.Load() != 0 {
		t.Fatalf("crash exit must not trigger manualStop, got %d", manualStops.Load())
	}

	// 自愈重启后新 PID 2002 到来，必须成功重新挂载监视，并在手动退出时触发 onManualStop
	if !w.Watch(2002) {
		t.Fatal("Watch(2002) failed after crash self-heal restart")
	}
	close(manualDone)
	deadline = time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) && manualStops.Load() == 0 {
		time.Sleep(10 * time.Millisecond)
	}
	if manualStops.Load() != 1 {
		t.Fatalf("expected manualStop callback once for restarted PID 2002, got %d", manualStops.Load())
	}
	if len(watched) != 2 || watched[0] != 1001 || watched[1] != 2002 {
		t.Fatalf("unexpected watched PID sequence: %v", watched)
	}
}

func TestIsManualOwnerExitCode(t *testing.T) {
	if !isManualOwnerExitCode(0, nil) || !isManualOwnerExitCode(1, nil) ||
		!isManualOwnerExitCode(0x40010004, nil) || !isManualOwnerExitCode(0xC000013A, nil) {
		t.Fatal("normal/manual exit codes must be treated as manual stop")
	}
	if !isManualOwnerExitCode(0xC0000005, errors.New("query failed")) {
		t.Fatal("error querying exit code must fail-safe to manual stop")
	}
	if isManualOwnerExitCode(0xC0000005, nil) {
		t.Fatal("ACCESS_VIOLATION crash exit code must NOT be treated as manual stop")
	}
}
