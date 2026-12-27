package localapi

import (
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

func repoRootFromLocalAPI(t *testing.T) string {
	t.Helper()
	_, file, _, ok := runtime.Caller(0)
	if !ok {
		t.Fatalf("unable to locate caller path")
	}
	// Go/settings-center/localapi/contract_parity_test.go -> repo root is 3 levels up.
	return filepath.Clean(filepath.Join(filepath.Dir(file), "..", "..", ".."))
}

func TestModuleManagementCommandsParityWithCpp(t *testing.T) {
	root := repoRootFromLocalAPI(t)
	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	modelSrc := string(modelBytes)

	moduleCmds := []string{
		"moduleRefresh",
		"moduleStage",
		"moduleApply",
		"moduleCancel",
		"moduleRollback",
	}

	group, ok := featureCommands["modules"]
	if !ok {
		t.Fatalf("featureCommands missing \"modules\" group")
	}
	if len(group) != len(moduleCmds) {
		t.Fatalf("expected %d module commands, got %d", len(moduleCmds), len(group))
	}

	for _, cmd := range moduleCmds {
		if !publicCommands[cmd] {
			t.Fatalf("publicCommands missing %q", cmd)
		}
		needle := `command==L"` + cmd + `"`
		if !strings.Contains(modelSrc, needle) {
			t.Fatalf("C++ model.cpp missing dispatch handler for %q (%s)", cmd, needle)
		}
	}
}

func TestProductivityCommandsParityWithCpp(t *testing.T) {
	root := repoRootFromLocalAPI(t)
	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	modelSrc := string(modelBytes)

	requiredCmds := []string{
		"shelfAdd",
		"shelfPin",
		"shelfRemove",
		"shelfClear",
		"shelfOpen",
		"shelfReveal",
		"shelfDragOut",
		"clipboardCapture",
		"clipboardCopy",
		"clipboardPaste",
		"clipboardDragOut",
		"clipboardPin",
		"clipboardRemove",
		"clipboardClear",
		"inboxMarkRead",
		"inboxMarkAllRead",
		"inboxRemove",
		"inboxClear",
		"inboxAction",
		"inboxRefresh",
	}

	group, ok := featureCommands["productivity"]
	if !ok {
		t.Fatalf("featureCommands missing \"productivity\" group")
	}
	if len(group) != len(requiredCmds) {
		t.Fatalf("expected %d productivity commands, got %d (%v)", len(requiredCmds), len(group), group)
	}

	for _, cmd := range requiredCmds {
		if !publicCommands[cmd] {
			t.Fatalf("publicCommands missing %q", cmd)
		}
		needleSpaced := `command == L"` + cmd + `"`
		needleCompact := `command==L"` + cmd + `"`
		if !strings.Contains(modelSrc, needleSpaced) && !strings.Contains(modelSrc, needleCompact) {
			t.Fatalf("C++ model.cpp missing dispatch handler for %q", cmd)
		}
	}
}

func TestAllRequiredTopLevelStateKeysEmittedByCpp(t *testing.T) {
	root := repoRootFromLocalAPI(t)
	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	settingsBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "settings.cpp"))
	if err != nil {
		t.Fatalf("read C++ settings.cpp: %v", err)
	}
	combined := string(modelBytes) + "\n" + string(settingsBytes)

	requiredTopLevelKeys := []string{
		"battery",
		"lyric",
		"moduleManagement",
		"moduleVersions",
		"desktopWidgetError",
		"desktopWidgetSizes",
		"songId",
		"weatherCity",
		"systemHighContrast",
		"systemReduceMotion",
		"artworkSeed",
		"systemAccent",
	}

	for _, key := range requiredTopLevelKeys {
		needle := `SetNamedValue(L"` + key + `"`
		if !strings.Contains(combined, needle) {
			t.Fatalf("C++ state snapshot missing top-level key %q", key)
		}
	}
}

func TestAllFiveDockInputHandlersInvalidateSettingsSnapshot(t *testing.T) {
	root := repoRootFromLocalAPI(t)
	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	modelSrc := string(modelBytes)

	handlers := []string{
		`event.command==L"sideDockSnap"`,
		`event.command==L"taskbarSnap"`,
		`event.command==L"sideDockDetach"`,
		`event.command==L"topEdgeMoveX"`,
		`event.command==L"sideDockMoveY"`,
	}

	for _, h := range handlers {
		idx := strings.Index(modelSrc, h)
		if idx < 0 {
			t.Fatalf("C++ model.cpp missing dock input handler %s", h)
		}
		nextIdx := strings.Index(modelSrc[idx+len(h):], "else if (event.command==")
		end := len(modelSrc)
		if nextIdx >= 0 {
			end = idx + len(h) + nextIdx
		}
		window := modelSrc[idx:end]
		if !strings.Contains(window, "!invalidSettings") {
			t.Fatalf("handler %s missing !invalidSettings guard", h)
		}
		if !strings.Contains(window, "invalidateSettingsSnapshot()") {
			t.Fatalf("handler %s missing invalidateSettingsSnapshot() call", h)
		}
	}
}
