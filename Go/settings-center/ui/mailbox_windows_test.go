package ui

import (
	"context"
	"image/png"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/mailbox"
	"github.com/egoist/mygo/ui"
)

func TestMailAccountsSwitchAndRemoveIndependently(t *testing.T) {
	RegisterFonts()
	for _, theme := range []string{"Light", "Dark"} {
		t.Run(theme, func(t *testing.T) {
			a := cityTestApp(t)
			a.Data = t.TempDir()
			a.Prefs.Dark = theme == "Dark"
			a.settings()["SettingsTheme"] = theme
			a.mailOpen = true
			one := mailbox.Account{Address: "first-account@example.invalid", Server: "imap.example.invalid", Secret: "fixture-key-one"}
			two := mailbox.Account{Address: strings.Repeat("long-mailbox-", 4) + "@department.example.invalid", Server: "imap.example.invalid", Secret: "fixture-key-two"}
			fixture := func(account mailbox.Account, subject string) *mailAccountState {
				ctx, cancel := context.WithCancel(context.Background())
				t.Cleanup(cancel)
				return &mailAccountState{account: account, ctx: ctx, cancel: cancel, refresh: make(chan struct{}, 1), loaded: true,
					status: "已连接 · 只读收件箱", validity: 42, messages: []mailbox.Message{{UID: 7, Subject: subject}}}
			}
			first, second := fixture(one, "第一个邮箱的验证邮件"), fixture(two, "第二个邮箱的验证邮件")
			a.mail.accounts = []*mailAccountState{first, second}
			a.mail.selectAccount(one.ID())
			if err := mailbox.SaveAccounts(a.Data, []mailbox.Account{one, two}); err != nil {
				t.Fatal(err)
			}
			tt := ui.NewTester(a.View, 900, 640)
			tt.Frame()
			click := func(label string) {
				t.Helper()
				if err := tt.Click(label); err != nil {
					t.Fatal(err)
				}
				tt.Frame()
			}
			capture := func(name string) {
				t.Helper()
				out := os.Getenv("DOTISLE_DIALOG_CAPTURE")
				if out == "" {
					return
				}
				if err := os.MkdirAll(out, 0755); err != nil {
					t.Fatal(err)
				}
				f, err := os.Create(filepath.Join(out, "mail-"+name+"-"+strings.ToLower(theme)+".png"))
				if err != nil {
					t.Fatal(err)
				}
				defer f.Close()
				if err := png.Encode(f, tt.Image()); err != nil {
					t.Fatal(err)
				}
			}
			oldRead := &mailRead{account: first, message: first.messages[0], validity: 42}
			a.mail.read = oldRead
			if !a.mail.acceptsRead(oldRead) {
				t.Fatal("active account cannot read its mail")
			}
			a.Refresh()
			tt.Frame()
			click("返回收件箱")
			click("邮箱账户")
			capture("accounts")
			click("添加邮箱")
			capture("add-second")
			click("返回邮箱账户")
			click("切换至 " + two.Address)
			capture("switched")
			if _, ok := tt.Find("查看邮件 " + first.messages[0].Subject); ok {
				t.Fatal("previous inbox shown")
			}
			if _, ok := tt.Find("查看邮件 " + second.messages[0].Subject); !ok {
				t.Fatal("current inbox not shown")
			}
			newRead := &mailRead{account: second, message: second.messages[0], validity: 42}
			a.mail.read = newRead
			if a.mail.acceptsRead(oldRead) || !a.mail.acceptsRead(newRead) {
				t.Fatal("UID matches but response belongs to another account")
			}
			a.mail.closeRead()
			tt.Frame()
			click("刷新收件箱")
			if len(first.refresh) != 0 || len(second.refresh) != 1 {
				t.Fatal("refresh sent to the wrong account")
			}
			click("移除此邮箱")
			if second.ctx.Err() != nil {
				t.Fatal("account removed without confirmation")
			}
			click("确认删除本机邮箱凭据")
			if second.ctx.Err() == nil || first.ctx.Err() != nil || a.mail.active() != first {
				t.Fatal("wrong watcher cancelled")
			}
			got, err := mailbox.LoadAccounts(a.Data)
			if err != nil || len(got) != 1 || got[0] != one {
				t.Fatalf("wrong account remained on disk: %v", err)
			}
		})
	}
}
