package island

import (
	"archive/zip"
	"io"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestCrashRecoveryNormalExitNeverRestarts(t *testing.T) {
	p := DefaultCrashRecoveryPolicy()
	base := time.Date(2026, 12, 25, 12, 0, 0, 0, time.UTC)

	d := p.EvaluateExit(0, base)
	if d.IsCrash || d.ShouldRestart || d.CircuitOpen || d.Reason != "normal_exit" {
		t.Fatalf("normal exit should never trigger crash recovery: %+v", d)
	}
	snap := p.Snapshot(base)
	if snap.TotalCrashes != 0 || snap.TotalRestarts != 0 || snap.CircuitOpen {
		t.Fatalf("unexpected snapshot after normal exit: %+v", snap)
	}
}

func TestCrashRecoveryBackoffCircuitBreakerAndWindowReset(t *testing.T) {
	p := DefaultCrashRecoveryPolicy()
	base := time.Date(2026, 12, 25, 12, 0, 0, 0, time.UTC)

	// 1st crash -> restart with 1s backoff
	d1 := p.EvaluateExit(0xC0000005, base)
	if !d1.IsCrash || !d1.ShouldRestart || d1.CircuitOpen || d1.Backoff != 1*time.Second || d1.RestartsInWindow != 1 {
		t.Fatalf("unexpected 1st crash decision: %+v", d1)
	}

	// 2nd crash within 5 min -> restart with 2s backoff
	d2 := p.EvaluateExit(1, base.Add(1*time.Minute))
	if !d2.IsCrash || !d2.ShouldRestart || d2.CircuitOpen || d2.Backoff != 2*time.Second || d2.RestartsInWindow != 2 {
		t.Fatalf("unexpected 2nd crash decision: %+v", d2)
	}

	// 3rd crash within 5 min -> circuit breaker opens, stop restarting
	d3 := p.EvaluateExit(0xC0000409, base.Add(2*time.Minute))
	if !d3.IsCrash || d3.ShouldRestart || !d3.CircuitOpen || d3.Reason != "circuit_breaker_open" {
		t.Fatalf("expected circuit breaker open on 3rd crash, got: %+v", d3)
	}

	// After the 5-minute sliding window expires past the 1st crash (at +5m01s),
	// only 1 restart remains in window, so a new crash is allowed to recover again.
	d4 := p.EvaluateExit(2, base.Add(5*time.Minute+time.Second))
	if !d4.IsCrash || !d4.ShouldRestart || d4.CircuitOpen || d4.RestartsInWindow != 2 {
		t.Fatalf("expected sliding window to allow restart after 1st crash expired, got: %+v", d4)
	}

	snap := p.Snapshot(base.Add(5*time.Minute + time.Second))
	if snap.TotalCrashes != 4 || snap.TotalRestarts != 3 || snap.CircuitOpen {
		t.Fatalf("unexpected snapshot after window recovery: %+v", snap)
	}
}

func TestCrashRecoveryConcurrencyAndBundleRedaction(t *testing.T) {
	p := NewCrashRecoveryPolicy(10, 5*time.Minute, 100*time.Millisecond, 1*time.Second)
	base := time.Date(2026, 12, 25, 13, 0, 0, 0, time.UTC)

	var wg sync.WaitGroup
	for g := 0; g < 4; g++ {
		wg.Add(1)
		go func(id int) {
			defer wg.Done()
			for i := 0; i < 10; i++ {
				p.EvaluateExit(uint32(id+1), base.Add(time.Duration(i)*time.Second))
				_ = p.Snapshot(base.Add(time.Duration(i) * time.Second))
			}
		}(g)
	}
	wg.Wait()
	snap := p.Snapshot(base.Add(10 * time.Second))
	if snap.TotalCrashes != 40 || snap.TotalRestarts != 10 || !snap.CircuitOpen {
		t.Fatalf("concurrent crash recovery stats mismatch: %+v", snap)
	}

	// Test WriteCrashBundle redacts secrets in logs, settings, and paths
	dataDir := t.TempDir()
	logPath := filepath.Join(dataDir, "runtime.log")
	rawLog := "2026-12-25 ERR crash url=https://bob:TopSecretPw99@cal.example.com/ics?token=tok_leak_999 path=C:\\Users\\BobPrivate\\DotIsle\n"
	if err := os.WriteFile(logPath, []byte(rawLog), 0o600); err != nil {
		t.Fatal(err)
	}

	bundlePath, err := WriteCrashBundle(CrashBundleInput{
		DataDir:    dataDir,
		AppVersion: "5.6.4",
		PID:        4242,
		ExitCode:   0xC0000005,
		Decision: CrashDecision{
			IsCrash:          true,
			ExitCode:         0xC0000005,
			ShouldRestart:    true,
			Backoff:          1 * time.Second,
			RestartsInWindow: 1,
			Reason:           "crash_backoff_restart",
		},
		Now: base,
		LastState: map[string]any{
			"settings": map[string]any{
				"TaskbarModeEnabled": true,
				"ImapPassword":       "imap-super-secret",
				"CalendarUrl":        "https://bob:CalSecret88@dav.example.com/cal",
			},
		},
		LastError: "Bearer eyJCrashPipeSecretToken123456",
	})
	if err != nil {
		t.Fatalf("WriteCrashBundle failed: %v", err)
	}
	if !strings.HasPrefix(bundlePath, filepath.Join(dataDir, "Diagnostics")) || !strings.HasSuffix(bundlePath, ".zip") {
		t.Fatalf("unexpected crash bundle path: %q", bundlePath)
	}

	zr, err := zip.OpenReader(bundlePath)
	if err != nil {
		t.Fatalf("failed to open exported crash zip: %v", err)
	}
	defer zr.Close()

	foundCrashMarker := false
	for _, f := range zr.File {
		rc, err := f.Open()
		if err != nil {
			t.Fatal(err)
		}
		b, err := io.ReadAll(rc)
		_ = rc.Close()
		if err != nil {
			t.Fatal(err)
		}
		text := string(b)
		for _, secret := range []string{
			"TopSecretPw99",
			"tok_leak_999",
			"BobPrivate",
			"imap-super-secret",
			"CalSecret88",
			"eyJCrashPipeSecretToken123456",
		} {
			if strings.Contains(text, secret) {
				t.Fatalf("secret %q leaked in crash zip entry %s:\n%s", secret, f.Name, text)
			}
		}
		if f.Name == "diagnostics.json" && strings.Contains(text, "0xC0000005") {
			foundCrashMarker = true
		}
	}
	if !foundCrashMarker {
		t.Fatal("expected crash exit code 0xC0000005 in diagnostics.json")
	}
}

func TestCrashRecoveryResetClearsWindowAndAllowsSecondTrip(t *testing.T) {
	p := DefaultCrashRecoveryPolicy()
	base := time.Date(2026, 12, 30, 8, 0, 0, 0, time.UTC)

	// Trip the circuit breaker with 3 crashes in window
	_ = p.EvaluateExit(1, base)
	_ = p.EvaluateExit(2, base.Add(10*time.Second))
	d3 := p.EvaluateExit(3, base.Add(20*time.Second))
	if !d3.CircuitOpen || d3.ShouldRestart {
		t.Fatalf("expected circuit open on 3rd crash, got %+v", d3)
	}

	// Reset must clear sliding window and close circuit
	p.Reset()
	snap := p.Snapshot(base.Add(25 * time.Second))
	if snap.CircuitOpen || snap.RestartsInWindow != 0 || snap.LastExitCode != 0 {
		t.Fatalf("expected clean state after Reset(), got %+v", snap)
	}

	// Subsequent crashes start fresh from 1st backoff and trip again on 3rd
	r1 := p.EvaluateExit(11, base.Add(30*time.Second))
	if !r1.ShouldRestart || r1.CircuitOpen || r1.Backoff != DefaultBaseBackoff || r1.RestartsInWindow != 1 {
		t.Fatalf("expected fresh 1st restart after Reset(), got %+v", r1)
	}
	r2 := p.EvaluateExit(12, base.Add(40*time.Second))
	if !r2.ShouldRestart || r2.CircuitOpen || r2.RestartsInWindow != 2 {
		t.Fatalf("expected 2nd restart after Reset(), got %+v", r2)
	}
	r3 := p.EvaluateExit(13, base.Add(50*time.Second))
	if !r3.CircuitOpen || r3.ShouldRestart {
		t.Fatalf("expected circuit to re-trip on 3rd crash after Reset(), got %+v", r3)
	}
}
