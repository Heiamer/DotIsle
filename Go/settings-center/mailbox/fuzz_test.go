package mailbox

import (
	"strings"
	"testing"
	"unicode/utf8"
)

func FuzzPreviewAndPlainHTML(f *testing.F) {
	f.Add([]byte("Subject: Test\r\nContent-Type: text/plain; charset=utf-8\r\n\r\nYour code is 123456."))
	f.Add([]byte("Content-Type: text/html; charset=utf-8\r\n\r\n<html><head><style>body{}</style></head><body><script>alert(1)</script><p>Hello <b>World</b></p></body></html>"))
	f.Add([]byte("Content-Type: multipart/alternative; boundary=abc\r\n\r\n--abc\r\nContent-Type: text/plain\r\n\r\nHi\r\n--abc--"))
	f.Add([]byte{0xff, 0xfe, 0x00, 0x01, 0x80})
	f.Add([]byte{})

	f.Fuzz(func(t *testing.T, raw []byte) {
		if len(raw) > 64*1024 {
			raw = raw[:64*1024]
		}
		got := preview(raw)
		if !utf8.ValidString(got) {
			t.Fatalf("preview produced invalid UTF-8: %q", got)
		}
		if len([]rune(got)) > 1601 {
			t.Fatalf("preview exceeded rune cap: %d", len([]rune(got)))
		}
		htmlText := plainHTML(raw)
		cleaned := clean(strings.ToValidUTF8(htmlText, ""), 1600)
		if !utf8.ValidString(cleaned) {
			t.Fatalf("clean produced invalid UTF-8")
		}
	})
}

func FuzzValidateAccount(f *testing.F) {
	f.Add("user@qq.com", "", "auth-secret")
	f.Add("user@example.com", "imap.example.com", "token")
	f.Add("bad-email", "127.0.0.1", "secret\r\n")
	f.Add("", "", "")

	f.Fuzz(func(t *testing.T, addr, server, secret string) {
		if len(addr) > 512 {
			addr = addr[:512]
		}
		if len(server) > 512 {
			server = server[:512]
		}
		if len(secret) > 2048 {
			secret = secret[:2048]
		}
		acc, err := Validate(Account{Address: addr, Server: server, Secret: secret})
		if err == nil {
			if strings.ContainsAny(acc.Secret, "\r\n\x00") {
				t.Fatalf("accepted secret with control chars")
			}
			if acc.Server == "" || strings.Contains(acc.Server, ":") {
				t.Fatalf("accepted invalid server %q", acc.Server)
			}
		}
	})
}

func TestPreviewAndPlainHTMLMaliciousCases(t *testing.T) {
	raw := []byte("Content-Type: text/html; charset=utf-8\r\n\r\n" +
		"<head><title>Hidden</title><style>a{color:red}</style></head>" +
		"<body><script>var x=1;</script><div>Visible\x00\u200bCode 998877</div></body>")
	got := preview(raw)
	if strings.Contains(got, "Hidden") || strings.Contains(got, "alert") || strings.Contains(got, "var x") {
		t.Fatalf("script/style/head leaked into preview: %q", got)
	}
	if !strings.Contains(got, "Visible") || !strings.Contains(got, "998877") {
		t.Fatalf("expected visible content in preview, got %q", got)
	}
	if strings.ContainsRune(got, '\x00') || strings.ContainsRune(got, '\u200b') {
		t.Fatalf("control/format chars leaked into preview: %q", got)
	}
}
