package island

import (
	"errors"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

type fakeOwnerWaiter struct {
	ch     chan fakeExit
	closed atomic.Bool
}

type fakeExit struct {
	code    uint32
	codeErr error
	exited  bool
}

func (f *fakeOwnerWaiter) Wait() (uint32, error, bool) {
	ev := <-f.ch
	return ev.code, ev.codeErr, ev.exited
}

func (f *fakeOwnerWaiter) Close() {
	f.closed.Store(true)
}

func TestOwnerWatcherReattachesAfterCrashAndRestartWithNewPID(t *testing.T) {
	var mu sync.Mutex
	waiters := map[uint32]*fakeOwnerWaiter{}
	openCalls := map[uint32]int{}

	var manualStopCount atomic.Int32
	manualStopCh := make(chan struct{}, 4)

	watcher := NewOwnerWatcherWithOpener(func(pid uint32) (ownerProcessWaiter, error) {
		mu.Lock()
		defer mu.Unlock()
		openCalls[pid]++
		if pid == 999 {
			return nil, errors.New("access denied")
		}
		w := &fakeOwnerWaiter{ch: make(chan fakeExit, 1)}
		waiters[pid] = w
		return w, nil
	}, func() {
		manualStopCount.Add(1)
		manualStopCh <- struct{}{}
	})

	// 1. PID=0 与 OpenProcess 失败均不锁死状态
	watcher.Watch(0)
	watcher.Watch(999)
	if watcher.WatchedPID() != 0 {
		t.Fatalf("WatchedPID = %d, want 0 after invalid/failed open", watcher.WatchedPID())
	}

	// 2. 挂载主进程 PID=1001，重复 Watch(1001) 幂等去重
	watcher.Watch(1001)
	watcher.Watch(1001)
	if watcher.WatchedPID() != 1001 {
		t.Fatalf("WatchedPID = %d, want 1001", watcher.WatchedPID())
	}
	mu.Lock()
	if openCalls[1001] != 1 {
		mu.Unlock()
		t.Fatalf("openCalls[1001] = %d, want 1", openCalls[1001])
	}
	w1 := waiters[1001]
	mu.Unlock()

	// 3. 模拟主进程崩溃（0xC0000005 ACCESS_VIOLATION）：不应触发 manualStop，且必须重置 WatchedPID 允许监听新 PID
	w1.ch <- fakeExit{code: 0xC0000005, exited: true}
	deadline := time.Now().Add(500 * time.Millisecond)
	for watcher.WatchedPID() != 0 && time.Now().Before(deadline) {
		time.Sleep(5 * time.Millisecond)
	}
	if watcher.WatchedPID() != 0 {
		t.Fatalf("WatchedPID did not reset after crash, still %d", watcher.WatchedPID())
	}
	if !w1.closed.Load() {
		t.Fatal("crashed owner handle was not closed")
	}
	if manualStopCount.Load() != 0 {
		t.Fatalf("crash exit must not trigger manualStop, got %d", manualStopCount.Load())
	}

	// 4. 主进程重启为新 PID=2002，必须成功重新挂载监听
	watcher.Watch(2002)
	if watcher.WatchedPID() != 2002 {
		t.Fatalf("WatchedPID = %d, want 2002", watcher.WatchedPID())
	}
	mu.Lock()
	w2 := waiters[2002]
	mu.Unlock()

	// 5. 若在 2002 尚未退出前切换为 PID=3003，2002 的陈旧退出事件必须被忽略
	watcher.Watch(3003)
	if watcher.WatchedPID() != 3003 {
		t.Fatalf("WatchedPID = %d, want 3003", watcher.WatchedPID())
	}
	mu.Lock()
	w3 := waiters[3003]
	mu.Unlock()

	w2.ch <- fakeExit{code: 0, exited: true}
	time.Sleep(40 * time.Millisecond)
	if manualStopCount.Load() != 0 {
		t.Fatalf("stale PID=2002 exit must be ignored, got manualStopCount=%d", manualStopCount.Load())
	}

	// 6. 当前主进程 PID=3003 正常手动退出（code=0）必须触发 manualStop
	w3.ch <- fakeExit{code: 0, exited: true}
	select {
	case <-manualStopCh:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("manual stop callback not invoked for active owner PID=3003")
	}
	if manualStopCount.Load() != 1 {
		t.Fatalf("manualStopCount = %d, want 1", manualStopCount.Load())
	}
}
