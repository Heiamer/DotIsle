package mailbox

import (
	"encoding/json"
	"os"
	"reflect"
	"strings"
	"testing"
)

func TestHTMLPreviewIsPlainAndNeverIncludesTrackingOrScripts(t *testing.T) {
	raw := []byte("Subject: Test\r\nContent-Type: text/html; charset=UTF-8\r\n\r\n<head><title>Hidden</title></head><p>验证码：<b>004812</b></p><img src='https://example.invalid/pixel'><script>bad()</script>")
	got := preview(raw)
	if !strings.Contains(got, "004812") || strings.Contains(got, "Hidden") || strings.Contains(got, "pixel") || strings.Contains(got, "bad()") {
		t.Fatalf("unexpected preview: %q", got)
	}
}

func TestConnectionValidation(t *testing.T) {
	got, err := Validate(Account{Address: "test@qq.com", Secret: "fixture-app-password"})
	if err != nil || got.Server != "imap.qq.com" {
		t.Fatalf("validate failed: %+v %v", got.Server, err)
	}
	for _, server := range []string{"https://example.com", "example.com:993", "127.0.0.1", "example.com\r\n", "example.com/path"} {
		if strings.TrimSpace(server) == "example.com" {
			continue
		}
		if _, err := Validate(Account{Address: "test@qq.com", Server: server, Secret: "test"}); err == nil {
			t.Errorf("accepted invalid server %q", server)
		}
	}
}

func TestCredentialStorageUpgradesLegacyAndRemovesOnlySelectedAccount(t *testing.T) {
	dir := t.TempDir()
	a := Account{Address: "one@qq.com", Server: "imap.qq.com", Secret: "first-fixture-app-password"}
	b := Account{Address: "two@163.com", Server: "imap.163.com", Secret: "second-fixture-app-password"}
	legacy, err := json.Marshal(a)
	if err != nil {
		t.Fatal(err)
	}
	if err := saveProtected(dir, legacy); err != nil {
		t.Fatal(err)
	}
	check := func(want []Account) {
		t.Helper()
		got, err := LoadAccounts(dir)
		if err != nil || !reflect.DeepEqual(got, want) {
			t.Fatalf("account round trip incorrect: %v", err)
		}
		raw, err := os.ReadFile(path(dir))
		if err != nil {
			t.Fatal(err)
		}
		for _, value := range []string{a.Secret, b.Secret, a.Address, b.Address} {
			if strings.Contains(string(raw), value) {
				t.Fatal("plaintext credentials on disk")
			}
		}
	}
	check([]Account{a})
	if err := SaveAccounts(dir, []Account{a, b}); err != nil {
		t.Fatal(err)
	}
	check([]Account{a, b})
	duplicate := a
	duplicate.Address = "ONE@QQ.COM"
	if err := SaveAccounts(dir, []Account{a, b, duplicate}); err == nil {
		t.Fatal("duplicate account was accepted")
	}
	check([]Account{a, b})
	if err := SaveAccounts(dir, []Account{b}); err != nil {
		t.Fatal(err)
	}
	check([]Account{b})
	if err := SaveAccounts(dir, nil); err != nil {
		t.Fatal(err)
	}
	if _, err := LoadAccounts(dir); !os.IsNotExist(err) {
		t.Fatalf("credential file remains: %v", err)
	}
}

func TestInboxCursorsDoNotShareUIDsOrReplayOldMail(t *testing.T) {
	var a, b InboxCursor
	inbox := func(validity uint32, ids ...uint32) Inbox {
		out := Inbox{Validity: validity}
		for _, id := range ids {
			out.Messages = append(out.Messages, Message{UID: id})
		}
		return out
	}
	if len(a.Observe(inbox(23, 10))) != 0 || len(b.Observe(inbox(23, 10))) != 0 {
		t.Fatal("startup replay")
	}
	for _, cursor := range []*InboxCursor{&a, &b} {
		if fresh := cursor.Observe(inbox(23, 11, 10)); len(fresh) != 1 || fresh[0].UID != 11 {
			t.Fatal("same UID in independent account was ignored")
		}
	}
	if len(a.Observe(inbox(24, 300))) != 0 {
		t.Fatal("UIDVALIDITY change replayed old mail")
	}
	if len(a.Observe(inbox(24))) != 0 || len(a.Observe(inbox(24, 300))) != 0 {
		t.Fatal("temporary empty inbox replayed old mail")
	}
	if fresh := b.Observe(inbox(23, 12, 11)); len(fresh) != 1 || fresh[0].UID != 12 {
		t.Fatal("another account reset the baseline")
	}
}
