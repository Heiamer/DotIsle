package ui

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"dotisle/settings/mailbox"

	"github.com/egoist/mygo/ui"
)

func reviewDraftWithAttachments(t *testing.T, a *App, entry *mailAccountState, names []string) *mailRead {
	t.Helper()
	ctx, cancel := context.WithCancel(context.Background())
	t.Cleanup(cancel)
	entry.ctx, entry.cancel = ctx, cancel
	entry.folders = append(entry.folders, mailbox.Folder{Name: "Drafts", Role: mailbox.RoleDrafts})
	entry.folder = "Drafts"
	preview, err := mailbox.SealPreview("服务器草稿正文")
	if err != nil {
		t.Fatal(err)
	}
	read := &mailRead{account: entry, message: mailbox.Message{UID: 501, Subject: "服务器草稿", To: "old@example.com"}, validity: entry.validity, preview: preview, loaded: true}
	for i, name := range names {
		read.attachments = append(read.attachments, mailbox.Attachment{Name: name, Part: []int{i + 2}})
	}
	entry.messages = []mailbox.Message{read.message}
	a.mail.read = read
	t.Cleanup(a.mail.closeCompose)
	return read
}

func TestPR383DraftAttachmentsRetainDistinctContents(t *testing.T) {
	for _, names := range [][]string{
		{"doc.txt", "doc.txt", "doc.txt"},
		{"doc.txt", "DOC.TXT", "doc-2.txt", "doc.txt"},
	} {
		t.Run(strings.Join(names, "_"), func(t *testing.T) {
			a, entry, _, settle := mailTester60(t, 1220, 760)
			read := reviewDraftWithAttachments(t, a, entry, names)
			originalFetch := mailSaveAttachmentFunc
			t.Cleanup(func() { mailSaveAttachmentFunc = originalFetch })
			mailSaveAttachmentFunc = func(_ context.Context, _ mailbox.Account, _ string, _, _ uint32, file mailbox.Attachment, w io.Writer) error {
				_, err := fmt.Fprintf(w, "附件内容 %d", file.Part[0])
				return err
			}
			a.editDraft(read)
			settle()
			if len(a.mail.composeFiles) != len(names) || a.mail.composeDraft.uid != read.message.UID {
				t.Fatalf("附件未能完整还原: files=%v draft=%+v toast=%q", a.mail.composeFiles, a.mail.composeDraft, a.toast)
			}
			seen := map[string]bool{}
			for i, path := range a.mail.composeFiles {
				key := strings.ToLower(filepath.Clean(path))
				if seen[key] {
					t.Errorf("附件复用了同一路径: %s", path)
				}
				seen[key] = true
				raw, err := os.ReadFile(path)
				if err != nil {
					t.Fatal(err)
				}
				if want := fmt.Sprintf("附件内容 %d", i+2); string(raw) != want {
					t.Errorf("第 %d 个附件被覆盖: got=%q want=%q", i+1, raw, want)
				}
			}
		})
	}
}

func TestPR383PendingDraftDoesNotReplaceNewWriting(t *testing.T) {
	a, entry, tt, settle := mailTester60(t, 1220, 760)
	read := reviewDraftWithAttachments(t, a, entry, []string{"doc.txt"})
	originalFetch := mailSaveAttachmentFunc
	t.Cleanup(func() { mailSaveAttachmentFunc = originalFetch })
	started, release := make(chan struct{}), make(chan struct{})
	var stagedDir string
	mailSaveAttachmentFunc = func(_ context.Context, _ mailbox.Account, _ string, _, _ uint32, _ mailbox.Attachment, w io.Writer) error {
		stagedDir = filepath.Dir(w.(*os.File).Name())
		close(started)
		<-release
		_, err := io.WriteString(w, "原附件")
		return err
	}
	a.editDraft(read)
	select {
	case <-started:
	case <-time.After(5 * time.Second):
		close(release)
		t.Fatal("附件拉取未启动")
	}
	tt.Frame()
	tt.Frame()
	mailClick(t, tt, "写邮件")
	if err := tt.Click("收件人"); err != nil {
		close(release)
		t.Fatal(err)
	}
	tt.Type("new@example.com")
	tt.Frame()
	if err := tt.Click("邮件正文"); err != nil {
		close(release)
		t.Fatal(err)
	}
	tt.Type("用户刚输入的新正文")
	tt.Frame()
	close(release)
	settle()
	if a.mail.composeTo != "new@example.com" || a.mail.composeBody != "用户刚输入的新正文" || a.mail.composeDraft.uid != 0 {
		t.Fatalf("旧草稿回调覆盖了新写信: to=%q body=%q draft=%+v", a.mail.composeTo, a.mail.composeBody, a.mail.composeDraft)
	}
	if _, err := os.Stat(stagedDir); !os.IsNotExist(err) {
		t.Fatalf("失效草稿暂存目录没有清理: %s (%v)", stagedDir, err)
	}
}

func TestPR383HideSendingDraftKeepsAttachmentsUntilCompletion(t *testing.T) {
	a, entry, tt, settle := mailTester60(t, 1220, 760)
	read := reviewDraftWithAttachments(t, a, entry, []string{"doc.txt"})
	originalFetch := mailSaveAttachmentFunc
	t.Cleanup(func() { mailSaveAttachmentFunc = originalFetch })
	mailSaveAttachmentFunc = func(_ context.Context, _ mailbox.Account, _ string, _, _ uint32, _ mailbox.Attachment, w io.Writer) error {
		_, err := io.WriteString(w, "发送附件")
		return err
	}
	a.editDraft(read)
	settle()
	if len(a.mail.composeFiles) != 1 {
		t.Fatal("附件未暂存")
	}
	path := a.mail.composeFiles[0]
	// 此用例仅模拟发送的附件读取和编辑器生命周期，不连接真实服务器。
	a.mail.composeDraft = mailDraftRef{}
	started, release := make(chan struct{}), make(chan struct{})
	var readErr error
	a.finishCompose(entry, func(context.Context) (string, error) {
		close(started)
		<-release
		_, readErr = os.ReadFile(path)
		return "邮件已发送", readErr
	})
	<-started
	tt.Frame()
	tt.Frame()
	mailClick(t, tt, "收起，稍后继续写")
	_, beforeErr := os.Stat(path)
	close(release)
	settle()
	if beforeErr != nil || readErr != nil {
		t.Fatalf("发送期间收起提前删除了附件: before=%v send=%v", beforeErr, readErr)
	}
	if _, err := os.Stat(filepath.Dir(path)); !os.IsNotExist(err) {
		t.Fatalf("发送完成后没有清理附件目录: %v", err)
	}
}

func TestPR383SearchPreservesCaretAcrossRebuilds(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	for _, which := range []string{"全局搜索", "设置搜索"} {
		t.Run(which, func(t *testing.T) {
			tt := ui.NewTester(a.viewDynamic(func() {
				tk := theme60(&a.Palette)
				if which == "全局搜索" {
					a.headerSearch60(&tk, 10, 10, 220, 32, a.topSearchQuery20 != "")
				} else {
					a.settingsSidebar20(&tk, 0, 0, 240, 520, 0)
				}
			}), 300, 540)
			tt.Frame()
			label := "搜索功能与设置"
			if which == "设置搜索" {
				label = "搜索设置"
			}
			if err := tt.Click(label); err != nil {
				t.Fatal(err)
			}
			tt.Type("ab")
			tt.Frame()
			tt.Key(0, ui.KeyLeft)
			a.requestRebuild()
			tt.Frame()
			tt.Type("X")
			tt.Frame()
			got := a.topSearchQuery20
			if which == "设置搜索" {
				got = a.settingsPanel.query
			}
			if got != "aXb" {
				t.Fatalf("重建后插入位置或焦点丢失: %q", got)
			}
		})
	}
}

func TestPR383SendFailureRetainsDraftAttachmentsForRetry(t *testing.T) {
	for _, failure := range []string{"error", "panic"} {
		t.Run(failure, func(t *testing.T) {
			a, entry, _, settle := mailTester60(t, 1220, 760)
			a.mail.openComposeNew()
			dir := t.TempDir()
			path := filepath.Join(dir, "doc.txt")
			if err := os.WriteFile(path, []byte("附件正文"), 0o600); err != nil {
				t.Fatal(err)
			}
			a.mail.composeTempDir, a.mail.composeFiles = dir, []string{path}
			a.mail.composeBody = "重试正文"
			a.finishCompose(entry, func(context.Context) (string, error) {
				if failure == "panic" {
					panic("模拟发送内部异常")
				}
				return "", errors.New("模拟发送失败")
			})
			settle()
			if a.mail.sending || a.mail.composeTempDir != dir || a.mail.composeBody != "重试正文" {
				t.Fatalf("失败后写信状态或附件目录未恢复: sending=%v dir=%q body=%q", a.mail.sending, a.mail.composeTempDir, a.mail.composeBody)
			}
			a.finishCompose(entry, func(context.Context) (string, error) {
				_, err := os.ReadFile(path)
				return "邮件已发送", err
			})
			settle()
			if a.mail.composing || a.mail.sending {
				t.Fatal("重试成功后没有关闭编辑器")
			}
			if _, err := os.Stat(dir); !os.IsNotExist(err) {
				t.Fatalf("重试成功后没有清理附件目录: %v", err)
			}
		})
	}
}

func TestPR383StaleSendDoesNotCloseNewCompose(t *testing.T) {
	a, entry, _, settle := mailTester60(t, 1220, 760)
	a.mail.openComposeNew()
	dir := t.TempDir()
	path := filepath.Join(dir, "doc.txt")
	if err := os.WriteFile(path, []byte("旧发送附件"), 0o600); err != nil {
		t.Fatal(err)
	}
	a.mail.composeTempDir, a.mail.composeFiles = dir, []string{path}
	started, release := make(chan struct{}), make(chan struct{})
	a.finishCompose(entry, func(context.Context) (string, error) {
		close(started)
		<-release
		_, err := os.ReadFile(path)
		return "旧邮件已发送", err
	})
	<-started
	a.mail.closeCompose()
	a.mail.openComposeNew()
	a.mail.composeBody = "新的用户正文"
	close(release)
	settle()
	if !a.mail.composing || a.mail.composeBody != "新的用户正文" {
		t.Fatalf("旧发送回调关闭了新写信: composing=%v body=%q", a.mail.composing, a.mail.composeBody)
	}
	if _, err := os.Stat(dir); !os.IsNotExist(err) {
		t.Fatalf("失效发送完成后没有清理附件目录: %v", err)
	}
}

func TestPR383DraftFetchPanicCleansTemporaryFiles(t *testing.T) {
	a, entry, _, settle := mailTester60(t, 1220, 760)
	read := reviewDraftWithAttachments(t, a, entry, []string{"doc.txt"})
	originalFetch := mailSaveAttachmentFunc
	t.Cleanup(func() { mailSaveAttachmentFunc = originalFetch })
	var dir string
	mailSaveAttachmentFunc = func(_ context.Context, _ mailbox.Account, _ string, _, _ uint32, _ mailbox.Attachment, w io.Writer) error {
		dir = filepath.Dir(w.(*os.File).Name())
		_, _ = io.WriteString(w, "部分私密附件正文")
		panic("模拟附件拉取内部异常")
	}
	a.editDraft(read)
	settle()
	if dir == "" || a.mail.sending || a.mail.composeDraft.uid != 0 {
		t.Fatalf("附件异常没有恢复状态: dir=%q sending=%v draft=%+v", dir, a.mail.sending, a.mail.composeDraft)
	}
	if _, err := os.Stat(dir); !os.IsNotExist(err) {
		t.Fatalf("附件异常残留了临时明文文件: %s (%v)", dir, err)
	}
}

func TestPR383MailboxRestartDoesNotLetOldSendUnlockNewSend(t *testing.T) {
	a, entry, _, settle := mailTester60(t, 1220, 760)
	callbacks := make(chan func(), 4)
	originalApply := a.onApplyAsync
	a.onApplyAsync = func(fn func()) { callbacks <- fn }
	a.mail.openComposeNew()
	oldStarted, oldRelease := make(chan struct{}), make(chan struct{})
	a.finishCompose(entry, func(context.Context) (string, error) {
		close(oldStarted)
		<-oldRelease
		return "旧邮件已发送", nil
	})
	<-oldStarted
	a.StopMail()
	newEntry := &mailAccountState{account: entry.account, ctx: entry.ctx, cancel: entry.cancel, loaded: true}
	a.mail.accounts = []*mailAccountState{newEntry}
	a.mail.activeID = newEntry.account.ID()
	a.mail.openComposeNew()
	a.mail.composeBody = "新任务正文"
	newStarted, newRelease := make(chan struct{}), make(chan struct{})
	a.finishCompose(newEntry, func(context.Context) (string, error) {
		close(newStarted)
		<-newRelease
		return "", errors.New("模拟新发送失败")
	})
	<-newStarted
	close(oldRelease)
	// 只应用旧任务回调，新任务仍然被阻塞。
	select {
	case fn := <-callbacks:
		fn()
	case <-time.After(5 * time.Second):
		a.onApplyAsync = originalApply
		close(newRelease)
		t.Fatal("旧任务回调没有到达")
	}
	if !a.mail.sending {
		t.Error("旧邮箱会话回调解锁了仍在发送的新任务")
	}
	a.onApplyAsync = originalApply
	close(newRelease)
	settle()
	if !a.mail.composing || a.mail.composeBody != "新任务正文" {
		t.Fatalf("旧邮箱会话回调关闭了新写信: composing=%v body=%q", a.mail.composing, a.mail.composeBody)
	}
}
