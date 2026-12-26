package localapi

import (
	"os"
	"runtime"
	"testing"
)

func TestDiscoveryFileSDDLPolicy(t *testing.T) {
	validSID := "S-1-5-21-3623811015-3361044348-30300820-1013"
	if !isValidWindowsSID(validSID) {
		t.Fatalf("expected valid SID %q to pass", validSID)
	}
	if !isValidWindowsSID("S-1-5-18") {
		t.Fatalf("expected SYSTEM SID to pass")
	}

	badSIDs := []string{
		"",
		"S-1",
		"S-1-5",
		"S-1-5-",
		"S-1-5--18",
		"WD",
		"AU",
		"S-1-5-21-1-2-3)(A;;FA;;;WD)",
		"S-1-5-21-1-2-3;WD",
		"S-1-5-21-1-2-3 ",
		"S-1-5-21-abc-1000",
	}
	for _, bad := range badSIDs {
		if isValidWindowsSID(bad) {
			t.Errorf("expected invalid SID %q to be rejected", bad)
		}
		if _, err := buildDiscoveryFileSDDL(bad); err == nil {
			t.Errorf("expected buildDiscoveryFileSDDL(%q) to fail", bad)
		}
	}

	sddl, err := buildDiscoveryFileSDDL(validSID)
	if err != nil {
		t.Fatalf("buildDiscoveryFileSDDL failed: %v", err)
	}
	want := "D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")"
	if sddl != want {
		t.Fatalf("unexpected SDDL: got %q, want %q", sddl, want)
	}
	if !verifyDiscoveryFileSDDL(sddl, validSID) {
		t.Fatalf("verifyDiscoveryFileSDDL rejected valid SDDL %q", sddl)
	}

	badSDDLs := []string{
		"D:(A;;FA;;;SY)(A;;FA;;;" + validSID + ")",
		"D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")(A;;FA;;;WD)",
		"D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")(A;;FR;;;AU)",
		"D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")(A;;FR;;;AN)",
		"D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")(A;;FR;;;BU)",
		"D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")(A;;FR;;;S-1-1-0)",
		"D:P(A;;FA;;;SY)(A;;FA;;;" + validSID + ")(A;;FR;;;S-1-5-11)",
		"D:P(A;;FA;;;SY)",
		"D:P(A;;FA;;;" + validSID + ")",
	}
	for _, bad := range badSDDLs {
		if verifyDiscoveryFileSDDL(bad, validSID) {
			t.Errorf("expected insecure SDDL %q to be rejected", bad)
		}
	}
}

func TestDiscoveryFilePermissionsNonWindows(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("covered by TestDiscoveryFileWindowsProtectedACL on Windows")
	}
	dir := t.TempDir()
	s, err := Start(dir, func(string, any) (map[string]any, error) {
		return map[string]any{"success": true}, nil
	})
	if err != nil {
		t.Fatalf("Start failed: %v", err)
	}
	defer s.Close()

	info, err := os.Stat(s.discovery)
	if err != nil {
		t.Fatalf("Stat(%s) failed: %v", s.discovery, err)
	}
	if perm := info.Mode().Perm(); perm != 0600 {
		t.Fatalf("expected discovery file mode 0600, got %#o", perm)
	}
}
