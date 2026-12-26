package localapi

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestP1P2NotificationAndAudioCommandsParity(t *testing.T) {
	root := repoRootFromLocalAPI(t)

	modelBytes, err := os.ReadFile(filepath.Join(root, "Cpp", "island-core", "src", "model.cpp"))
	if err != nil {
		t.Fatalf("read C++ model.cpp: %v", err)
	}
	modelSrc := string(modelBytes)

	pyBytes, err := os.ReadFile(filepath.Join(root, "sdk", "python", "dotisle", "__init__.py"))
	if err != nil {
		t.Fatalf("read Python SDK __init__.py: %v", err)
	}
	pySrc := string(pyBytes)

	expected := []struct {
		group string
		cmd   string
	}{
		{group: "notifications", cmd: "notificationRecoverPermission"},
		{group: "productivity", cmd: "inboxMuteApp"},
		{group: "system", cmd: "audioOutputList"},
		{group: "system", cmd: "audioOutputSetDefault"},
	}

	for _, item := range expected {
		if !publicCommands[item.cmd] {
			t.Fatalf("publicCommands missing %q", item.cmd)
		}
		foundInGroup := false
		for _, c := range featureCommands[item.group] {
			if c == item.cmd {
				foundInGroup = true
				break
			}
		}
		if !foundInGroup {
			t.Fatalf("featureCommands[%q] missing %q", item.group, item.cmd)
		}

		cppNeedleA := `command == L"` + item.cmd + `"`
		cppNeedleB := `command==L"` + item.cmd + `"`
		if !strings.Contains(modelSrc, cppNeedleA) && !strings.Contains(modelSrc, cppNeedleB) {
			t.Fatalf("C++ model.cpp missing dispatch handler for %q", item.cmd)
		}

		pyNeedle := `"` + item.cmd + `"`
		if !strings.Contains(pySrc, pyNeedle) {
			t.Fatalf("Python SDK COMMANDS missing %q", item.cmd)
		}
	}
}
