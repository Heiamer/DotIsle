package mailbox

import (
	"strings"
	"testing"
	"time"
)

func TestSMTPServerForCommonProviders(t *testing.T) {
	cases := []struct {
		acc      Account
		wantHost string
		wantPort string
		wantTLS  bool
	}{
		{Account{Address: "u@qq.com"}, "smtp.qq.com", "465", true},
		{Account{Address: "u@foxmail.com"}, "smtp.qq.com", "465", true},
		{Account{Address: "u@163.com"}, "smtp.163.com", "465", true},
		{Account{Address: "u@yeah.net"}, "smtp.yeah.net", "465", true},
		{Account{Address: "u@139.com"}, "smtp.139.com", "465", true},
		{Account{Address: "u@189.cn"}, "smtp.189.cn", "465", true},
		{Account{Address: "u@outlook.com"}, "smtp.office365.com", "587", false},
		{Account{Address: "u@corp.example", Server: "imap.corp.example"}, "smtp.corp.example", "465", true},
	}
	for _, tc := range cases {
		h, p, tlsMode, err := SMTPServerFor(tc.acc)
		if err != nil {
			t.Fatalf("SMTPServerFor(%+v) error: %v", tc.acc, err)
		}
		if h != tc.wantHost || p != tc.wantPort || tlsMode != tc.wantTLS {
			t.Fatalf("SMTPServerFor(%+v) = (%q,%q,%v), want (%q,%q,%v)", tc.acc, h, p, tlsMode, tc.wantHost, tc.wantPort, tc.wantTLS)
		}
	}
}

func TestBuildRFC5322MessageValidAndRejectsInjection(t *testing.T) {
	raw, err := BuildRFC5322Message("sender@qq.com", OutgoingMail{
		To:        "receiver@163.com",
		Subject:   "测试回复邮件",
		Body:      "第一行\n第二行内容",
		InReplyTo: "abc@example.com",
	}, time.Date(2026, 12, 28, 4, 0, 0, 0, time.UTC))
	if err != nil {
		t.Fatalf("BuildRFC5322Message failed: %v", err)
	}
	s := string(raw)
	if !strings.Contains(s, "From: <sender@qq.com>\r\n") || !strings.Contains(s, "To: <receiver@163.com>\r\n") {
		t.Fatalf("missing From/To headers:\n%s", s)
	}
	if !strings.Contains(s, "In-Reply-To: <abc@example.com>\r\n") {
		t.Fatalf("missing In-Reply-To header:\n%s", s)
	}
	if !strings.Contains(s, "Content-Transfer-Encoding: base64\r\n") {
		t.Fatalf("missing base64 transfer encoding:\n%s", s)
	}
	if _, err := BuildRFC5322Message("sender@qq.com", OutgoingMail{
		To:      "bad@163.com\r\nBcc: evil@x.com",
		Subject: "hi",
		Body:    "body",
	}, time.Now()); err == nil {
		t.Fatalf("expected header injection recipient to fail")
	}
}
