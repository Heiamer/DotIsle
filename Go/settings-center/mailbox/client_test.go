package mailbox

import (
	"bytes"
	"context"
	"fmt"
	"net/mail"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	imap "github.com/emersion/go-imap/v2"
	"github.com/emersion/go-imap/v2/imapclient"
)

func clientFixture(t *testing.T, folders ...string) (*localIMAPFixture, context.Context, *imapclient.Client) {
	t.Helper()
	fx := newLocalIMAPFixture(t)
	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	t.Cleanup(cancel)
	c, closeFn, err := connect(ctx, fx.account)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(closeFn)
	for _, name := range folders {
		if err := c.Create(name, nil).Wait(); err != nil {
			t.Fatal(err)
		}
	}
	return fx, ctx, c
}

func TestFoldersAreRecognizedAndOrdered(t *testing.T) {
	fx, ctx, _ := clientFixture(t, "Deleted Messages", "工作", "草稿箱", "Sent Messages", "Junk")
	fx.append("one", "body")
	folders, err := Folders(ctx, fx.account)
	if err != nil {
		t.Fatal(err)
	}
	var got []string
	for _, folder := range folders {
		got = append(got, folder.Name+"="+string(folder.Role))
	}
	want := "INBOX=inbox 草稿箱=drafts Sent Messages=sent Junk=junk Deleted Messages=trash 工作="
	if strings.Join(got, " ") != want || folders[0].Unread != 1 {
		t.Fatalf("folders = %v, want %s", folders, want)
	}
}

func TestListPagesSearchesAndFilters(t *testing.T) {
	fx, ctx, _ := clientFixture(t)
	for i := 1; i <= PageSize+5; i++ {
		fx.append(fmt.Sprintf("mail %d", i), fmt.Sprintf("body number-%d.", i))
	}
	first, err := List(ctx, fx.account, Query{Folder: "INBOX"})
	if err != nil || len(first.Messages) != PageSize || !first.More || first.Messages[0].Subject != "mail 55" {
		t.Fatalf("first page: %d more=%v err=%v", len(first.Messages), first.More, err)
	}
	last := first.Messages[PageSize-1].UID
	second, err := List(ctx, fx.account, Query{Folder: "INBOX", Before: last})
	if err != nil || len(second.Messages) != 5 || second.More || second.Messages[4].Subject != "mail 1" {
		t.Fatalf("second page: %+v %v", second, err)
	}
	// The match is beyond the first page and in the body, so only the server can find it.
	found, err := List(ctx, fx.account, Query{Folder: "INBOX", Text: "number-3."})
	if err != nil || len(found.Messages) != 1 || found.Messages[0].Subject != "mail 3" {
		t.Fatalf("search: %+v %v", found, err)
	}
	uids := []uint32{first.Messages[0].UID, first.Messages[1].UID}
	if err := SetSeen(ctx, fx.account, "INBOX", first.Validity, uids, true); err != nil {
		t.Fatal(err)
	}
	if err := SetFlagged(ctx, fx.account, "INBOX", first.Validity, uids[:1], true); err != nil {
		t.Fatal(err)
	}
	unread, err := List(ctx, fx.account, Query{Folder: "INBOX", Unread: true})
	if err != nil || unread.Messages[0].Subject != "mail 53" {
		t.Fatalf("unread: %v", err)
	}
	starred, err := List(ctx, fx.account, Query{Folder: "INBOX", Flagged: true})
	if err != nil || len(starred.Messages) != 1 || starred.Messages[0].UID != uids[0] {
		t.Fatalf("starred: %+v %v", starred, err)
	}
}

func TestMoveAndPurge(t *testing.T) {
	fx, ctx, _ := clientFixture(t, "Trash")
	fx.append("keep", "body")
	fx.append("drop", "body")
	page, err := List(ctx, fx.account, Query{Folder: "INBOX"})
	if err != nil {
		t.Fatal(err)
	}
	drop := []uint32{page.Messages[0].UID}
	if err := Move(ctx, fx.account, "INBOX", page.Validity+1, drop, "Trash"); err == nil {
		t.Fatal("stale UIDs were moved")
	}
	if err := Move(ctx, fx.account, "INBOX", page.Validity, drop, "Trash"); err != nil {
		t.Fatal(err)
	}
	inbox, _ := List(ctx, fx.account, Query{Folder: "INBOX"})
	trash, _ := List(ctx, fx.account, Query{Folder: "Trash"})
	if len(inbox.Messages) != 1 || inbox.Messages[0].Subject != "keep" || len(trash.Messages) != 1 || trash.Messages[0].Subject != "drop" {
		t.Fatalf("after move: inbox=%+v trash=%+v", inbox.Messages, trash.Messages)
	}
	if err := Purge(ctx, fx.account, "Trash", trash.Validity, []uint32{trash.Messages[0].UID}); err != nil {
		t.Fatal(err)
	}
	if trash, _ = List(ctx, fx.account, Query{Folder: "Trash"}); len(trash.Messages) != 0 {
		t.Fatal("message survived the purge")
	}
}

func TestSentCopyKeepsAttachmentsAndIsNotDuplicated(t *testing.T) {
	defer func(d time.Duration) { sentCopyDelay = d }(sentCopyDelay)
	sentCopyDelay = 0
	fx, ctx, _ := clientFixture(t, "Sent", "Drafts")
	file := filepath.Join(t.TempDir(), "季度 报告.txt")
	content := []byte(strings.Repeat("attachment content\n", 400))
	if err := os.WriteFile(file, content, 0o600); err != nil {
		t.Fatal(err)
	}
	msg := OutgoingMail{To: "a@mail.test；b@mail.test", Cc: "c@mail.test", Bcc: "hidden@mail.test", Subject: "附件", Body: "请查收", Attachments: []string{file}}
	raw, err := BuildRFC5322Message(fx.account.Address, msg, time.Now())
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Contains(raw, []byte("hidden@mail.test")) {
		t.Fatal("Bcc leaked into the sent message")
	}
	parsed, err := mail.ReadMessage(bytes.NewReader(raw))
	if err != nil {
		t.Fatal(err)
	}
	id := strings.Trim(parsed.Header.Get("Message-ID"), "<>")
	for range 2 {
		if err := SaveSent(ctx, fx.account, "Sent", id, raw); err != nil {
			t.Fatal(err)
		}
	}
	page, err := List(ctx, fx.account, Query{Folder: "Sent"})
	if err != nil || len(page.Messages) != 1 {
		t.Fatalf("sent copies = %d, %v", len(page.Messages), err)
	}
	got := page.Messages[0]
	if got.Unread || got.To != "a@mail.test, b@mail.test" || got.Cc != "c@mail.test" {
		t.Fatalf("sent copy: %+v", got)
	}
	letter, err := Read(ctx, fx.account, "Sent", page.Validity, got.UID)
	if err != nil || letter.Text != "请查收" || len(letter.Attachments) != 1 || letter.Attachments[0].Name != "季度 报告.txt" {
		t.Fatalf("letter: %+v %v", letter, err)
	}
	var saved bytes.Buffer
	if err := SaveAttachment(ctx, fx.account, "Sent", page.Validity, got.UID, letter.Attachments[0], &saved); err != nil || !bytes.Equal(saved.Bytes(), content) {
		t.Fatalf("attachment: %d of %d bytes, %v", saved.Len(), len(content), err)
	}

	if err := SaveDraft(ctx, fx.account, "Drafts", OutgoingMail{Subject: "未写完"}); err != nil {
		t.Fatal(err)
	}
	if drafts, err := List(ctx, fx.account, Query{Folder: "Drafts"}); err != nil || len(drafts.Messages) != 1 || drafts.Messages[0].Subject != "未写完" {
		t.Fatalf("drafts: %+v %v", drafts, err)
	}
}

func TestOutgoingRejectsBadRecipientsAndHugeFiles(t *testing.T) {
	for _, to := range []string{"", "not-an-address", "a@b.test, broken", "a@b.test\r\nBcc: x@y.test"} {
		if _, err := BuildRFC5322Message("me@b.test", OutgoingMail{To: to, Body: "hi"}, time.Now()); err == nil {
			t.Errorf("accepted recipients %q", to)
		}
	}
	file := filepath.Join(t.TempDir(), "big.bin")
	f, err := os.Create(file)
	if err != nil {
		t.Fatal(err)
	}
	if err := f.Truncate(OutgoingLimit + 1); err != nil {
		t.Fatal(err)
	}
	f.Close()
	if _, err := BuildRFC5322Message("me@b.test", OutgoingMail{To: "a@b.test", Attachments: []string{file}}, time.Now()); err == nil {
		t.Fatal("accepted an oversized attachment")
	}
}

func TestAttachmentNamesCannotLeaveTheFolder(t *testing.T) {
	for _, name := range []string{`..\..\evil.exe`, "../../evil", "C:\\x"} {
		got := attachmentName(partNamed(name))
		if strings.ContainsAny(got, `\/:`) || strings.HasPrefix(got, ".") {
			t.Errorf("%q became %q", name, got)
		}
	}
}

func partNamed(name string) *imap.BodyStructureSinglePart {
	return &imap.BodyStructureSinglePart{Params: map[string]string{"name": name}}
}

func TestReadingShowsLongMessagesInFull(t *testing.T) {
	fx, ctx, _ := clientFixture(t)
	fx.append("long", strings.Repeat("a long paragraph of the message.\r\n", 1200)+"THE END")
	page, err := List(ctx, fx.account, Query{Folder: "INBOX"})
	if err != nil {
		t.Fatal(err)
	}
	letter, err := Read(ctx, fx.account, "INBOX", page.Validity, page.Messages[0].UID)
	if err != nil || !strings.HasSuffix(letter.Text, "THE END") {
		t.Fatalf("the end of the message is missing: %d characters, %v", len(letter.Text), err)
	}
}
