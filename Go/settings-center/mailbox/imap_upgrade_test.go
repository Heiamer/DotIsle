package mailbox

import "testing"

func TestValidateAutoInfersExtendedProviders(t *testing.T) {
	cases := []struct {
		addr   string
		expect string
	}{
		{"dev@outlook.com", "outlook.office365.com"},
		{"dev@hotmail.com", "outlook.office365.com"},
		{"dev@icloud.com", "imap.mail.me.com"},
		{"dev@aliyun.com", "imap.aliyun.com"},
		{"dev@sina.com", "imap.sina.com"},
	}
	for _, tc := range cases {
		acc, err := Validate(Account{Address: tc.addr, Secret: "app-password"})
		if err != nil {
			t.Fatalf("Validate(%s) unexpected error: %v", tc.addr, err)
		}
		if acc.Server != tc.expect {
			t.Fatalf("Validate(%s) server = %q, want %q", tc.addr, acc.Server, tc.expect)
		}
	}
}

func TestWebmailURLMapping(t *testing.T) {
	if got := WebmailURL("test@qq.com"); got != "https://mail.qq.com/" {
		t.Fatalf("unexpected qq webmail url: %q", got)
	}
	if got := WebmailURL("test@outlook.com"); got != "https://outlook.live.com/mail/" {
		t.Fatalf("unexpected outlook webmail url: %q", got)
	}
	if got := WebmailURL("test@unknown-private.invalid"); got != "" {
		t.Fatalf("expected empty url for unknown domain, got %q", got)
	}
}
