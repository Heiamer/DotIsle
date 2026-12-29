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

func TestAiSessionInstallHookAllowedAndParityWithCpp(t *testing.T) {
	if !publicCommands["aiSessionInstallHook"] {
		t.Fatalf("publicCommands missing \"aiSessionInstallHook\"")
	}
	foundInExtensions := false
	for _, cmd := range featureCommands["extensions"] {
		if cmd == "aiSessionInstallHook" {
			foundInExtensions = true
			break
		}
	}
	if !foundInExtensions {
		t.Fatalf("featureCommands[\"extensions\"] missing \"aiSessionInstallHook\"")
	}
	root := repoRootFromLocalAPI(t)
	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	if !strings.Contains(string(modelBytes), `command==L"aiSessionInstallHook"`) {
		t.Fatalf("C++ model.cpp missing dispatch handler for aiSessionInstallHook")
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

func TestBatch6LocalAPIWhitelistParityWithCpp(t *testing.T) {
	root := repoRootFromLocalAPI(t)
	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	modelSrc := string(modelBytes)

	expectedNewCommands := []string{
		"shelfCopyToClipboard",
		"shelfPruneMissing",
		"shelfPruneExpired",
		"shelfPin",
		"clipboardSearch",
		"clipboardPaste",
		"clipboardDragOut",
		"calendarTestSource",
		"audioOutputList",
		"audioOutputSwitch",
		"bluetoothDeviceList",
		"bluetoothDeviceControl",
	}
	for _, cmd := range expectedNewCommands {
		if !publicCommands[cmd] {
			t.Fatalf("publicCommands missing %q", cmd)
		}
		needle1 := `command == L"` + cmd + `"`
		needle2 := `command==L"` + cmd + `"`
		if !strings.Contains(modelSrc, needle1) && !strings.Contains(modelSrc, needle2) {
			t.Fatalf("C++ model.cpp missing dispatch handler for %q", cmd)
		}
	}
}

func TestSliderBoundsLyricColorAndV6SnapshotKeysParityWithCpp(t *testing.T) {
	root := repoRootFromLocalAPI(t)

	island20, err := os.ReadFile(filepath.Join(root, "Go", "settings-center", "ui", "island20.go"))
	if err != nil {
		t.Fatalf("read island20.go: %v", err)
	}
	if !strings.Contains(string(island20), `rangeRow("顶部悬空距", "island-top-gap", d.topGap, 0, 24,`) {
		t.Fatalf("island20.go IslandTopGap range must be [0, 24] matching settings_merge.h")
	}

	pagesIsland, err := os.ReadFile(filepath.Join(root, "Go", "settings-center", "ui", "pages_island.go"))
	if err != nil {
		t.Fatalf("read pages_island.go: %v", err)
	}
	pi := string(pagesIsland)
	if !strings.Contains(pi, `"CompactWidth", 260, 180, 420`) {
		t.Fatalf("pages_island.go CompactWidth range must be [180, 420]")
	}
	if !strings.Contains(pi, `"AutoCompactMaxWidth", 420, 260, 600`) {
		t.Fatalf("pages_island.go AutoCompactMaxWidth range must be [260, 600]")
	}
	if !strings.Contains(pi, `"LyricProgressColor", "#DDF6FF"`) {
		t.Fatalf("pages_island.go LyricProgressColor default must be #DDF6FF")
	}

	capture60, err := os.ReadFile(filepath.Join(root, "Go", "settings-center", "ui", "capture60_test.go"))
	if err != nil {
		t.Fatalf("read capture60_test.go: %v", err)
	}
	if strings.Contains(string(capture60), "wordScanProgress") {
		t.Fatalf("capture60_test.go must not contain nonexistent synthetic key wordScanProgress")
	}
}
