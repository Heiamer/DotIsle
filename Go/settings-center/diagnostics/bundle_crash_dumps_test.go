package diagnostics

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestCollectCrashDumpMetadataAndOfflineBundle(t *testing.T) {
	dir := t.TempDir()
	crashDir := filepath.Join(dir, "CrashDumps")
	if err := os.MkdirAll(crashDir, 0o755); err != nil {
		t.Fatalf("mkdir CrashDumps: %v", err)
	}

	older := filepath.Join(crashDir, "dotisle-crash-20260401T000001Z-pid100-0xC0000005.dmp")
	newer := filepath.Join(crashDir, "dotisle-crash-20260401T000002Z-pid101-0xC0000005.dmp")
	ignored := filepath.Join(crashDir, "notes.txt")
	if err := os.WriteFile(older, []byte("MDMP-older"), 0o600); err != nil {
		t.Fatalf("write older dump: %v", err)
	}
	if err := os.WriteFile(newer, []byte("MDMP-newer-12345"), 0o600); err != nil {
		t.Fatalf("write newer dump: %v", err)
	}
	if err := os.WriteFile(ignored, []byte("ignore me"), 0o600); err != nil {
		t.Fatalf("write ignored file: %v", err)
	}
	t1 := time.Date(2026, 4, 1, 0, 0, 1, 0, time.UTC)
	t2 := time.Date(2026, 4, 1, 0, 0, 2, 0, time.UTC)
	_ = os.Chtimes(older, t1, t1)
	_ = os.Chtimes(newer, t2, t2)

	dumps := CollectCrashDumpMetadata(dir, 10)
	if len(dumps) != 2 {
		t.Fatalf("expected 2 .dmp files, got %d", len(dumps))
	}
	if dumps[0].Name != filepath.Base(newer) || dumps[1].Name != filepath.Base(older) {
		t.Fatalf("expected newest-first order, got %+v", dumps)
	}
	if dumps[0].SizeBytes != int64(len("MDMP-newer-12345")) {
		t.Fatalf("unexpected sizeBytes: %d", dumps[0].SizeBytes)
	}

	bundle := BuildBundle(BundleInput{
		AppVersion: "6.0.0",
		DataDir:    dir,
		Offline:    true,
	})
	if !bundle.Offline {
		t.Fatalf("expected Offline=true in diagnostic bundle")
	}
	if len(bundle.CrashDumps) != 2 {
		t.Fatalf("expected 2 crash dumps attached to bundle, got %d", len(bundle.CrashDumps))
	}
	outPath, err := WriteBundleToFile(filepath.Join(dir, "Diagnostics"), "zip", bundle)
	if err != nil {
		t.Fatalf("WriteBundleToFile failed: %v", err)
	}
	if !strings.HasSuffix(outPath, ".zip") {
		t.Fatalf("expected .zip output path, got %q", outPath)
	}
	if info, err := os.Stat(outPath); err != nil || info.Size() == 0 {
		t.Fatalf("expected non-empty zip file at %q, err=%v", outPath, err)
	}
}
