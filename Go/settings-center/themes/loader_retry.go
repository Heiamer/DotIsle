package themes

import (
	"sync"
	"time"
)

const defaultLibraryRetryCooldown = 2 * time.Second

// libraryLoader coordinates lazy DLL loading with bounded retry cooldown so
// transient failures (e.g. file lock during update) recover automatically
// instead of poisoning the process forever with a cached error.
type libraryLoader[T any] struct {
	mu       sync.Mutex
	val      *T
	lastErr  error
	lastFail time.Time
	cooldown time.Duration
	now      func() time.Time
}

func newLibraryLoader[T any](cooldown time.Duration, now func() time.Time) *libraryLoader[T] {
	if cooldown <= 0 {
		cooldown = defaultLibraryRetryCooldown
	}
	if now == nil {
		now = time.Now
	}
	return &libraryLoader[T]{cooldown: cooldown, now: now}
}

func (l *libraryLoader[T]) getOrOpen(openFn func() (*T, error)) (*T, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.val != nil {
		return l.val, nil
	}
	now := l.now()
	if l.lastErr != nil && !l.lastFail.IsZero() && now.Sub(l.lastFail) < l.cooldown {
		return nil, l.lastErr
	}
	v, err := openFn()
	if err != nil {
		l.lastErr = err
		l.lastFail = now
		return nil, err
	}
	l.val = v
	l.lastErr = nil
	l.lastFail = time.Time{}
	return v, nil
}
