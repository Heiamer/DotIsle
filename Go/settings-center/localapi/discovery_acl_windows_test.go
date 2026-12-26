//go:build windows

package localapi

import (
	"strings"
	"testing"

	"golang.org/x/sys/windows"
)

func TestDiscoveryFileWindowsProtectedACL(t *testing.T) {
	dir := t.TempDir()
	s, err := Start(dir, func(string, any) (map[string]any, error) {
		return map[string]any{"success": true}, nil
	})
	if err != nil {
		t.Fatalf("Start failed: %v", err)
	}
	defer s.Close()

	sd, err := windows.GetNamedSecurityInfo(s.discovery, windows.SE_FILE_OBJECT, windows.DACL_SECURITY_INFORMATION)
	if err != nil {
		t.Fatalf("GetNamedSecurityInfo(%s) failed: %v", s.discovery, err)
	}
	control, _, err := sd.Control()
	if err != nil {
		t.Fatalf("sd.Control failed: %v", err)
	}
	if control&windows.SE_DACL_PROTECTED == 0 {
		t.Fatalf("expected SE_DACL_PROTECTED on %s, got control=%#x", s.discovery, control)
	}

	tokenUser, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		t.Fatalf("GetTokenUser failed: %v", err)
	}
	userSID := tokenUser.User.Sid.String()
	sddl := sd.String()
	if !strings.Contains(sddl, "D:P") {
		t.Fatalf("expected protected DACL D:P, got SDDL %q", sddl)
	}
	if !strings.Contains(sddl, ";;;SY)") {
		t.Fatalf("expected SYSTEM ACE in SDDL %q", sddl)
	}
	// Windows ConvertSecurityDescriptorToStringSecurityDescriptor 会将内置管理员 SID (S-1-5-21-...-500)
	// 规范化为 SDDL 别名 LA，将 SYSTEM (S-1-5-18) 规范化为 SY。
	hasUserACE := strings.Contains(sddl, ";;;"+userSID+")") ||
		(strings.HasSuffix(userSID, "-500") && strings.Contains(sddl, ";;;LA)")) ||
		(userSID == "S-1-5-18" && strings.Contains(sddl, ";;;SY)"))
	if !hasUserACE {
		t.Fatalf("expected current user SID %s ACE in SDDL %q", userSID, sddl)
	}
	for _, forbidden := range []string{";;;WD)", ";;;AU)", ";;;AN)", ";;;BU)", ";;;S-1-1-0)", ";;;S-1-5-11)"} {
		if strings.Contains(sddl, forbidden) {
			t.Fatalf("discovery file SDDL %q must not grant access to broad trustee %s", sddl, forbidden)
		}
	}
}
