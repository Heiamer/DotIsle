//go:build windows

package widgetstudio

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"golang.org/x/sys/windows"
)

func TestWindowsProviderDPAPIRoundtripAndProtectedDACL(t *testing.T) {
	ws := NewStudioWorkspace(t.TempDir())
	secretKey := "sk-win-dpapi-roundtrip-9f3a"
	cfg := ProviderConfig{
		Provider: ProviderAnthropic,
		BaseURL:  "https://api.anthropic.com",
		APIKey:   secretKey,
		Model:    "claude-3-5-sonnet-latest",
	}
	if err := ws.SaveProvider(cfg); err != nil {
		t.Fatalf("SaveProvider failed: %v", err)
	}

	providerPath := filepath.Join(ws.Dir, "provider.json")
	raw, err := os.ReadFile(providerPath)
	if err != nil {
		t.Fatalf("read provider.json: %v", err)
	}
	rawStr := string(raw)
	if strings.Contains(rawStr, secretKey) || strings.Contains(rawStr, `"apiKey"`) {
		t.Fatalf("provider.json must not contain plaintext apiKey: %s", rawStr)
	}
	if !strings.Contains(rawStr, `"apiKeyDpapi"`) {
		t.Fatalf("expected apiKeyDpapi ciphertext field in provider.json: %s", rawStr)
	}

	loaded, err := ws.LoadProviderWithError()
	if err != nil {
		t.Fatalf("LoadProviderWithError failed: %v", err)
	}
	if loaded.APIKey != secretKey || loaded.BaseURL != cfg.BaseURL || loaded.Model != cfg.Model {
		t.Fatalf("loaded provider mismatch: %+v", loaded)
	}

	assertProtectedProviderDACL(t, providerPath)
}

func TestWindowsLegacyPlaintextMigrationToDPAPI(t *testing.T) {
	ws := NewStudioWorkspace(t.TempDir())
	if err := os.MkdirAll(ws.Dir, 0o700); err != nil {
		t.Fatalf("mkdir ws: %v", err)
	}
	legacyKey := "sk-legacy-plaintext-migrate-7c21"
	providerPath := filepath.Join(ws.Dir, "provider.json")
	legacyJSON := `{"provider":"openai_compatible","baseUrl":"https://api.deepseek.com/v1","apiKey":"` + legacyKey + `","model":"deepseek-chat"}`
	if err := os.WriteFile(providerPath, []byte(legacyJSON), 0o600); err != nil {
		t.Fatalf("write legacy provider.json: %v", err)
	}

	loaded, err := ws.LoadProviderWithError()
	if err != nil {
		t.Fatalf("expected legacy migration to succeed on Windows: %v", err)
	}
	if loaded.APIKey != legacyKey {
		t.Fatalf("migrated APIKey mismatch")
	}

	afterRaw, err := os.ReadFile(providerPath)
	if err != nil {
		t.Fatalf("read migrated provider.json: %v", err)
	}
	afterStr := string(afterRaw)
	if strings.Contains(afterStr, legacyKey) || strings.Contains(afterStr, `"apiKey"`) {
		t.Fatalf("migrated provider.json must no longer contain plaintext apiKey: %s", afterStr)
	}
	if !strings.Contains(afterStr, `"apiKeyDpapi"`) {
		t.Fatalf("expected apiKeyDpapi after migration: %s", afterStr)
	}
	assertProtectedProviderDACL(t, providerPath)
}

func assertProtectedProviderDACL(t *testing.T, path string) {
	t.Helper()
	sd, err := windows.GetNamedSecurityInfo(path, windows.SE_FILE_OBJECT, windows.DACL_SECURITY_INFORMATION)
	if err != nil {
		t.Fatalf("GetNamedSecurityInfo(%s) failed: %v", path, err)
	}
	control, _, err := sd.Control()
	if err != nil {
		t.Fatalf("sd.Control failed: %v", err)
	}
	if control&windows.SE_DACL_PROTECTED == 0 {
		t.Fatalf("expected SE_DACL_PROTECTED on %s, got control=%#x", path, control)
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
	hasUserACE := strings.Contains(sddl, ";;;"+userSID+")") ||
		(strings.HasSuffix(userSID, "-500") && strings.Contains(sddl, ";;;LA)")) ||
		(userSID == "S-1-5-18" && strings.Contains(sddl, ";;;SY)"))
	if !hasUserACE {
		t.Fatalf("expected current user SID %s ACE in SDDL %q", userSID, sddl)
	}
	for _, forbidden := range []string{";;;WD)", ";;;AU)", ";;;AN)", ";;;BU)", ";;;S-1-1-0)", ";;;S-1-5-11)"} {
		if strings.Contains(sddl, forbidden) {
			t.Fatalf("provider.json SDDL %q must not grant access to broad trustee %s", sddl, forbidden)
		}
	}
}
