package desktop

import (
	"errors"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

type fakeRetryTimer struct {
	mu      sync.Mutex
	stopped bool
	delay   time.Duration
	fn      func()
}

func (f *fakeRetryTimer) Stop() bool {
	f.mu.Lock()
	defer f.mu.Unlock()
	wasActive := !f.stopped
	f.stopped = true
	return wasActive
}

func (f *fakeRetryTimer) fire() {
	f.mu.Lock()
	if f.stopped {
		f.mu.Unlock()
		return
	}
	fn := f.fn
	f.mu.Unlock()
	if fn != nil {
		fn()
	}
}

func TestHostRetrySchedulerSilentAutoRestartAndReplay(t *testing.T) {
	var nowMu sync.Mutex
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)

	var timersMu sync.Mutex
	var timers []*fakeRetryTimer
	var replayed [][]byte
	var replayMu sync.Mutex

	sched := newHostRetryScheduler(5*time.Second, 60*time.Second, func(raw []byte) error {
		replayMu.Lock()
		replayed = append(replayed, append([]byte(nil), raw...))
		replayMu.Unlock()
		return nil
	})
	sched.now = func() time.Time {
		nowMu.Lock()
		defer nowMu.Unlock()
		return now
	}
	sched.afterFunc = func(d time.Duration, fn func()) retryTimer {
		ft := &fakeRetryTimer{delay: d, fn: fn}
		timersMu.Lock()
		timers = append(timers, ft)
		timersMu.Unlock()
		return ft
	}

	snapshot := []byte(`{"processId":2048,"desktopWidgets":[{"id":"clock-1"}]}` + "\n")
	sched.UpdateSnapshot(snapshot)

	// 模拟宿主子进程异常退出且后续岛端保持静默（无新快照）：调度一次 5 秒延迟重试。
	if !sched.ScheduleRetry() {
		t.Fatal("expected ScheduleRetry to schedule delayed restart")
	}
	if !sched.InCooldown() {
		t.Fatal("expected scheduler to be in cooldown immediately after ScheduleRetry")
	}
	// 冷却期内重复调用不应重复创建定时器。
	if !sched.ScheduleRetry() {
		t.Fatal("expected ScheduleRetry during cooldown to stay scheduled")
	}
	timersMu.Lock()
	if len(timers) != 1 || timers[0].delay != 5*time.Second {
		t.Fatalf("expected 1 timer with 5s delay, got count=%d", len(timers))
	}
	firstTimer := timers[0]
	timersMu.Unlock()

	// 推进时间至 5 秒后触发回调，验证自动拉起并重放最近快照。
	nowMu.Lock()
	now = now.Add(5 * time.Second)
	nowMu.Unlock()
	firstTimer.fire()

	replayMu.Lock()
	if len(replayed) != 1 || string(replayed[0]) != string(snapshot) {
		t.Fatalf("expected single replay of %q, got %q", snapshot, replayed)
	}
	replayMu.Unlock()
	if sched.InCooldown() {
		t.Fatal("expected cooldown to clear after successful retry")
	}
}

func TestHostRetrySchedulerExponentialBackoffCap(t *testing.T) {
	now := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	var delays []time.Duration
	var lastTimer *fakeRetryTimer

	sched := newHostRetryScheduler(5*time.Second, 30*time.Second, func([]byte) error {
		return errors.New("start failed")
	})
	sched.now = func() time.Time { return now }
	sched.afterFunc = func(d time.Duration, fn func()) retryTimer {
		delays = append(delays, d)
		ft := &fakeRetryTimer{delay: d, fn: fn}
		lastTimer = ft
		return ft
	}

	sched.UpdateSnapshot([]byte(`{"processId":1}` + "\n"))
	sched.ScheduleRetry()
	for i := 0; i < 4; i++ {
		now = now.Add(delays[len(delays)-1])
		lastTimer.fire()
	}

	want := []time.Duration{
		5 * time.Second,
		10 * time.Second,
		20 * time.Second,
		30 * time.Second,
		30 * time.Second,
	}
	if len(delays) != len(want) {
		t.Fatalf("delays len=%d want=%d (%v)", len(delays), len(want), delays)
	}
	for i := range want {
		if delays[i] != want[i] {
			t.Fatalf("delay[%d]=%v want=%v (all=%v)", i, delays[i], want[i], delays)
		}
	}
}

func TestHostRetrySchedulerStopCancelsPendingRetryWithoutLeak(t *testing.T) {
	var calls atomic.Int32
	sched := newHostRetryScheduler(40*time.Millisecond, 200*time.Millisecond, func([]byte) error {
		calls.Add(1)
		return nil
	})
	sched.UpdateSnapshot([]byte(`{"processId":99}` + "\n"))
	if !sched.ScheduleRetry() {
		t.Fatal("expected ScheduleRetry to succeed")
	}
	// 冷却期内调用 Stop 必须立即取消待执行定时器，不再触发重试。
	sched.Stop()
	time.Sleep(80 * time.Millisecond)
	if calls.Load() != 0 {
		t.Fatalf("expected 0 retry callbacks after Stop, got %d", calls.Load())
	}
	if sched.ScheduleRetry() {
		t.Fatal("ScheduleRetry after Stop must return false")
	}
}

func TestHostRetrySchedulerConcurrentRace(t *testing.T) {
	var calls atomic.Int32
	sched := newHostRetryScheduler(5*time.Millisecond, 20*time.Millisecond, func(raw []byte) error {
		calls.Add(1)
		if len(raw) == 0 {
			return errors.New("empty raw")
		}
		return nil
	})

	var wg sync.WaitGroup
	for g := 0; g < 8; g++ {
		wg.Add(1)
		go func(id int) {
			defer wg.Done()
			for i := 0; i < 20; i++ {
				sched.UpdateSnapshot([]byte(`{"processId":42}` + "\n"))
				sched.ScheduleRetry()
				_ = sched.InCooldown()
				_ = sched.IsEnabled()
				if i%7 == 0 {
					sched.ResetBackoff()
				}
			}
		}(g)
	}
	wg.Wait()
	sched.Stop()
}
