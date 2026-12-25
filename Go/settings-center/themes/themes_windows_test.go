//go:build windows

package themes

import (
	"strings"
	"testing"
)

func TestOpenFailsCleanlyWhenModuleDLLMissing(t *testing.T) {
	emptyDir := t.TempDir()
	t.Setenv("DOTISLE_MODULE_DIR", emptyDir)

	l, err := open()
	if err == nil {
		t.Fatalf("open() unexpectedly succeeded with missing DLL: %+v", l)
	}
	if l != nil {
		t.Fatalf("open() returned non-nil library on error: %+v", l)
	}
	if !strings.Contains(err.Error(), "dotisle_themes.dll") {
		t.Fatalf("open() error = %q, want message referencing dotisle_themes.dll", err.Error())
	}
}
