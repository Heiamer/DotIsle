package mailbox

import (
	"cmp"
	"context"
	"encoding/base64"
	"errors"
	"io"
	"mime"
	"mime/quotedprintable"
	"net/url"
	"slices"
	"strings"
	"time"

	imap "github.com/emersion/go-imap/v2"
	"github.com/emersion/go-imap/v2/imapclient"
	"github.com/emersion/go-message/charset"
)

// PageSize is how many messages one List call returns.
const PageSize = 50

const attachmentLimit = 100 << 20

var (
	errStale   = errors.New("请刷新邮件列表后重试")
	errChanged = errors.New("文件夹内容已变化，请刷新")
)

type FolderRole string

const (
	RoleInbox   FolderRole = "inbox"
	RoleSent    FolderRole = "sent"
	RoleDrafts  FolderRole = "drafts"
	RoleArchive FolderRole = "archive"
	RoleJunk    FolderRole = "junk"
	RoleTrash   FolderRole = "trash"
)

var folderOrder = []FolderRole{RoleInbox, RoleDrafts, RoleSent, RoleArchive, RoleJunk, RoleTrash, ""}

type Folder struct {
	Name   string
	Role   FolderRole
	Unread int
}

type Query struct {
	Folder  string
	Before  uint32 // only messages with a smaller UID; 0 starts at the newest
	Text    string
	Unread  bool
	Flagged bool
}

type Page struct {
	Validity uint32
	Messages []Message
	More     bool
}

type Attachment struct {
	Name     string
	Size     int64
	Part     []int
	Encoding string
}

type Letter struct {
	Text        string
	Attachments []Attachment
}

// folderNames covers servers that do not announce SPECIAL-USE, as 163 and QQ.
var folderNames = map[string]FolderRole{
	"sent": RoleSent, "sent messages": RoleSent, "sent items": RoleSent, "sent mail": RoleSent, "已发送": RoleSent, "已发送邮件": RoleSent,
	"drafts": RoleDrafts, "draft": RoleDrafts, "草稿箱": RoleDrafts, "草稿": RoleDrafts,
	"trash": RoleTrash, "deleted messages": RoleTrash, "deleted items": RoleTrash, "deleted": RoleTrash, "已删除": RoleTrash, "已删除邮件": RoleTrash,
	"junk": RoleJunk, "junk e-mail": RoleJunk, "junk email": RoleJunk, "spam": RoleJunk, "bulk mail": RoleJunk, "垃圾邮件": RoleJunk, "垃圾箱": RoleJunk,
	"archive": RoleArchive, "归档": RoleArchive,
}

func folderRole(data *imap.ListData) FolderRole {
	if strings.EqualFold(data.Mailbox, "INBOX") {
		return RoleInbox
	}
	for _, attr := range data.Attrs {
		switch attr {
		case imap.MailboxAttrSent:
			return RoleSent
		case imap.MailboxAttrDrafts:
			return RoleDrafts
		case imap.MailboxAttrTrash:
			return RoleTrash
		case imap.MailboxAttrJunk:
			return RoleJunk
		case imap.MailboxAttrArchive, imap.MailboxAttrAll:
			return RoleArchive
		}
	}
	name := data.Mailbox
	if data.Delim != 0 {
		if i := strings.LastIndex(name, string(data.Delim)); i >= 0 {
			name = name[i+len(string(data.Delim)):]
		}
	}
	return folderNames[strings.ToLower(name)]
}

// Folders lists the selectable folders, well-known ones first. Each role is
// given to one folder only.
func (s *Session) Folders() ([]Folder, error) {
	if s == nil || s.closed {
		return nil, errors.New("邮箱会话已关闭")
	}
	var options *imap.ListOptions
	if caps := s.client.Caps(); caps.Has(imap.CapSpecialUse) && caps.Has(imap.CapListExtended) {
		options = &imap.ListOptions{ReturnSpecialUse: true}
	}
	rows, err := s.client.List("", "*", options).Collect()
	if err != nil {
		return nil, errors.New("无法读取文件夹列表")
	}
	taken := map[FolderRole]bool{}
	var out []Folder
	counted := 0
	for _, row := range rows {
		if slices.ContainsFunc(row.Attrs, func(attr imap.MailboxAttr) bool {
			return attr == imap.MailboxAttrNoSelect || attr == imap.MailboxAttrNonExistent || attr == imap.MailboxAttrFlagged || attr == imap.MailboxAttrImportant
		}) {
			continue
		}
		role := folderRole(row)
		if taken[role] {
			role = ""
		}
		if role != "" {
			taken[role] = true
		}
		folder := Folder{Name: row.Mailbox, Role: role}
		// Each count is a round trip, so only folders that show one ask for it.
		if (role == RoleInbox || role == "") && counted < 12 {
			counted++
			if status, err := s.client.Status(row.Mailbox, &imap.StatusOptions{NumUnseen: true}).Wait(); err == nil && status.NumUnseen != nil {
				folder.Unread = int(*status.NumUnseen)
			}
		}
		out = append(out, folder)
	}
	slices.SortStableFunc(out, func(a, b Folder) int {
		return cmp.Compare(slices.Index(folderOrder, a.Role), slices.Index(folderOrder, b.Role))
	})
	return out, nil
}

func Folders(ctx context.Context, account Account) ([]Folder, error) {
	s, err := Open(ctx, account)
	if err != nil {
		return nil, err
	}
	defer s.Close()
	return s.Folders()
}

// List returns one page of a folder, newest first. Text is matched by the server.
func List(ctx context.Context, account Account, query Query) (Page, error) {
	s, err := Open(ctx, account)
	if err != nil {
		return Page{}, err
	}
	defer s.Close()
	return s.List(query)
}

func (s *Session) List(query Query) (Page, error) {
	s.selected = false
	data, err := s.client.Select(query.Folder, &imap.SelectOptions{ReadOnly: true}).Wait()
	if err != nil {
		return Page{}, errors.New("无法打开这个文件夹")
	}
	page := Page{Validity: data.UIDValidity}
	if data.NumMessages == 0 || query.Before == 1 {
		return page, nil
	}
	criteria := &imap.SearchCriteria{}
	if query.Before > 1 {
		var ids imap.UIDSet
		ids.AddRange(1, imap.UID(query.Before-1))
		criteria.UID = []imap.UIDSet{ids}
	}
	if query.Text != "" {
		criteria.Text = []string{query.Text}
	}
	if query.Unread {
		criteria.NotFlag = []imap.Flag{imap.FlagSeen}
	}
	if query.Flagged {
		criteria.Flag = []imap.Flag{imap.FlagFlagged}
	}
	found, err := s.client.UIDSearch(criteria, nil).Wait()
	if err != nil {
		return Page{}, errors.New("邮箱服务器没有完成查找，请稍后重试")
	}
	uids := found.AllUIDs()
	slices.Sort(uids)
	if len(uids) > PageSize {
		page.More = true
		uids = uids[len(uids)-PageSize:]
	}
	if len(uids) == 0 {
		return page, nil
	}
	rows, err := s.client.Fetch(imap.UIDSetNum(uids...), listFetchOptions).Collect()
	if err != nil {
		return Page{}, errors.New("无法读取邮件列表")
	}
	page.Messages = messagesFrom(rows)
	return page, nil
}

func selectFolder(c *imapclient.Client, folder string, validity uint32, readOnly bool) error {
	data, err := c.Select(folder, &imap.SelectOptions{ReadOnly: readOnly}).Wait()
	if err != nil || data.UIDValidity != validity {
		return errChanged
	}
	return nil
}

// withFolder opens a connection with folder selected and the UIDs still valid.
func withFolder(ctx context.Context, account Account, folder string, validity uint32, readOnly bool, run func(*imapclient.Client) error) error {
	if validity == 0 || folder == "" {
		return errStale
	}
	c, closeFn, err := connect(ctx, account)
	if err != nil {
		return err
	}
	defer closeFn()
	if err := selectFolder(c, folder, validity, readOnly); err != nil {
		return err
	}
	return run(c)
}

func uidSet(uids []uint32) imap.UIDSet {
	var set imap.UIDSet
	for _, uid := range uids {
		set.AddNum(imap.UID(uid))
	}
	return set
}

// Read returns the readable text of a message and what is attached to it. It
// does not mark the message as read.
func Read(ctx context.Context, account Account, folder string, validity, uid uint32) (Letter, error) {
	var letter Letter
	err := withFolder(ctx, account, folder, validity, true, func(c *imapclient.Client) error {
		text, err := fetchBody(c, uid, letterLimit, letterRunes)
		if err != nil {
			return err
		}
		letter.Text = text
		// A malformed structure must not hide the text already read.
		rows, err := c.Fetch(imap.UIDSetNum(imap.UID(uid)), &imap.FetchOptions{UID: true, BodyStructure: &imap.FetchItemBodyStructure{Extended: true}}).Collect()
		if err == nil && len(rows) == 1 && rows[0].BodyStructure != nil {
			letter.Attachments = attachmentsOf(rows[0].BodyStructure)
		}
		return nil
	})
	return letter, err
}

func attachmentsOf(structure imap.BodyStructure) []Attachment {
	var out []Attachment
	structure.Walk(func(path []int, part imap.BodyStructure) bool {
		single, ok := part.(*imap.BodyStructureSinglePart)
		if !ok {
			return true
		}
		name := attachmentName(single)
		disposition := single.Disposition()
		attached := disposition != nil && strings.EqualFold(disposition.Value, "attachment")
		if name == "" && !attached {
			return true
		}
		if name == "" {
			name = "未命名附件"
		}
		size := int64(single.Size)
		if strings.EqualFold(single.Encoding, "base64") {
			size = size / 4 * 3
		}
		out = append(out, Attachment{Name: name, Size: size, Part: slices.Clone(path), Encoding: strings.ToLower(single.Encoding)})
		return true
	})
	return out
}

func attachmentName(part *imap.BodyStructureSinglePart) string {
	name := part.Filename()
	if name == "" {
		encoded := part.Params["name*"]
		if part.Extended != nil && part.Extended.Disposition != nil && part.Extended.Disposition.Params["filename*"] != "" {
			encoded = part.Extended.Disposition.Params["filename*"]
		}
		if pieces := strings.SplitN(encoded, "'", 3); len(pieces) == 3 {
			name, _ = url.PathUnescape(pieces[2])
		}
	}
	if decoded, err := (&mime.WordDecoder{CharsetReader: charset.Reader}).DecodeHeader(name); err == nil {
		name = decoded
	}
	name = strings.Map(func(r rune) rune {
		if strings.ContainsRune(`<>:"/\|?*`, r) {
			return '_'
		}
		return r
	}, clean(strings.ToValidUTF8(name, "_"), 120))
	return strings.Trim(name, " .")
}

// SaveAttachment writes the decoded attachment to w.
func SaveAttachment(ctx context.Context, account Account, folder string, validity, uid uint32, file Attachment, w io.Writer) error {
	return withFolder(ctx, account, folder, validity, true, func(c *imapclient.Client) error {
		section := &imap.FetchItemBodySection{Peek: true, Part: file.Part}
		cmd := c.Fetch(imap.UIDSetNum(imap.UID(uid)), &imap.FetchOptions{UID: true, BodySection: []*imap.FetchItemBodySection{section}})
		defer cmd.Close()
		row := cmd.Next()
		if row == nil {
			return errors.New("邮件已删除或无法读取")
		}
		for item := row.Next(); item != nil; item = row.Next() {
			body, ok := item.(imapclient.FetchItemDataBodySection)
			if !ok || body.Literal == nil {
				continue
			}
			var src io.Reader = body.Literal
			switch file.Encoding {
			case "base64":
				src = base64.NewDecoder(base64.StdEncoding, src)
			case "quoted-printable":
				src = quotedprintable.NewReader(src)
			}
			n, err := io.Copy(w, io.LimitReader(src, attachmentLimit+1))
			if err != nil {
				return errors.New("附件下载中断，请重试")
			}
			if n > attachmentLimit {
				return errors.New("附件超过 100 MB，请在网页版下载")
			}
			return cmd.Close()
		}
		return errors.New("没有找到这个附件")
	})
}

func SetSeen(ctx context.Context, account Account, folder string, validity uint32, uids []uint32, seen bool) error {
	return storeFlag(ctx, account, folder, validity, uids, imap.FlagSeen, seen)
}

func SetFlagged(ctx context.Context, account Account, folder string, validity uint32, uids []uint32, flagged bool) error {
	return storeFlag(ctx, account, folder, validity, uids, imap.FlagFlagged, flagged)
}

func storeFlag(ctx context.Context, account Account, folder string, validity uint32, uids []uint32, flag imap.Flag, add bool) error {
	if len(uids) == 0 {
		return errStale
	}
	return withFolder(ctx, account, folder, validity, false, func(c *imapclient.Client) error {
		return storeFlags(c, uids, flag, add)
	})
}

func storeFlags(c *imapclient.Client, uids []uint32, flag imap.Flag, add bool) error {
	op := imap.StoreFlagsDel
	if add {
		op = imap.StoreFlagsAdd
	}
	if err := c.Store(uidSet(uids), &imap.StoreFlags{Op: op, Silent: true, Flags: []imap.Flag{flag}}, nil).Close(); err != nil {
		return errors.New("更新邮件状态失败")
	}
	return nil
}

func Move(ctx context.Context, account Account, folder string, validity uint32, uids []uint32, dest string) error {
	if len(uids) == 0 || dest == "" || dest == folder {
		return errStale
	}
	return withFolder(ctx, account, folder, validity, false, func(c *imapclient.Client) error {
		if _, err := c.Move(uidSet(uids), dest).Wait(); err != nil {
			return errors.New("移动邮件失败，请刷新后重试")
		}
		return nil
	})
}

// Purge deletes messages for good. Where the server can expunge by UID,
// messages another client marked as deleted are left alone.
func Purge(ctx context.Context, account Account, folder string, validity uint32, uids []uint32) error {
	if len(uids) == 0 {
		return errStale
	}
	return withFolder(ctx, account, folder, validity, false, func(c *imapclient.Client) error {
		if err := storeFlags(c, uids, imap.FlagDeleted, true); err != nil {
			return err
		}
		cmd := c.Expunge
		if c.Caps().Has(imap.CapUIDPlus) || c.Caps().Has(imap.CapIMAP4rev2) {
			cmd = func() *imapclient.ExpungeCommand { return c.UIDExpunge(uidSet(uids)) }
		}
		if err := cmd().Close(); err != nil {
			return errors.New("彻底删除邮件失败")
		}
		return nil
	})
}

// SaveSent keeps a copy of a sent message unless the provider already did.
func SaveSent(ctx context.Context, account Account, folder, messageID string, raw []byte) error {
	host, _, _, _ := SMTPServerFor(account)
	if folder == "" || host == "smtp.gmail.com" || host == "smtp.office365.com" {
		return nil
	}
	select { // Providers that file a copy themselves need a moment to do so.
	case <-ctx.Done():
		return ctx.Err()
	case <-time.After(sentCopyDelay):
	}
	c, closeFn, err := connect(ctx, account)
	if err != nil {
		return err
	}
	defer closeFn()
	if _, err := c.Select(folder, &imap.SelectOptions{ReadOnly: true}).Wait(); err != nil {
		return errors.New("无法打开已发送文件夹")
	}
	found, err := c.UIDSearch(&imap.SearchCriteria{Header: []imap.SearchCriteriaHeaderField{{Key: "Message-ID", Value: messageID}}}, nil).Wait()
	if err == nil && len(found.AllUIDs()) > 0 {
		return nil
	}
	return appendMessage(c, folder, raw, imap.FlagSeen)
}

var sentCopyDelay = 2 * time.Second

// SaveDraft stores an unfinished message in the drafts folder.
func SaveDraft(ctx context.Context, account Account, folder string, msg OutgoingMail) error {
	if folder == "" {
		return errors.New("这个邮箱没有草稿箱")
	}
	raw, err := buildMessage(account.Address, msg, time.Now(), true)
	if err != nil {
		return err
	}
	c, closeFn, err := connect(ctx, account)
	if err != nil {
		return err
	}
	defer closeFn()
	return appendMessage(c, folder, raw, imap.FlagDraft, imap.FlagSeen)
}

func appendMessage(c *imapclient.Client, folder string, raw []byte, flags ...imap.Flag) error {
	cmd := c.Append(folder, int64(len(raw)), &imap.AppendOptions{Flags: flags})
	_, writeErr := cmd.Write(raw)
	closeErr := cmd.Close()
	_, waitErr := cmd.Wait()
	if errors.Join(writeErr, closeErr, waitErr) != nil {
		return errors.New("邮件没有保存到邮箱服务器")
	}
	return nil
}
