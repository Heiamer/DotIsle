package ui

import (
	"context"
	"fmt"
	"image/png"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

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

func TestMail60UnreadableRecoveryCardAndConfirmedReset(t *testing.T) {
	RegisterFonts()
	a := cityTestApp(t)
	a.Data = t.TempDir()
	a.Shell60, a.Page, a.cityPromptAsked = true, PageMail60, true
	credPath := filepath.Join(a.Data, "mail-account.dpapi")
	if err := os.WriteFile(credPath, []byte("corrupted-dpapi-blob"), 0600); err != nil {
		t.Fatal(err)
	}
	a.mail.unreadable = true

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()

	if !tt.HasText("本机邮箱凭据不可读取") {
		t.Fatal("expected unreadable credential recovery card on mail60Page")
	}
	if !tt.HasText("恢复凭据") {
		t.Fatal("expected recovery header button when credentials are unreadable")
	}
	if tt.HasText("快速连接邮箱账号") {
		t.Fatal("onboarding card should not render while credentials are unreadable")
	}
	if _, err := os.Stat(credPath); err != nil {
		t.Fatalf("credential file should be preserved before confirmation: %v", err)
	}

	if err := tt.Click("清除不可读凭据"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if !a.mail.confirming {
		t.Fatal("expected confirmation step before removing unreadable store")
	}
	if _, err := os.Stat(credPath); err != nil {
		t.Fatalf("credential file must remain until user confirms: %v", err)
	}

	if err := tt.Click("确认清除并重新登录"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.mail.unreadable {
		t.Fatal("expected unreadable flag to clear after confirmed removal")
	}
	if _, err := os.Stat(credPath); !os.IsNotExist(err) {
		t.Fatalf("expected credential file to be removed after confirmation, got err=%v", err)
	}
	if !a.mailOpen || !a.mail.adding {
		t.Fatalf("expected login dialog to open after confirmed reset (open=%v, adding=%v)", a.mailOpen, a.mail.adding)
	}
}

func TestMail60AccountHealthIndicatorsAndRefreshState(t *testing.T) {
	RegisterFonts()
	a := cityTestApp(t)
	a.Shell60, a.Page, a.cityPromptAsked = true, PageMail60, true

	makeAccount := func(addr string, state mailSyncState, status string) *mailAccountState {
		ctx, cancel := context.WithCancel(context.Background())
		t.Cleanup(cancel)
		return &mailAccountState{
			account:   mailbox.Account{Address: addr, Server: "imap.example.invalid", Secret: "fixture-secret"},
			ctx:       ctx,
			cancel:    cancel,
			refresh:   make(chan struct{}, 1),
			syncState: state,
			status:    status,
			lastSync:  time.Date(2026, 12, 18, 12, 30, 0, 0, time.Local),
			loaded:    true,
			validity:  9,
		}
	}

	healthy := makeAccount("healthy@example.invalid", mailHealthy, "已同步 · 12:30 · 只读收件箱")
	syncing := makeAccount("syncing@example.invalid", mailSyncing, "正在检查收件箱…")
	errored := makeAccount("error@example.invalid", mailError, "dial tcp: i/o timeout")
	a.mail.accounts = []*mailAccountState{healthy, syncing, errored}
	a.mail.selectAccount(healthy.account.ID())

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()

	for _, want := range []string{"正常", "同步中", "异常", "dial tcp: i/o timeout"} {
		if !tt.HasText(want) {
			t.Fatalf("expected %q to be rendered on mail60Page", want)
		}
	}

	if err := tt.Click("立即刷新"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if !healthy.refreshing || len(healthy.refresh) != 1 {
		t.Fatalf("expected manual refresh to set refreshing=true and signal channel (refreshing=%v, len=%d)", healthy.refreshing, len(healthy.refresh))
	}
	if !tt.HasText("刷新中…") || tt.HasText("立即刷新") {
		t.Fatal("expected mail60Page refresh button to show 刷新中… while in flight")
	}
	if info, ok := tt.Access("刷新中…"); !ok || !info.Disabled {
		t.Fatalf("expected 刷新中… button to be disabled while refreshing (ok=%v, disabled=%v)", ok, info.Disabled)
	}

	// Repeat trigger while in flight must be ignored.
	<-healthy.refresh
	a.triggerMailRefresh(healthy)
	if len(healthy.refresh) != 0 {
		t.Fatal("duplicate refresh trigger should be ignored while refreshing is true")
	}

	// Dialog refresh button should also be disabled while in flight and show completion once finished.
	a.mailOpen = true
	tt.Frame()
	if !tt.HasText("正在刷新收件箱…") {
		t.Fatal("expected in-flight refresh status in mailInbox header")
	}
	if info, ok := tt.Access("刷新收件箱"); !ok || !info.Disabled {
		t.Fatalf("expected mailInbox refresh button to be disabled while refreshing (ok=%v, disabled=%v)", ok, info.Disabled)
	}

	healthy.refreshing = false
	healthy.syncState = mailHealthy
	healthy.status = "已同步 · 12:31 · 只读收件箱"
	tt.Frame()
	if !tt.HasText("已同步 · 12:31 · 只读收件箱") {
		t.Fatal("expected completion status in mailInbox header")
	}
	if info, ok := tt.Access("刷新收件箱"); !ok || info.Disabled {
		t.Fatalf("expected mailInbox refresh button to re-enable after completion (ok=%v, disabled=%v)", ok, info.Disabled)
	}
}

func TestMailInboxPreviewScrollsLongMessage(t *testing.T) {
	RegisterFonts()
	a := cityTestApp(t)
	a.mailOpen = true
	ctx, cancel := context.WithCancel(context.Background())
	t.Cleanup(cancel)

	account := mailbox.Account{Address: "reader@example.invalid", Server: "imap.example.invalid", Secret: "fixture-secret"}
	msg := mailbox.Message{UID: 101, Subject: "长正文滚动测试邮件", From: "sender@example.invalid"}
	entry := &mailAccountState{
		account:   account,
		ctx:       ctx,
		cancel:    cancel,
		refresh:   make(chan struct{}, 1),
		syncState: mailHealthy,
		status:    "已同步 · 12:30 · 只读收件箱",
		validity:  77,
		loaded:    true,
		messages:  []mailbox.Message{msg},
	}
	a.mail.accounts = []*mailAccountState{entry}
	a.mail.selectAccount(account.ID())

	var body strings.Builder
	for i := 1; i <= 24; i++ {
		if i == 24 {
			fmt.Fprintf(&body, "第24行：完整正文结尾内容，验证长邮件可垂直滚动查看。\n")
		} else {
			fmt.Fprintf(&body, "第%02d行：这是一段用于测试邮件正文预览滚动容器的纯文本内容。\n", i)
		}
	}
	sealed, err := mailbox.SealPreview(body.String())
	if err != nil {
		t.Fatal(err)
	}
	a.mail.read = &mailRead{account: entry, message: msg, validity: entry.validity, preview: sealed}

	tt := ui.NewTester(a.View, 900, 640)
	tt.Frame()

	if a.mail.read.scroll.MaxY <= 0 {
		t.Fatalf("expected long email preview to overflow viewport (MaxY=%v)", a.mail.read.scroll.MaxY)
	}
	rect, ok := tt.Find("邮件正文预览")
	if !ok {
		t.Fatal("expected scrollable preview container 邮件正文预览")
	}
	tt.Scroll(rect.X+rect.W/2, rect.Y+rect.H/2, 0, 10000)
	tt.Frame()

	if a.mail.read.scroll.Y <= 0 {
		t.Fatalf("expected preview scroll offset to advance after vertical scroll (Y=%v, MaxY=%v)", a.mail.read.scroll.Y, a.mail.read.scroll.MaxY)
	}
	if !tt.HasText("第24行：完整正文结尾内容，验证长邮件可垂直滚动查看。") {
		t.Fatal("expected final line of long email preview to be rendered inside scroll container")
	}
}
