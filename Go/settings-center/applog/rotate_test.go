package applog

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestRotatingWriterCapsSizeAndBackups(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "logs", "settings-center.log")
	w, err := NewRotatingWriter(path, 64, 3)
	if err != nil {
		t.Fatalf("NewRotatingWriter: %v", err)
	}
	defer w.Close()

	for i := 0; i < 12; i++ {
		line := strings.Repeat("a", 30) + "\n"
		if _, err := w.Write([]byte(line)); err != nil {
			t.Fatalf("write %d: %v", i, err)
		}
	}

	paths := RotatedPaths(dir, "settings-center.log", 3)
	if len(paths) != 4 {
		t.Fatalf("expected active + 3 backups (4 files), got %d: %v", len(paths), paths)
	}
	if _, err := os.Stat(path + ".4"); err == nil {
		t.Fatal("backup .4 should not exist when maxBackups=3")
	}
	for _, p := range paths {
		info, err := os.Stat(p)
		if err != nil {
			t.Fatalf("stat %s: %v", p, err)
		}
		if info.Size() > 64 {
			t.Fatalf("file %s exceeded maxBytes: %d > 64", p, info.Size())
		}
	}
}

func TestOpenSessionLogPreservesCrashTraceAcrossRestarts(t *testing.T) {
	dir := t.TempDir()

	// Simulate 4 crash restarts; the last 3 previous crash traces + active log must survive.
	for i := 1; i <= 4; i++ {
		f, err := OpenSessionLog(dir, "desktop-host.log", 1024, 3)
		if err != nil {
			t.Fatalf("restart %d: %v", i, err)
		}
		_, err = f.WriteString("crash-trace-" + string(rune('0'+i)) + "\n")
		_ = f.Close()
		if err != nil {
			t.Fatalf("write %d: %v", i, err)
		}
	}

	active, err := os.ReadFile(filepath.Join(dir, "logs", "desktop-host.log"))
	if err != nil {
		t.Fatalf("read active: %v", err)
	}
	if !strings.Contains(string(active), "crash-trace-4") {
		t.Fatalf("active log missing latest trace: %q", string(active))
	}

	b1, err := os.ReadFile(filepath.Join(dir, "logs", "desktop-host.log.1"))
	if err != nil {
		t.Fatalf("read .1: %v", err)
	}
	if !strings.Contains(string(b1), "crash-trace-3") {
		t.Fatalf("backup .1 missing crash-trace-3: %q", string(b1))
	}

	b2, err := os.ReadFile(filepath.Join(dir, "logs", "desktop-host.log.2"))
	if err != nil {
		t.Fatalf("read .2: %v", err)
	}
	if !strings.Contains(string(b2), "crash-trace-2") {
		t.Fatalf("backup .2 missing crash-trace-2: %q", string(b2))
	}

	b3, err := os.ReadFile(filepath.Join(dir, "logs", "desktop-host.log.3"))
	if err != nil {
		t.Fatalf("read .3: %v", err)
	}
	if !strings.Contains(string(b3), "crash-trace-1") {
		t.Fatalf("backup .3 missing crash-trace-1: %q", string(b3))
	}

	if _, err := os.Stat(filepath.Join(dir, "logs", "desktop-host.log.4")); err == nil {
		t.Fatal("backup .4 should not exist when maxBackups=3")
	}
}

func TestOpenSessionLogTrimsOversizedBackup(t *testing.T) {
	dir := t.TempDir()
	f, err := OpenSessionLog(dir, "desktop-host.log", 128, 3)
	if err != nil {
		t.Fatalf("initial open: %v", err)
	}
	_, _ = f.WriteString(strings.Repeat("x", 300) + "FINAL_CRASH_LINE\n")
	_ = f.Close()

	f2, err := OpenSessionLog(dir, "desktop-host.log", 128, 3)
	if err != nil {
		t.Fatalf("second open: %v", err)
	}
	_ = f2.Close()

	b1, err := os.ReadFile(filepath.Join(dir, "logs", "desktop-host.log.1"))
	if err != nil {
		t.Fatalf("read .1: %v", err)
	}
	if len(b1) > 128 {
		t.Fatalf("expected rotated backup <= 128 bytes, got %d", len(b1))
	}
	if !strings.Contains(string(b1), "FINAL_CRASH_LINE") {
		t.Fatalf("expected trimmed backup to preserve tail crash line, got %q", string(b1))
	}
}
