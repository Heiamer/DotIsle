package ui

import (
	"context"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"dotisle/settings/mailbox"
)

// mailSaveAttachmentFunc 默认指向 mailbox.SaveAttachment，便于单元测试注入附件拉取行为。
var mailSaveAttachmentFunc = func(ctx context.Context, account mailbox.Account, folder string, validity, uid uint32, file mailbox.Attachment, w io.Writer) error {
	return mailbox.SaveAttachment(ctx, account, folder, validity, uid, file, w)
}

// mailDraftRef is the server draft being edited, removed once it is replaced.
type mailDraftRef struct {
	folder        string
	validity, uid uint32
}

func (m *mailState) cleanupComposeTempDir() {
	if m.composeTempDir != "" {
		_ = os.RemoveAll(m.composeTempDir)
		m.composeTempDir = ""
	}
}

func (m *mailState) resetCompose() {
	m.composeSendSeq++
	m.cleanupComposeTempDir()
	m.composeTo, m.composeCc, m.composeBcc, m.composeSubject, m.composeBody = "", "", "", "", ""
	m.composeInReplyTo, m.composeStart, m.composeFiles = "", "", nil
	m.composeMore, m.discarding, m.composeDraft = false, false, mailDraftRef{}
	m.composeFrom = m.activeID
}

func (m *mailState) composeText() string {
	return strings.Join(append([]string{m.composeTo, m.composeCc, m.composeBcc, m.composeSubject, m.composeBody}, m.composeFiles...), "\x00")
}

// composeDirty reports whether there is unsent writing to lose.
func (m *mailState) composeDirty() bool {
	return m.composeFrom != "" && m.composeText() != m.composeStart
}

// startCompose opens the editor; what fill puts in does not count as writing.
func (m *mailState) startCompose(fill func()) {
	m.resetCompose()
	fill()
	m.composeMore = m.composeCc != "" || m.composeBcc != ""
	m.composing, m.sending = true, false
	m.composeStart = m.composeText()
}

func (m *mailState) openComposeNew() {
	if m.composeDirty() {
		m.composing = true
		return
	}
	m.startCompose(func() {})
}

func (m *mailState) openComposeReply(msg mailbox.Message) { m.reply(msg, false) }

func (m *mailState) reply(msg mailbox.Message, all bool) {
	self := m.activeID
	m.startCompose(func() {
		to := []string{mailSenderAddress(msg)}
		if entry := m.active(); entry != nil && entry.role() == mailbox.RoleSent {
			to, _ = mailbox.ParseAddresses(msg.To)
		}
		m.composeTo = strings.Join(to, ", ")
		if all {
			others, _ := mailbox.ParseAddresses(msg.To + "," + msg.Cc)
			m.composeCc = strings.Join(slices.DeleteFunc(others, func(addr string) bool {
				return strings.EqualFold(addr, self) || slices.ContainsFunc(to, func(x string) bool { return strings.EqualFold(x, addr) })
			}), ", ")
		}
		m.composeSubject = mailPrefixed("Re: ", mailSubject(msg))
		m.composeInReplyTo = msg.MessageID
		if text := m.readText(msg.UID); text != "" {
			m.composeBody = "\n\n" + msg.Date.Local().Format("2006-01-02 15:04") + "，" + mailFromShort(msg.From) + " 写道：\n> " + strings.ReplaceAll(text, "\n", "\n> ")
		}
	})
}

func (m *mailState) forward(msg mailbox.Message) {
	m.startCompose(func() {
		m.composeSubject = mailPrefixed("Fwd: ", mailSubject(msg))
		m.composeBody = "\n\n---------- 转发的邮件 ----------\n发件人：" + msg.From + "\n日期：" + msg.Date.Local().Format("2006-01-02 15:04") +
			"\n主题：" + mailSubject(msg) + "\n收件人：" + msg.To + "\n\n" + m.readText(msg.UID)
	})
}

func (m *mailState) editDraft(read *mailRead) bool {
	if !read.canEditDraft() {
		return false
	}
	msg := read.message
	m.startCompose(func() {
		m.composeTo, m.composeCc, m.composeBcc = msg.To, msg.Cc, msg.Bcc
		m.composeSubject, m.composeBody = msg.Subject, m.readText(msg.UID)
		if len(read.attachments) == 0 && read.account != nil {
			m.composeDraft = mailDraftRef{read.account.box(), read.validity, msg.UID}
		}
	})
	return true
}

func (a *App) editDraft(read *mailRead) {
	m := &a.mail
	if !read.canEditDraft() || m.sending {
		return
	}
	if len(read.attachments) == 0 {
		m.editDraft(read)
		a.Refresh()
		return
	}
	entry := read.account
	if entry == nil || entry.ctx == nil {
		m.editDraft(read)
		a.pushToast("草稿包含附件且当前账户离线，已保留服务器原草稿，请重新添加附件或到网页版编辑。")
		a.Refresh()
		return
	}
	folder := entry.box()
	attachments := slices.Clone(read.attachments)
	m.composeSendSeq++
	seq := m.composeSendSeq
	m.sending = true
	a.pushToast("正在加载草稿附件…")
	a.Refresh()
	ctx, cancel := context.WithTimeout(entry.ctx, 2*time.Minute)
	a.startAsync(func() {
		defer cancel()
		dir, err := os.MkdirTemp("", "dotisle-draft-*")
		queued := false
		defer func() {
			if !queued && dir != "" {
				_ = os.RemoveAll(dir)
			}
		}()
		var staged []string
		if err == nil {
			usedNames := map[string]bool{}
			for i, file := range attachments {
				name := strings.TrimSpace(filepath.Base(file.Name))
				if name == "" || name == "." || name == ".." {
					name = fmt.Sprintf("attachment-%d", i+1)
				}
				ext := filepath.Ext(name)
				stem := strings.TrimSuffix(name, ext)
				for suffix := 2; usedNames[strings.ToLower(name)]; suffix++ {
					name = fmt.Sprintf("%s-%d%s", stem, suffix, ext)
				}
				usedNames[strings.ToLower(name)] = true
				dst := filepath.Join(dir, name)
				if fetchErr := writeMailAttachment(ctx, dst, func(fctx context.Context, f *os.File) error {
					return mailSaveAttachmentFunc(fctx, entry.account, folder, read.validity, read.message.UID, file, f)
				}); fetchErr != nil {
					err = fetchErr
					break
				}
				staged = append(staged, dst)
			}
		}
		if err != nil && dir != "" {
			_ = os.RemoveAll(dir)
			dir = ""
			staged = nil
		}
		a.applyAsync(func() {
			if m.composeSendSeq != seq {
				if dir != "" {
					_ = os.RemoveAll(dir)
				}
				return
			}
			m.sending = false
			if m.account(entry.account.ID()) != entry || m.read != read {
				if dir != "" {
					_ = os.RemoveAll(dir)
				}
				a.Refresh()
				return
			}
			if !m.editDraft(read) {
				if dir != "" {
					_ = os.RemoveAll(dir)
				}
				a.Refresh()
				return
			}
			if err != nil {
				// 附件未能完整暂存，严禁绑定 composeDraft，防止 finishCompose 误 Purge 服务器原草稿
				m.composeDraft = mailDraftRef{}
				a.pushToast("部分草稿附件未能加载，已保留服务器原草稿，请重新添加附件或到网页版编辑。")
				a.Refresh()
				return
			}
			m.composeTempDir = dir
			m.composeFiles = staged
			m.composeDraft = mailDraftRef{folder, read.validity, read.message.UID}
			m.composeStart = m.composeText()
			a.Refresh()
		})
		queued = true
	}, func(any) {
		if m.composeSendSeq != seq {
			return
		}
		m.sending = false
		a.pushToast("加载草稿附件时发生内部异常，原草稿已保留。")
		a.Refresh()
	})
}

func (m *mailState) readText(uid uint32) string {
	var text string
	if m.read != nil && m.read.message.UID == uid && m.read.preview != nil {
		m.read.preview.Read(func(raw []byte) { text = string(raw) })
	}
	return text
}

func mailPrefixed(prefix, subject string) string {
	if strings.HasPrefix(strings.ToLower(subject), strings.ToLower(strings.TrimSpace(prefix))) {
		return subject
	}
	return prefix + subject
}

func mailSenderAddress(msg mailbox.Message) string {
	if addr := strings.TrimSpace(msg.FromAddr); addr != "" {
		return addr
	}
	if _, after, ok := strings.Cut(msg.From, "<"); ok {
		return strings.TrimSpace(strings.TrimSuffix(after, ">"))
	}
	return strings.TrimSpace(msg.From)
}

func (m *mailState) closeCompose() {
	m.composing, m.sending = false, false
	m.resetCompose()
	m.composeFrom = ""
}

func (m *mailState) outgoing() mailbox.OutgoingMail {
	return mailbox.OutgoingMail{To: m.composeTo, Cc: m.composeCc, Bcc: m.composeBcc, Subject: strings.TrimSpace(m.composeSubject),
		Body: m.composeBody, InReplyTo: m.composeInReplyTo, Attachments: slices.Clone(m.composeFiles)}
}

// finishCompose runs a send or save, keeping the writing if it fails.
func (a *App) finishCompose(entry *mailAccountState, run func(context.Context) (string, error)) {
	m := &a.mail
	draft := m.composeDraft
	// 发送任务接管目录，避免收起、重置或移除账户时删除尚在读取的附件。
	tempDir := m.composeTempDir
	m.composeTempDir = ""
	m.composeSendSeq++
	seq := m.composeSendSeq
	m.sending, m.discarding = true, false
	complete := func() bool {
		if m.composeSendSeq != seq {
			if tempDir != "" {
				_ = os.RemoveAll(tempDir)
			}
			return false
		}
		m.sending = false
		if m.account(entry.account.ID()) != entry {
			if tempDir != "" {
				_ = os.RemoveAll(tempDir)
			}
			if m.composeFrom == entry.account.ID() {
				m.closeCompose()
			}
			return false
		}
		return true
	}
	a.Refresh()
	ctx, cancel := context.WithTimeout(entry.ctx, 90*time.Second)
	a.startAsync(func() {
		defer cancel()
		done, err := run(ctx)
		if err == nil && draft.uid != 0 {
			_ = mailbox.Purge(ctx, entry.account, draft.folder, draft.validity, []uint32{draft.uid})
		}
		a.applyAsync(func() {
			if !complete() {
				return
			}
			if err != nil {
				m.composeTempDir = tempDir
				a.pushToast(err.Error())
				return
			}
			if tempDir != "" {
				_ = os.RemoveAll(tempDir)
			}
			m.closeCompose()
			a.pushToast(done)
			if role := entry.role(); role == mailbox.RoleSent || role == mailbox.RoleDrafts {
				m.closeRead()
				a.loadMail(entry, false)
			}
		})
	}, func(any) {
		if !complete() {
			return
		}
		m.composeTempDir = tempDir
		a.pushToast("处理邮件时发生内部异常，内容仍在，请重试。")
	})
}

func (a *App) sendComposedMail() {
	m := &a.mail
	if m.sending {
		return
	}
	entry := m.account(m.composeFrom)
	if entry == nil || entry.ctx == nil {
		a.pushToast("发件账户已不存在，请重新选择账户后再试。")
		return
	}
	out := m.outgoing()
	if to, err := mailbox.ParseAddresses(out.To + "," + out.Cc + "," + out.Bcc); err != nil || len(to) == 0 {
		reason := "请填写收件人邮箱地址"
		if err != nil {
			reason = err.Error()
		}
		a.pushToast(reason)
		return
	}
	if strings.TrimSpace(out.Body) == "" && len(out.Attachments) == 0 {
		a.pushToast("请填写邮件正文内容")
		return
	}
	folder := entry.folderFor(mailbox.RoleSent)
	a.finishCompose(entry, func(ctx context.Context) (string, error) {
		sent, err := mailbox.SendMail(ctx, entry.account, out)
		if err != nil {
			return "", err
		}
		if err := mailbox.SaveSent(ctx, entry.account, folder, sent.MessageID, sent.Raw); err != nil {
			return "邮件已发送，但没能保存到「已发送」", nil
		}
		return "邮件已发送", nil
	})
}

func (a *App) saveMailDraft() {
	m := &a.mail
	if m.sending {
		return
	}
	entry := m.account(m.composeFrom)
	if entry == nil || entry.ctx == nil {
		a.pushToast("发件账户已不存在，请重新选择账户后再试。")
		return
	}
	out, folder := m.outgoing(), entry.folderFor(mailbox.RoleDrafts)
	a.finishCompose(entry, func(ctx context.Context) (string, error) {
		return "已保存到草稿箱", mailbox.SaveDraft(ctx, entry.account, folder, out)
	})
}

func (a *App) mailWindow() uintptr {
	if a.Win == nil {
		return 0
	}
	return a.Win.NativeHandle()
}

func (a *App) attachMailFile() {
	owner := a.mailWindow()
	a.startAsync(func() {
		path := openFileDialog(owner, "选择附件", "所有文件\x00*.*\x00\x00", "")
		if path == "" {
			return
		}
		a.applyAsync(func() {
			if m := &a.mail; m.composing && !slices.Contains(m.composeFiles, path) {
				m.composeFiles = append(m.composeFiles, path)
			}
		})
	})
}

func (a *App) saveMailAttachment(read *mailRead, file mailbox.Attachment) {
	owner, folder := a.mailWindow(), read.account.box()
	a.startAsync(func() {
		path := saveFileDialog(owner, "保存附件", "所有文件\x00*.*\x00\x00", file.Name, "", "")
		if path == "" {
			return
		}
		a.applyAsync(func() { a.pushToast("正在下载「" + file.Name + "」…") })
		ctx, cancel := context.WithTimeout(read.account.ctx, 5*time.Minute)
		defer cancel()
		err := writeMailAttachment(ctx, path, func(ctx context.Context, f *os.File) error {
			return mailbox.SaveAttachment(ctx, read.account.account, folder, read.validity, read.message.UID, file, f)
		})
		a.applyAsync(func() {
			if err != nil {
				a.pushToast("附件没有保存：" + err.Error())
				return
			}
			a.pushToast("已保存到 " + path)
		})
	})
}

// writeMailAttachment only replaces path once the whole file has arrived.
func writeMailAttachment(ctx context.Context, path string, fetch func(context.Context, *os.File) error) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".dotisle-*.part")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	defer f.Close()
	err = fetch(ctx, f)
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}
