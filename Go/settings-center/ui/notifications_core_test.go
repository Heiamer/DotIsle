package ui

import "testing"

func TestNotificationsCoreHelpers(t *testing.T) {
	if !ShouldShowInboxPermissionBanner("denied") || !ShouldShowInboxPermissionBanner(" DENIED ") {
		t.Fatalf("expected denied access to trigger permission banner")
	}
	for _, st := range []string{"", "allowed", "unavailable", "off"} {
		if ShouldShowInboxPermissionBanner(st) {
			t.Fatalf("did not expect %q to trigger permission banner", st)
		}
	}

	if !CanMuteNotificationEntry("com.wechat", "") || !CanMuteNotificationEntry("", "微信") {
		t.Fatalf("expected non-empty appId or appName to be mutable")
	}
	if CanMuteNotificationEntry("  ", "\t") {
		t.Fatalf("expected blank appId and appName to be non-mutable")
	}

	if got := NormalizeVerificationCode(" 482910 "); got != "482910" {
		t.Fatalf("expected 482910, got %q", got)
	}
	for _, bad := range []string{"", "123", "123456789", "12ab56", "验证码1234"} {
		if got := NormalizeVerificationCode(bad); got != "" {
			t.Fatalf("expected empty for invalid code %q, got %q", bad, got)
		}
	}
}
