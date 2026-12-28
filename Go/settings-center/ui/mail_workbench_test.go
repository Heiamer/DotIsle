package ui

import (
	"testing"
	"time"

	"dotisle/settings/mailbox"
	"github.com/egoist/mygo/ui"
)

func TestMailWorkbenchFiltersAndInlinePreview(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true
	a.Page = PageMail60

	acc := &mailAccountState{
		account:  mailbox.Account{Address: "dev@qq.com", Server: "imap.qq.com", Secret: "tok"},
		status:   "已连接 · 只读收件箱",
		validity: 10,
		loaded:   true,
		messages: []mailbox.Message{
			{UID: 101, Subject: "您的登录验证码是 654321", From: "GitHub <noreply@github.com>", Date: time.Now(), Unread: true, Flagged: false},
			{UID: 102, Subject: "本周项目进度周报", From: "团队通知 <pm@company.com>", Date: time.Now().Add(-time.Hour), Unread: false, Flagged: true},
		},
		unreadCount: 1,
	}
	a.mail.accounts = []*mailAccountState{acc}
	a.mail.activeID = acc.account.ID()

	if a.mail.totalUnread() != 1 {
		t.Fatalf("expected totalUnread=1, got %d", a.mail.totalUnread())
	}

	// 验证 4 维筛选：全部 / 未读 / 验证码 / 星标
	a.mail.filterTab = 1
	if got := a.mail.filteredMessages(acc); len(got) != 1 || got[0].UID != 101 {
		t.Fatalf("unread filter mismatch: %+v", got)
	}
	a.mail.filterTab = 2
	if got := a.mail.filteredMessages(acc); len(got) != 1 || got[0].UID != 101 {
		t.Fatalf("code filter mismatch: %+v", got)
	}
	a.mail.filterTab = 3
	if got := a.mail.filteredMessages(acc); len(got) != 1 || got[0].UID != 102 {
		t.Fatalf("flagged filter mismatch: %+v", got)
	}
	a.mail.filterTab = 0

	// 渲染智能邮箱工作台并确认核心元素可见
	tt := ui.NewTester(a.viewDynamic(func() {
		a.mail20Page(16, 16, 940)
	}), 980, 720)
	tt.Frame()

	for _, want := range []string{"智能邮箱助手", "收件箱", "新邮件上岛", "验证码上岛", "网页版", "写邮件"} {
		if !tt.HasText(want) {
			t.Fatalf("missing expected text %q in mail workbench: %v", want, tt.Texts())
		}
	}

	// 模拟内联正文预览 + 自动提取正文验证码
	sealed, err := mailbox.SealPreview("您好，您的安全验证码为 654321，5 分钟内有效。")
	if err != nil {
		t.Fatalf("SealPreview failed: %v", err)
	}
	a.mail.inlineRead = true
	a.mail.read = &mailRead{
		account:       acc,
		message:       acc.messages[0],
		validity:      acc.validity,
		preview:       sealed,
		extractedCode: "654321",
	}
	a.Refresh()
	tt.Frame()

	for _, want := range []string{"回复", "已读", "星标", "删除", "654321"} {
		if !tt.HasText(want) {
			t.Fatalf("missing expected inline preview text %q: %v", want, tt.Texts())
		}
	}
}
