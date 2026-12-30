package island

import (
	"fmt"
	"path/filepath"
	"sync"
	"time"

	"dotisle/settings/diagnostics"
)

const (
	DefaultMaxCrashRestarts = 2
	DefaultCrashWindow      = 5 * time.Minute
	DefaultBaseBackoff      = 1 * time.Second
	DefaultMaxBackoff       = 16 * time.Second
)

// CrashDecision describes the recovery action for one observed LyricIsland.exe exit.
type CrashDecision struct {
	IsCrash          bool          `json:"isCrash"`
	ExitCode         uint32        `json:"exitCode"`
	ShouldRestart    bool          `json:"shouldRestart"`
	CircuitOpen      bool          `json:"circuitOpen"`
	Backoff          time.Duration `json:"backoff"`
	RestartsInWindow int           `json:"restartsInWindow"`
	Reason           string        `json:"reason"`
}

// CrashRecoverySnapshot is a thread-safe view of the crash recovery state machine.
type CrashRecoverySnapshot struct {
	MaxRestarts      int       `json:"maxRestarts"`
	WindowSeconds    int       `json:"windowSeconds"`
	TotalCrashes     int       `json:"totalCrashes"`
	TotalRestarts    int       `json:"totalRestarts"`
	RestartsInWindow int       `json:"restartsInWindow"`
	CircuitOpen      bool      `json:"circuitOpen"`
	LastExitCode     uint32    `json:"lastExitCode"`
	LastCrashAt      time.Time `json:"lastCrashAt,omitempty"`
	LastBundlePath   string    `json:"lastBundlePath,omitempty"`
}

// CrashRecoveryPolicy enforces bounded exponential backoff and a sliding-window
// circuit breaker for non-zero LyricIsland.exe exits while leaving normal exit
// code 0 untouched.
type CrashRecoveryPolicy struct {
	mu             sync.Mutex
	maxRestarts    int
	window         time.Duration
	baseBackoff    time.Duration
	maxBackoff     time.Duration
	crashTimes     []time.Time
	totalCrashes   int
	totalRestarts  int
	circuitOpen    bool
	lastExitCode   uint32
	lastCrashAt    time.Time
	lastBundlePath string
}

// NewCrashRecoveryPolicy builds a CrashRecoveryPolicy with safe defaults for
// any non-positive parameters.
func NewCrashRecoveryPolicy(maxRestarts int, window, baseBackoff, maxBackoff time.Duration) *CrashRecoveryPolicy {
	if maxRestarts < 0 {
		maxRestarts = 0
	}
	if window <= 0 {
		window = DefaultCrashWindow
	}
	if baseBackoff <= 0 {
		baseBackoff = DefaultBaseBackoff
	}
	if maxBackoff < baseBackoff {
		maxBackoff = baseBackoff
	}
	return &CrashRecoveryPolicy{
		maxRestarts: maxRestarts,
		window:      window,
		baseBackoff: baseBackoff,
		maxBackoff:  maxBackoff,
	}
}

// DefaultCrashRecoveryPolicy returns the production policy: at most 2 automatic
// restarts within a 5-minute sliding window with exponential backoff.
func DefaultCrashRecoveryPolicy() *CrashRecoveryPolicy {
	return NewCrashRecoveryPolicy(
		DefaultMaxCrashRestarts,
		DefaultCrashWindow,
		DefaultBaseBackoff,
		DefaultMaxBackoff,
	)
}

func (p *CrashRecoveryPolicy) pruneLocked(now time.Time) {
	if len(p.crashTimes) == 0 {
		return
	}
	kept := p.crashTimes[:0]
	for _, ts := range p.crashTimes {
		if now.Sub(ts) < p.window {
			kept = append(kept, ts)
		}
	}
	p.crashTimes = kept
}

// EvaluateExit classifies a process exit code and computes whether to restart
// with exponential backoff or trip the circuit breaker.
func (p *CrashRecoveryPolicy) EvaluateExit(exitCode uint32, now time.Time) CrashDecision {
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}

	p.mu.Lock()
	defer p.mu.Unlock()

	p.pruneLocked(now)
	p.lastExitCode = exitCode

	if exitCode == 0 {
		return CrashDecision{
			IsCrash:          false,
			ExitCode:         0,
			ShouldRestart:    false,
			CircuitOpen:      false,
			RestartsInWindow: len(p.crashTimes),
			Reason:           "normal_exit",
		}
	}

	p.totalCrashes++
	p.lastCrashAt = now

	if len(p.crashTimes) >= p.maxRestarts {
		p.circuitOpen = true
		return CrashDecision{
			IsCrash:          true,
			ExitCode:         exitCode,
			ShouldRestart:    false,
			CircuitOpen:      true,
			RestartsInWindow: len(p.crashTimes),
			Reason:           "circuit_breaker_open",
		}
	}

	attempt := len(p.crashTimes)
	backoff := p.baseBackoff
	for i := 0; i < attempt; i++ {
		if backoff >= p.maxBackoff/2 {
			backoff = p.maxBackoff
			break
		}
		backoff *= 2
	}
	if backoff > p.maxBackoff {
		backoff = p.maxBackoff
	}

	p.crashTimes = append(p.crashTimes, now)
	p.totalRestarts++
	p.circuitOpen = false

	return CrashDecision{
		IsCrash:          true,
		ExitCode:         exitCode,
		ShouldRestart:    true,
		CircuitOpen:      false,
		Backoff:          backoff,
		RestartsInWindow: len(p.crashTimes),
		Reason:           "crash_backoff_restart",
	}
}

// RecordBundlePath remembers the latest exported redacted crash diagnostic ZIP.
func (p *CrashRecoveryPolicy) RecordBundlePath(path string) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.lastBundlePath = path
}

// Reset clears the sliding-window crash history and closes the circuit breaker
// so the user can manually restart LyricIsland.exe and resume recovery tracking.
func (p *CrashRecoveryPolicy) Reset() {
	if p == nil {
		return
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	p.crashTimes = nil
	p.circuitOpen = false
	p.lastExitCode = 0
	p.lastCrashAt = time.Time{}
}

// Snapshot returns a point-in-time copy of the crash recovery state.
func (p *CrashRecoveryPolicy) Snapshot(now time.Time) CrashRecoverySnapshot {
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	p.pruneLocked(now)
	return CrashRecoverySnapshot{
		MaxRestarts:      p.maxRestarts,
		WindowSeconds:    int(p.window / time.Second),
		TotalCrashes:     p.totalCrashes,
		TotalRestarts:    p.totalRestarts,
		RestartsInWindow: len(p.crashTimes),
		CircuitOpen:      p.circuitOpen,
		LastExitCode:     p.lastExitCode,
		LastCrashAt:      p.lastCrashAt,
		LastBundlePath:   p.lastBundlePath,
	}
}

// CrashBundleInput captures the runtime context exported when LyricIsland.exe
// exits with a non-zero exit code.
type CrashBundleInput struct {
	DataDir    string
	AppVersion string
	PID        uint32
	ExitCode   uint32
	Decision   CrashDecision
	Now        time.Time
	LastState  map[string]any
	LastError  string
	ExtraLogs  []string
}

// WriteCrashBundle builds and atomically writes a redacted diagnostic ZIP bundle
// into <DataDir>/Diagnostics for post-mortem crash inspection.
func WriteCrashBundle(in CrashBundleInput) (string, error) {
	if in.DataDir == "" {
		return "", fmt.Errorf("crash bundle requires a non-empty data directory")
	}
	now := in.Now
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}

	var cfgSnapshot map[string]any
	if in.LastState != nil {
		if settings, ok := in.LastState["settings"].(map[string]any); ok {
			cfgSnapshot = settings
		}
	}

	logFiles := []string{
		filepath.Join(in.DataDir, "runtime.log"),
		filepath.Join(in.DataDir, "island.log"),
		filepath.Join(in.DataDir, "Logs", "runtime.log"),
		filepath.Join(in.DataDir, "Logs", "island.log"),
	}

	extraLogs := make([]string, 0, len(in.ExtraLogs)+2)
	extraLogs = append(extraLogs, fmt.Sprintf(
		"CRASH_RECOVERY pid=%d exitCode=%d (0x%08X) reason=%s shouldRestart=%v circuitOpen=%v restartsInWindow=%d backoffMs=%d",
		in.PID,
		in.ExitCode,
		in.ExitCode,
		in.Decision.Reason,
		in.Decision.ShouldRestart,
		in.Decision.CircuitOpen,
		in.Decision.RestartsInWindow,
		in.Decision.Backoff.Milliseconds(),
	))
	if in.LastError != "" {
		extraLogs = append(extraLogs, "LAST_PIPE_ERROR "+in.LastError)
	}
	extraLogs = append(extraLogs, in.ExtraLogs...)

	bundle := diagnostics.BuildBundle(diagnostics.BundleInput{
		AppVersion:     in.AppVersion,
		DataDir:        in.DataDir,
		Now:            now,
		ConfigSnapshot: cfgSnapshot,
		NativeDiagnostics: map[string]any{
			"crashRecovery": map[string]any{
				"pid":              in.PID,
				"exitCode":         in.ExitCode,
				"exitCodeHex":      fmt.Sprintf("0x%08X", in.ExitCode),
				"reason":           in.Decision.Reason,
				"shouldRestart":    in.Decision.ShouldRestart,
				"circuitOpen":      in.Decision.CircuitOpen,
				"restartsInWindow": in.Decision.RestartsInWindow,
				"backoffMs":        in.Decision.Backoff.Milliseconds(),
				"lastError":        in.LastError,
			},
		},
		LogFiles:  logFiles,
		ExtraLogs: extraLogs,
	})

	diagDir := filepath.Join(in.DataDir, "Diagnostics")
	return diagnostics.WriteBundleToFile(diagDir, "zip", bundle)
}
