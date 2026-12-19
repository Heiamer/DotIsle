package desktop

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/applog"
)

func TestSupervisorExponentialBackoffAndCircuitBreakerTrip(t *testing.T) {
	sup := NewSupervisor(t.TempDir())
	base := time.Date(2026, 12, 18, 12, 0, 0, 0, time.UTC)

	expectedDelays := []time.Duration{
		2 * time.Second,
		5 * time.Second,
		15 * time.Second,
		30 * time.Second,
	}

	now := base
	for i, wantDelay := range expectedDelays {
		sup.OnStarted(now)
		// Rapid crash after 0.3s (GitHub Issue #26 regression).
		now = now.Add(300 * time.Millisecond)
		tripped, delay := sup.OnFailure(now, "exit status 2")
		if tripped {
			t.Fatalf("crash %d should not trip circuit breaker yet", i+1)
		}
		if delay != wantDelay {
			t.Fatalf("crash %d delay = %v, want %v", i+1, delay, wantDelay)
		}
		if !sup.ShouldWait(now.Add(wantDelay - time.Millisecond)) {
			t.Fatalf("crash %d should wait before backoff expires", i+1)
		}
		if sup.ShouldWait(now.Add(wantDelay)) {
			t.Fatalf("crash %d should allow retry once backoff expires", i+1)
		}
		now = now.Add(wantDelay)
	}

	// 5th consecutive rapid crash trips the circuit breaker and halts restarts.
	sup.OnStarted(now)
	now = now.Add(280 * time.Millisecond)
	tripped, delay := sup.OnFailure(now, "exit status 2")
	if !tripped {
		t.Fatal("5th consecutive crash must trip circuit breaker")
	}
	if delay != 0 {
		t.Fatalf("tripped breaker should not schedule retry delay, got %v", delay)
	}
	if !sup.IsTripped() {
		t.Fatal("IsTripped must be true after 5th crash")
	}
	// Even hours later, automatic restarts remain halted.
	if !sup.ShouldWait(now.Add(2 * time.Hour)) {
		t.Fatal("tripped breaker must halt automatic restarts indefinitely")
	}

	st := sup.Status()
	if !st.Tripped || st.ConsecutiveFailures != DefaultMaxFailures || st.Running {
		t.Fatalf("unexpected status after trip: %+v", st)
	}
	if st.LastError != "exit status 2" {
		t.Fatalf("unexpected lastError: %q", st.LastError)
	}
	if !strings.HasSuffix(filepath.ToSlash(st.LogPath), "/logs/desktop-host.log") {
		t.Fatalf("unexpected logPath: %q", st.LogPath)
	}
}

func TestSupervisorStabilityWindowResetsFailures(t *testing.T) {
	sup := NewSupervisor(t.TempDir())
	now := time.Date(2026, 12, 18, 12, 0, 0, 0, time.UTC)

	// Accumulate 3 rapid failures.
	for i := 0; i < 3; i++ {
		sup.OnStarted(now)
		now = now.Add(300 * time.Millisecond)
		tripped, delay := sup.OnFailure(now, "crash")
		if tripped {
			t.Fatalf("unexpected trip at failure %d", i+1)
		}
		now = now.Add(delay)
	}
	if got := sup.Status().ConsecutiveFailures; got != 3 {
		t.Fatalf("expected 3 consecutive failures, got %d", got)
	}

	// Start and stay healthy for less than stabilityWindow: must NOT reset.
	sup.OnStarted(now)
	if sup.OnHealthyTick(now.Add(DefaultStabilityWindow - time.Second)) {
		t.Fatal("uptime below stability window must not reset failure counter")
	}
	if got := sup.Status().ConsecutiveFailures; got != 3 {
		t.Fatalf("expected failures still 3, got %d", got)
	}

	// Stay healthy past stabilityWindow: must reset failure counter.
	if !sup.OnHealthyTick(now.Add(DefaultStabilityWindow)) {
		t.Fatal("uptime >= stability window must reset failure counter")
	}
	st := sup.Status()
	if st.ConsecutiveFailures != 0 || st.LastError != "" || st.Tripped {
		t.Fatalf("expected clean status after stability reset, got %+v", st)
	}

	// A crash after staying healthy starts back at failure #1 (2s backoff).
	tripped, delay := sup.OnFailure(now.Add(DefaultStabilityWindow+time.Second), "later crash")
	if tripped || delay != DefaultBackoffSchedule[0] {
		t.Fatalf("expected fresh 2s backoff after stability reset, got tripped=%v delay=%v", tripped, delay)
	}
}

func TestSupervisorRetryClearsCircuitBreaker(t *testing.T) {
	sup := NewSupervisor(t.TempDir())
	now := time.Date(2026, 12, 18, 12, 0, 0, 0, time.UTC)

	for i := 0; i < DefaultMaxFailures; i++ {
		sup.OnStarted(now)
		now = now.Add(270 * time.Millisecond)
		sup.OnFailure(now, "fatal")
	}
	if !sup.IsTripped() {
		t.Fatal("expected supervisor to be tripped")
	}

	sup.Retry()
	if sup.IsTripped() {
		t.Fatal("Retry must clear tripped state")
	}
	if sup.ShouldWait(now) {
		t.Fatal("Retry must allow immediate restart")
	}
	st := sup.Status()
	if st.ConsecutiveFailures != 0 || st.LastError != "" || !st.NextRetryAt.IsZero() {
		t.Fatalf("Retry must reset supervisor fields, got %+v", st)
	}
}

func TestDesktopHostLogPreservedAcrossRestarts(t *testing.T) {
	dataDir := t.TempDir()

	// Simulate crash #1 writing to desktop-host.log.
	f1, err := applog.OpenSessionLog(dataDir, "desktop-host.log", applog.DefaultMaxBytes, applog.DefaultMaxBackups)
	if err != nil {
		t.Fatalf("first OpenSessionLog: %v", err)
	}
	_, _ = f1.WriteString("Exception 0xc0000005 crash #1\n")
	_ = f1.Close()

	// Simulate restart #2 opening desktop-host.log without truncating crash #1.
	f2, err := applog.OpenSessionLog(dataDir, "desktop-host.log", applog.DefaultMaxBytes, applog.DefaultMaxBackups)
	if err != nil {
		t.Fatalf("second OpenSessionLog: %v", err)
	}
	_, _ = f2.WriteString("Exception 0xc0000005 crash #2\n")
	_ = f2.Close()

	paths := applog.RotatedPaths(dataDir, "desktop-host.log", applog.DefaultMaxBackups)
	if len(paths) < 2 {
		t.Fatalf("expected active log and rotated backup across restart, got %v", paths)
	}
	var combined strings.Builder
	for _, p := range paths {
		raw, err := os.ReadFile(p)
		if err != nil {
			t.Fatalf("read %s: %v", p, err)
		}
		combined.Write(raw)
	}
	all := combined.String()
	if !strings.Contains(all, "crash #1") || !strings.Contains(all, "crash #2") {
		t.Fatalf("expected both crash traces preserved across restart, got:\n%s", all)
	}
}
