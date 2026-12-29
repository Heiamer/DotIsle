package desktop

import (
	"bytes"
	"sync"
	"time"
)

const (
	defaultHostRetryInitial = 5 * time.Second
	defaultHostRetryMax     = 60 * time.Second
)

type retryTimer interface {
	Stop() bool
}

type realRetryTimer struct {
	t *time.Timer
}

func (r realRetryTimer) Stop() bool {
	return r.t.Stop()
}

// hostRetryScheduler 负责桌面小组件宿主子进程异常退出后的可取消延迟退避重连与快照重放。
// 该状态机不依赖 Win32 或真实子进程，可在跨平台环境下直接执行并发竞态测试。
type hostRetryScheduler struct {
	mu        sync.Mutex
	initial   time.Duration
	maxDelay  time.Duration
	now       func() time.Time
	afterFunc func(time.Duration, func()) retryTimer

	stopped  bool
	enabled  bool
	attempts int
	retryAt  time.Time
	gen      uint64
	timer    retryTimer
	lastRaw  []byte
	onRetry  func(raw []byte) error
}

func newHostRetryScheduler(initial, maxDelay time.Duration, onRetry func(raw []byte) error) *hostRetryScheduler {
	if initial <= 0 {
		initial = defaultHostRetryInitial
	}
	if maxDelay < initial {
		maxDelay = max(defaultHostRetryMax, initial)
	}
	return &hostRetryScheduler{
		initial:  initial,
		maxDelay: maxDelay,
		now:      time.Now,
		afterFunc: func(d time.Duration, fn func()) retryTimer {
			return realRetryTimer{t: time.AfterFunc(d, fn)}
		},
		onRetry: onRetry,
	}
}

func (s *hostRetryScheduler) backoffDelay(attempt int) time.Duration {
	delay := s.initial
	for i := 0; i < attempt && delay < s.maxDelay; i++ {
		if delay > s.maxDelay/2 {
			return s.maxDelay
		}
		delay *= 2
	}
	if delay > s.maxDelay {
		return s.maxDelay
	}
	return delay
}

// UpdateSnapshot 缓存最近一次有效的标准化小组件快照并标记小组件处于启用状态；
// 若调度器已被 Stop() 永久停止，则不再复活，避免退出期最后一帧交错重激活定时器。
func (s *hostRetryScheduler) UpdateSnapshot(raw []byte) {
	if len(raw) == 0 {
		return
	}
	cp := bytes.Clone(raw)
	s.mu.Lock()
	if s.stopped {
		s.mu.Unlock()
		return
	}
	s.enabled = true
	s.lastRaw = cp
	s.mu.Unlock()
}

// Clear 在小组件关闭或宿主停止时清空缓存快照并取消所有待执行的延迟重试。
func (s *hostRetryScheduler) Clear() {
	s.mu.Lock()
	s.enabled = false
	s.lastRaw = nil
	s.attempts = 0
	s.retryAt = time.Time{}
	s.gen++
	if s.timer != nil {
		s.timer.Stop()
		s.timer = nil
	}
	s.mu.Unlock()
}

// Stop 永久停止重试调度器并立即取消尚未触发的延迟重试定时器。
func (s *hostRetryScheduler) Stop() {
	s.mu.Lock()
	s.stopped = true
	s.enabled = false
	s.lastRaw = nil
	s.attempts = 0
	s.retryAt = time.Time{}
	s.gen++
	if s.timer != nil {
		s.timer.Stop()
		s.timer = nil
	}
	s.mu.Unlock()
}

// ResetBackoff 在宿主成功拉起后清零退避计数并取消待执行的重试定时器。
func (s *hostRetryScheduler) ResetBackoff() {
	s.mu.Lock()
	s.attempts = 0
	s.retryAt = time.Time{}
	s.gen++
	if s.timer != nil {
		s.timer.Stop()
		s.timer = nil
	}
	s.mu.Unlock()
}

// InCooldown 报告当前是否仍处于退避冷却期内。
func (s *hostRetryScheduler) InCooldown() bool {
	s.mu.Lock()
	active := !s.retryAt.IsZero() && s.now().Before(s.retryAt)
	s.mu.Unlock()
	return active
}

// IsEnabled 报告当前是否仍有启用中的小组件配置与缓存快照可供重放。
func (s *hostRetryScheduler) IsEnabled() bool {
	s.mu.Lock()
	ok := !s.stopped && s.enabled && len(s.lastRaw) > 0
	s.mu.Unlock()
	return ok
}

// ScheduleRetry 安排一次可取消的延迟重试。若当前冷却期内已有待执行定时器则不重复调度。
func (s *hostRetryScheduler) ScheduleRetry() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.stopped || !s.enabled || len(s.lastRaw) == 0 || s.onRetry == nil {
		return false
	}
	now := s.now()
	if s.timer != nil && now.Before(s.retryAt) {
		return true
	}
	delay := s.backoffDelay(s.attempts)
	s.attempts++
	s.retryAt = now.Add(delay)
	s.gen++
	myGen := s.gen
	if s.timer != nil {
		s.timer.Stop()
	}
	s.timer = s.afterFunc(delay, func() {
		s.fire(myGen)
	})
	return true
}

func (s *hostRetryScheduler) fire(myGen uint64) {
	s.mu.Lock()
	if s.stopped || !s.enabled || s.gen != myGen || len(s.lastRaw) == 0 {
		s.mu.Unlock()
		return
	}
	s.timer = nil
	raw := bytes.Clone(s.lastRaw)
	onRetry := s.onRetry
	s.mu.Unlock()

	if onRetry == nil {
		return
	}
	if err := onRetry(raw); err != nil {
		s.ScheduleRetry()
		return
	}
	s.mu.Lock()
	if s.gen == myGen {
		s.attempts = 0
		s.retryAt = time.Time{}
	}
	s.mu.Unlock()
}
