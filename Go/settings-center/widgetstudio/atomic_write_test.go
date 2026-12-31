package widgetstudio

import (
	"os"
	"path/filepath"
	"testing"
)

func TestWriteFileAtomicCleansUpTmpOnRenameFailure(t *testing.T) {
	dir := t.TempDir()
	// Create a non-empty directory at target path so os.Rename(tmp, target) fails on both Linux and Windows.
	target := filepath.Join(dir, "drafts.json")
	if err := os.MkdirAll(filepath.Join(target, "nested"), 0o755); err != nil {
		t.Fatalf("mkdir target failed: %v", err)
	}
	err := writeFileAtomic(target, []byte(`{"ok":true}`), 0o644)
	if err == nil {
		t.Fatalf("expected writeFileAtomic to fail when target is a directory")
	}
	tmpPath := target + ".tmp"
	if _, statErr := os.Stat(tmpPath); !os.IsNotExist(statErr) {
		t.Fatalf("expected leftover %s to be removed after rename failure, statErr=%v", tmpPath, statErr)
	}
}
