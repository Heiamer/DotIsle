package desktop

import (
	"path/filepath"
	"sync"
	"time"

	"dotisle/settings/applog"
)

const (
	// DefaultMaxFailures is the number of consecutive crashes before the
	// desktop widget host circuit breaker trips and halts automatic restarts.
	DefaultMaxFailures = 5
	// DefaultStabilityWindow is the minimum healthy uptime required before
	// resetting the consecutive failure counter. Rapid crashes (such as the
	// 0.3s exits in Issue #26) do not reset the counter.
	DefaultStabilityWindow = 30 * time.Second
)

// DefaultBackoffSchedule defines bounded exponential backoff delays between
// consecutive desktop widget host restart attempts.
var DefaultBackoffSchedule = []time.Duration{
	2 * time.Second,
	5 * time.Second,
	15 * time.Second,
	30 * time.Second,
}

// HostStatus snapshots the desktop widget host supervisor health for UI display.
type HostStatus struct {
	Running             bool
	Tripped             bool
	ConsecutiveFailures int
	LastError           string
	NextRetryAt         time.Time
	LogPath             string
}

// Supervisor tracks restart backoff, uptime stability, and circuit-breaker state
// for the desktop widget host child process.
type Supervisor struct {
	mu                  sync.Mutex
	backoff             []time.Duration
	maxFailures         int
	stabilityWindow     time.Duration
	logPath             string
	running             bool
	tripped             bool
	consecutiveFailures int
	startedAt           time.Time
	retryAt             time.Time
	lastError           string
}

// NewSupervisor creates a desktop host supervisor configured with bounded
// exponential backoff and a circuit breaker.
func NewSupervisor(dataDir string) *Supervisor {
	return &Supervisor{
		backoff:         append([]time.Duration(nil), DefaultBackoffSchedule...),
		maxFailures:     DefaultMaxFailures,
		stabilityWindow: DefaultStabilityWindow,
		logPath:         filepath.Join(applog.LogsDir(dataDir), "desktop-host.log"),
	}
}

// ShouldWait reports whether launching a new worker must wait (either because
// the circuit breaker is tripped or because the current backoff window has not
// elapsed).
func (s *Supervisor) ShouldWait(now time.Time) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.tripped {
		return true
	}
	return !s.retryAt.IsZero() && now.Before(s.retryAt)
}

// IsTripped reports whether automatic restarts are halted by the circuit breaker.
func (s *Supervisor) IsTripped() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.tripped
}

// OnStarted marks the worker process as running at now.
func (s *Supervisor) OnStarted(now time.Time) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.running = true
	s.startedAt = now
	s.retryAt = time.Time{}
}

// OnHealthyTick checks whether the running worker has stayed up past the
// stability window and resets the consecutive failure counter if so.
func (s *Supervisor) OnHealthyTick(now time.Time) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if !s.running || s.consecutiveFailures == 0 || s.startedAt.IsZero() {
		return false
	}
	if now.Sub(s.startedAt) >= s.stabilityWindow {
		s.consecutiveFailures = 0
		s.lastError = ""
		return true
	}
	return false
}

// OnFailure records a worker exit or launch failure, advances exponential
// backoff, and trips the circuit breaker once consecutive failures reach
// maxFailures. Returns whether the breaker tripped and the scheduled delay.
func (s *Supervisor) OnFailure(now time.Time, errMsg string) (tripped bool, delay time.Duration) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.running && !s.startedAt.IsZero() && now.Sub(s.startedAt) >= s.stabilityWindow {
		s.consecutiveFailures = 0
	}
	s.running = false
	s.startedAt = time.Time{}
	s.consecutiveFailures++
	s.lastError = errMsg

	if s.consecutiveFailures >= s.maxFailures {
		s.tripped = true
		s.retryAt = time.Time{}
		return true, 0
	}

	idx := s.consecutiveFailures - 1
	if idx >= len(s.backoff) {
		idx = len(s.backoff) - 1
	}
	if idx >= 0 {
		delay = s.backoff[idx]
	}
	s.retryAt = now.Add(delay)
	return false, delay
}

// OnStopped marks the worker stopped without altering failure history.
func (s *Supervisor) OnStopped() {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.running = false
	s.startedAt = time.Time{}
	s.retryAt = time.Time{}
}

// OnDisabled clears fault state when desktop widgets are explicitly disabled.
func (s *Supervisor) OnDisabled() {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.running = false
	s.tripped = false
	s.consecutiveFailures = 0
	s.startedAt = time.Time{}
	s.retryAt = time.Time{}
	s.lastError = ""
}

// Retry resets the circuit breaker and clears any pending backoff delay so the
// next Apply call starts the worker immediately.
func (s *Supervisor) Retry() {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.tripped = false
	s.consecutiveFailures = 0
	s.retryAt = time.Time{}
	s.lastError = ""
}

// Status returns a point-in-time snapshot of the supervisor state.
func (s *Supervisor) Status() HostStatus {
	s.mu.Lock()
	defer s.mu.Unlock()
	return HostStatus{
		Running:             s.running,
		Tripped:             s.tripped,
		ConsecutiveFailures: s.consecutiveFailures,
		LastError:           s.lastError,
		NextRetryAt:         s.retryAt,
		LogPath:             s.logPath,
	}
}
