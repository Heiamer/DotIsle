package ui

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"dotisle/settings/mailbox"

	"github.com/egoist/mygo/ui"
)

// mailTester60 has one account whose connection is already closed, so every
// change is refused; settle waits for the refusal.
func mailTester60(t *testing.T, w, h float32) (a *App, entry *mailAccountState, tt *ui.Tester, settle func()) {
	t.Helper()
	RegisterFonts()
	a = newTestApp(t)
	a.Shell60, a.Connected, a.Page = true, true, PageMail60
	a.State["pendingPage"] = ""
	a.settings()["StartupSignatureEnabled"] = false
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	entry = &mailAccountState{
		account: mailbox.Account{Address: "dev@qq.com", Server: "imap.example.invalid", Secret: "x"},
		ctx:     ctx, cancel: cancel, refresh: make(chan struct{}, 1), status: "已连接", validity: 10, loaded: true, unreadCount: 1,
		folders: []mailbox.Folder{{Name: "INBOX", Role: mailbox.RoleInbox, Unread: 1}, {Name: "Sent", Role: mailbox.RoleSent}, {Name: "Trash", Role: mailbox.RoleTrash}, {Name: "项目"}},
		messages: []mailbox.Message{
			{UID: 103, Subject: "您的登录验证码是 654321", From: "GitHub <noreply@github.com>", FromAddr: "noreply@github.com", Date: time.Now(), Unread: true},
			{UID: 102, Subject: "评审会议", From: "产品 <pm@company.com>", FromAddr: "pm@company.com", To: "dev@qq.com, ann@company.com", Cc: "bob@company.com", Date: time.Now(), Flagged: true},
			{UID: 101, Subject: "周报", From: "团队 <team@company.com>", FromAddr: "team@company.com", To: "dev@qq.com", Date: time.Now()},
		},
	}
	a.mail.accounts = []*mailAccountState{entry}
	a.mail.activeID = entry.account.ID()
	results := make(chan func(), 16)
	a.onApplyAsync = func(fn func()) { results <- fn }
	tt = ui.NewTester(a.View, w, h)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, TextScale: 1})
	tt.Frame()
	tt.Frame()
	settle = func() {
		t.Helper()
		deadline := time.Now().Add(10 * time.Second)
		for a.asyncRequests.Load() > 0 || len(results) > 0 {
			select {
			case fn := <-results:
				fn()
			case <-time.After(5 * time.Millisecond):
			}
			if time.Now().After(deadline) {
				t.Fatal("mail request did not finish")
			}
		}
		tt.Frame()
		tt.Frame()
	}
	return a, entry, tt, settle
}

func mailClick(t *testing.T, tt *ui.Tester, label string) {
	t.Helper()
	if err := tt.Click(label); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	tt.Frame()
}

func mailUIDs(entry *mailAccountState) []uint32 {
	var out []uint32
	for _, msg := range entry.messages {
		out = append(out, msg.UID)
	}
	return out
}

func TestMailClientShowsFoldersListAndReader(t *testing.T) {
	a, _, tt, _ := mailTester60(t, 1220, 760)
	for _, want := range []string{"写邮件", "收件箱", "已发送", "已删除", "项目", "评审会议", "选择一封邮件阅读"} {
		if !tt.HasText(want) {
			t.Fatalf("missing %q: %v", want, tt.Texts())
		}
	}
	mailClick(t, tt, "查看邮件 评审会议")
	for _, want := range []string{"周报", "回复", "转发", "删除"} {
		if !tt.HasText(want) {
			t.Fatalf("reading hides %q: %v", want, tt.Texts())
		}
	}
	tt.Key(0, ui.KeyDown)
	tt.Frame()
	if a.mail.read == nil || a.mail.read.message.UID != 101 {
		t.Fatal("the down key did not open the next message")
	}
	mailClick(t, tt, "验证码")
	if got := a.mail.filteredMessages(a.mail.active()); a.mail.filterTab == 2 && (len(got) != 1 || got[0].UID != 103) {
		t.Fatalf("code filter: %v", got)
	}
}

func TestMailNarrowWindowSwitchesBetweenListAndReader(t *testing.T) {
	a, _, tt, _ := mailTester60(t, 760, 680)
	mailClick(t, tt, "查看邮件 评审会议")
	if tt.HasText("周报") {
		t.Fatal("list and reader are both squeezed into a narrow window")
	}
	mailClick(t, tt, "返回邮件列表")
	if a.mail.read != nil || !tt.HasText("周报") {
		t.Fatal("no way back to the list")
	}
}

func TestMailRefusedChangesAreUndone(t *testing.T) {
	a, entry, tt, settle := mailTester60(t, 1220, 760)
	mailClick(t, tt, "查看邮件 您的登录验证码是 654321")
	if entry.messages[0].Unread || entry.unreadCount != 0 || entry.folders[0].Unread != 0 {
		t.Fatal("opening a message did not mark it read")
	}
	settle()
	if !entry.messages[0].Unread || entry.unreadCount != 1 || entry.folders[0].Unread != 1 {
		t.Fatalf("read state was not restored: %+v count=%d", entry.messages[0], entry.unreadCount)
	}
	a.trashMail(entry, []uint32{103, 101})
	if got := mailUIDs(entry); !slices.Equal(got, []uint32{102}) {
		t.Fatalf("after delete: %v", got)
	}
	settle()
	if got := mailUIDs(entry); !slices.Equal(got, []uint32{103, 102, 101}) || entry.unreadCount != 1 {
		t.Fatalf("messages were lost although the server refused: %v", got)
	}
}

func TestMailPermanentDeleteNeedsASecondClick(t *testing.T) {
	a, entry, tt, settle := mailTester60(t, 1220, 760)
	entry.folder = "Trash"
	a.Refresh()
	tt.Frame()
	mailClick(t, tt, "查看邮件 周报")
	settle()
	mailClick(t, tt, "彻底删除")
	if len(entry.messages) != 3 || !slices.Equal(a.mail.purge, []uint32{101}) {
		t.Fatal("one click deleted a message for good")
	}
	// Choosing another message must not inherit the confirmation.
	mailClick(t, tt, "查看邮件 评审会议")
	settle()
	mailClick(t, tt, "彻底删除")
	if len(entry.messages) != 3 {
		t.Fatal("confirmation carried over to another message")
	}
	mailClick(t, tt, "彻底删除")
	if got := mailUIDs(entry); slices.Contains(got, 102) {
		t.Fatalf("second click did not delete: %v", got)
	}
	settle()
}

func TestMailReplyAllAndUnfinishedWritingIsKept(t *testing.T) {
	a, entry, tt, settle := mailTester60(t, 1220, 760)
	m := &a.mail
	mailClick(t, tt, "查看邮件 评审会议")
	settle()
	mailClick(t, tt, "回复全部")
	if m.composeTo != "pm@company.com" || m.composeCc != "ann@company.com, bob@company.com" || m.composeSubject != "Re: 评审会议" {
		t.Fatalf("reply all: to=%q cc=%q subject=%q", m.composeTo, m.composeCc, m.composeSubject)
	}
	if m.composeDirty() {
		t.Fatal("an untouched reply counts as writing")
	}
	m.composeBody = "写了一半"
	other := &mailAccountState{account: mailbox.Account{Address: "two@163.com"}, ctx: entry.ctx, status: "已连接", loaded: true}
	m.accounts = append(m.accounts, other)
	mailClick(t, tt, "收起，稍后继续写")
	m.selectAccount(other.account.ID())
	a.Refresh()
	tt.Frame()
	mailClick(t, tt, "写邮件")
	if !m.composing || m.composeBody != "写了一半" || m.account(m.composeFrom) != entry {
		t.Fatalf("writing was lost or changed sender: %q from %q", m.composeBody, m.composeFrom)
	}
	mailClick(t, tt, "丢弃邮件")
	if !m.composing {
		t.Fatal("one click discarded the writing")
	}
	mailClick(t, tt, "丢弃邮件")
	if m.composing || m.composeDirty() {
		t.Fatal("discard did not close the editor")
	}
}

func TestMailFailedSendKeepsTheWriting(t *testing.T) {
	a, _, tt, settle := mailTester60(t, 1220, 760)
	m := &a.mail
	mailClick(t, tt, "写邮件")
	m.composeTo, m.composeSubject, m.composeBody = "a@b.test；c@d.test", "你好", "正文"
	a.sendComposedMail()
	if !m.sending {
		t.Fatal("not sending")
	}
	settle()
	if m.sending || !m.composing || m.composeBody != "正文" {
		t.Fatal("a failed send lost the message")
	}
}

func TestMailPollingKeepsOlderPages(t *testing.T) {
	msg := func(uid uint32) mailbox.Message { return mailbox.Message{UID: uid} }
	entry := &mailAccountState{validity: 1, loaded: true, messages: []mailbox.Message{msg(9), msg(8), msg(7), msg(3), msg(2)}}
	entry.mergeRecent(mailbox.Inbox{Validity: 1, Messages: []mailbox.Message{msg(10), msg(9), msg(7)}})
	if got := mailUIDs(entry); !slices.Equal(got, []uint32{10, 9, 7, 3, 2}) {
		t.Fatalf("merged = %v", got)
	}
	entry.text = "搜索"
	entry.mergeRecent(mailbox.Inbox{Validity: 1, Messages: []mailbox.Message{msg(11)}})
	if len(entry.messages) != 5 {
		t.Fatal("polling replaced the search results")
	}
}

func TestMailLinksAreFoundWithoutPunctuation(t *testing.T) {
	got := mailLinks("打开 https://a.test/x?y=1，或 (http://b.test/z). 重复 https://a.test/x?y=1 javascript:alert(1) file:///c:/x")
	if strings.Join(got, " ") != "https://a.test/x?y=1 http://b.test/z" {
		t.Fatalf("links = %q", got)
	}
}

func TestMailFailedDownloadKeepsTheExistingFile(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "a.txt")
	if err := os.WriteFile(path, []byte("old"), 0o600); err != nil {
		t.Fatal(err)
	}
	write := func(text string, err error) error {
		return writeMailAttachment(context.Background(), path, func(_ context.Context, f *os.File) error {
			_, _ = f.WriteString(text)
			return err
		})
	}
	if write("partial", errors.New("connection lost")) == nil {
		t.Fatal("failure was not reported")
	}
	if raw, _ := os.ReadFile(path); string(raw) != "old" {
		t.Fatalf("existing file became %q", raw)
	}
	if err := write("new", nil); err != nil {
		t.Fatal(err)
	}
	raw, _ := os.ReadFile(path)
	if files, _ := os.ReadDir(dir); string(raw) != "new" || len(files) != 1 {
		t.Fatalf("saved %q, %d files", raw, len(files))
	}
}

// State updates rebuild the view many times a minute, also while writing.
func TestMailWritingSurvivesBackgroundRefresh(t *testing.T) {
	a, _, tt, _ := mailTester60(t, 1220, 760)
	mailClick(t, tt, "写邮件")
	for _, field := range []struct {
		label string
		value *string
	}{{"收件人", &a.mail.composeTo}, {"主题", &a.mail.composeSubject}, {"邮件正文", &a.mail.composeBody}} {
		mailFocus(t, tt, field.label)
		tt.Type("ab")
		tt.Key(0, ui.KeyLeft)
		a.Refresh()
		tt.Frame()
		tt.Frame()
		tt.Type("X")
		tt.Frame()
		if *field.value != "aXb" {
			t.Errorf("%s after a refresh = %q, want aXb", field.label, *field.value)
		}
	}
}

func mailFocus(t *testing.T, tt *ui.Tester, label string) {
	t.Helper()
	node, ok := tt.AccessByRole(ui.RoleTextField, label)
	if !ok {
		t.Fatalf("no text field %q", label)
	}
	tt.ClickAt(node.Bounds.Center())
	tt.Frame()
}

// Delete edits the text while a field has the focus, never the open message.
func TestMailDeleteKeyInSearchDoesNotDeleteMail(t *testing.T) {
	a, entry, tt, settle := mailTester60(t, 1220, 760)
	mailClick(t, tt, "查看邮件 周报")
	settle()
	mailFocus(t, tt, "搜索邮件")
	tt.Type("ab")
	tt.Key(0, ui.KeyDelete) // Nothing after the caret to delete.
	tt.Frame()
	if len(entry.messages) != 3 || a.mail.read == nil {
		t.Fatal("Delete in the search field deleted the open message")
	}
	mailClick(t, tt, "查看邮件 评审会议")
	settle()
	tt.Key(0, ui.KeyDelete)
	tt.Frame()
	if got := mailUIDs(entry); !slices.Equal(got, []uint32{103, 101}) {
		t.Fatalf("Delete in the list: %v", got)
	}
	settle()
}

func TestMailMoveMenuMovesTheOpenMessage(t *testing.T) {
	_, entry, tt, settle := mailTester60(t, 1220, 760)
	mailClick(t, tt, "查看邮件 周报")
	settle()
	mailClick(t, tt, "移动到")
	item, ok := tt.AccessByRole(ui.RoleMenuItem, "项目")
	if !ok {
		t.Fatal("the move menu does not list the folder")
	}
	tt.ClickAt(item.Bounds.Center())
	tt.Frame()
	if got := mailUIDs(entry); !slices.Equal(got, []uint32{103, 102}) {
		t.Fatalf("after moving: %v", got)
	}
	settle()
	if err := tt.RightClick("查看邮件 评审会议"); err != nil {
		t.Fatal(err)
	}
	if err := tt.ChooseMenuItem("移动到", "项目"); err != nil {
		t.Fatalf("%v, menu %q", err, tt.Menu())
	}
	if got := mailUIDs(entry); !slices.Equal(got, []uint32{103, 101}) {
		t.Fatalf("after moving from the context menu: %v", got)
	}
	settle()
}
