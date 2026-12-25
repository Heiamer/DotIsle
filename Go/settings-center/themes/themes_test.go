package themes

import (
	"errors"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strings"
	"sync"
	"testing"
)

func TestModuleDirEnvOverrideAndFallback(t *testing.T) {
	want := t.TempDir()
	t.Setenv("DOTISLE_MODULE_DIR", want)
	if got := moduleDir(); got != want {
		t.Fatalf("moduleDir() with DOTISLE_MODULE_DIR = %q, want %q", got, want)
	}

	t.Setenv("DOTISLE_MODULE_DIR", "")
	fallback := moduleDir()
	if fallback == "" {
		t.Fatal("moduleDir() fallback returned empty string")
	}
	if !filepath.IsAbs(fallback) {
		t.Fatalf("moduleDir() fallback %q is not an absolute path", fallback)
	}
}

func TestNonWindowsStubReturnsExplicitUnsupportedError(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("non-Windows stub test only runs on !windows")
	}

	var out map[string]any
	if err := Call("describe", nil, &out); !errors.Is(err, ErrUnsupportedPlatform) {
		t.Fatalf("Call(describe) err = %v, want ErrUnsupportedPlatform", err)
	}
	if out != nil {
		t.Fatalf("Call(describe) populated out=%v on unsupported platform", out)
	}

	if s, err := SchemeOf(0xFF007AFF, true); !errors.Is(err, ErrUnsupportedPlatform) || s != (Scheme{}) {
		t.Fatalf("SchemeOf() = (%+v, %v), want zero Scheme and ErrUnsupportedPlatform", s, err)
	}
	if r, err := RolesOf(0xFF007AFF, false, true, false); !errors.Is(err, ErrUnsupportedPlatform) || r != (Roles{}) {
		t.Fatalf("RolesOf() = (%+v, %v), want zero Roles and ErrUnsupportedPlatform", r, err)
	}
	if m, err := ResolveCenter("auto", nil, nil, 0, true, false); !errors.Is(err, ErrUnsupportedPlatform) || m != nil {
		t.Fatalf("ResolveCenter() = (%v, %v), want nil and ErrUnsupportedPlatform", m, err)
	}
	if s, err := RolesUi(map[string]any{"primary": 1}); !errors.Is(err, ErrUnsupportedPlatform) || s != (Scheme{}) {
		t.Fatalf("RolesUi() = (%+v, %v), want zero Scheme and ErrUnsupportedPlatform", s, err)
	}
	if m, err := RolesMix(map[string]any{"primary": 1}, map[string]any{"primary": 2}, 0.5); !errors.Is(err, ErrUnsupportedPlatform) || m != nil {
		t.Fatalf("RolesMix() = (%v, %v), want nil and ErrUnsupportedPlatform", m, err)
	}

	// Verify concurrent calls are race-free.
	var wg sync.WaitGroup
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			if err := Call("scheme", map[string]any{"seed": uint32(1)}, nil); !errors.Is(err, ErrUnsupportedPlatform) {
				t.Errorf("concurrent Call err = %v, want ErrUnsupportedPlatform", err)
			}
		}()
	}
	wg.Wait()
}

func TestStaticHygieneNoFrozenSyscallDLLOrLegacySort(t *testing.T) {
	root, err := filepath.Abs("..")
	if err != nil {
		t.Fatalf("resolve module root: %v", err)
	}

	forbiddenLazyDLL := "syscall." + "NewLazyDLL"
	forbiddenLoadDLL := "syscall." + "LoadDLL"
	legacySortPkg := "so" + "rt"
	legacySortImport := `"` + legacySortPkg + `"`
	legacySortCallRE := regexp.MustCompile(`\b` + legacySortPkg + `\.`)

	migratedWindowsFiles := map[string]bool{
		"themes/themes_windows.go":        false,
		"lyrics/taskbar_match_windows.go": false,
		"ui/backup_filedialog_windows.go": false,
		"ui/clipboard_windows.go":         false,
		"ui/filedialog_windows.go":        false,
	}

	err = filepath.WalkDir(root, func(path string, d os.DirEntry, walkErr error) error {
		if walkErr != nil {
			return walkErr
		}
		if d.IsDir() {
			if strings.HasPrefix(d.Name(), ".") {
				return filepath.SkipDir
			}
			return nil
		}
		if !strings.HasSuffix(path, ".go") {
			return nil
		}
		rel, err := filepath.Rel(root, path)
		if err != nil {
			return err
		}
		rel = filepath.ToSlash(rel)

		raw, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		src := string(raw)

		if strings.Contains(src, forbiddenLazyDLL) {
			t.Errorf("%s still references %s", rel, forbiddenLazyDLL)
		}
		if strings.Contains(src, forbiddenLoadDLL) {
			t.Errorf("%s still references %s", rel, forbiddenLoadDLL)
		}
		if strings.Contains(src, legacySortImport) {
			t.Errorf("%s still imports legacy sort package", rel)
		}
		if legacySortCallRE.MatchString(src) {
			t.Errorf("%s still calls legacy %s helper", rel, legacySortPkg)
		}

		if _, tracked := migratedWindowsFiles[rel]; tracked {
			migratedWindowsFiles[rel] = true
			if !strings.Contains(src, `"golang.org/x/sys/windows"`) {
				t.Errorf("%s must import golang.org/x/sys/windows", rel)
			}
			if strings.Contains(src, `"`+"syscall"+`"`) {
				t.Errorf("%s must not import frozen syscall package", rel)
			}
		}
		return nil
	})
	if err != nil {
		t.Fatalf("walk %s: %v", root, err)
	}

	for rel, seen := range migratedWindowsFiles {
		if !seen {
			t.Errorf("expected migrated Windows file %s was not found", rel)
		}
	}
}
