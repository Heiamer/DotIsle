package ui

import (
	"context"
	"slices"
	"strings"
	"time"

	"dotisle/settings/mailbox"
)

// box is the folder the message list shows.
func (e *mailAccountState) box() string {
	if e.folder == "" {
		return "INBOX"
	}
	return e.folder
}

func (e *mailAccountState) role() mailbox.FolderRole {
	for _, folder := range e.folders {
		if folder.Name == e.box() {
			return folder.Role
		}
	}
	if strings.EqualFold(e.box(), "INBOX") {
		return mailbox.RoleInbox
	}
	return ""
}

func (e *mailAccountState) folderFor(role mailbox.FolderRole) string {
	for _, folder := range e.folders {
		if folder.Role == role {
			return folder.Name
		}
	}
	return ""
}

// showsRecent reports whether the list is the plain inbox, which polling updates.
func (e *mailAccountState) showsRecent() bool {
	return e.role() == mailbox.RoleInbox && e.text == "" && e.filter == 0
}

// mergeRecent puts freshly polled messages above the older pages already loaded.
func (e *mailAccountState) mergeRecent(inbox mailbox.Inbox) {
	if !e.showsRecent() {
		return
	}
	if inbox.Validity != e.validity || len(e.messages) == 0 || len(inbox.Messages) == 0 {
		e.messages, e.more = inbox.Messages, len(inbox.Messages) >= 30
	} else {
		oldest := inbox.Messages[len(inbox.Messages)-1].UID
		older := slices.DeleteFunc(slices.Clone(e.messages), func(msg mailbox.Message) bool { return msg.UID >= oldest })
		e.messages = append(slices.Clone(inbox.Messages), older...)
	}
	e.validity, e.loaded, e.listError = inbox.Validity, true, ""
}

func (e *mailAccountState) nudge() {
	select {
	case e.refresh <- struct{}{}:
	default:
	}
}

func (e *mailAccountState) addUnread(delta int) {
	for i := range e.folders {
		if e.folders[i].Name == e.box() {
			e.folders[i].Unread = max(0, e.folders[i].Unread+delta)
		}
	}
	if e.role() == mailbox.RoleInbox {
		e.unreadCount = max(0, e.unreadCount+delta)
	}
}

func (a *App) openMailFolder(entry *mailAccountState, folder string) {
	m := &a.mail
	m.closeRead()
	m.picked, m.filterTab, m.searchQuery = nil, 0, ""
	entry.folder, entry.text, entry.filter = folder, "", 0
	entry.messages, entry.more, entry.loaded = nil, false, false
	a.namedScroll("mail-list").ScrollTo(0, 0)
	a.loadMail(entry, false)
}

// setMailFilter asks the server, so matches beyond the loaded pages show too.
func (a *App) setMailFilter(entry *mailAccountState, tab int) {
	m := &a.mail
	m.filterTab, m.picked = tab, nil
	filter := tab
	if tab == 2 {
		filter = 0 // Codes are recognized here, not by the server.
	}
	a.namedScroll("mail-list").ScrollTo(0, 0)
	if filter != entry.filter {
		entry.filter = filter
		a.loadMail(entry, false)
	}
}

func (a *App) searchMail(entry *mailAccountState) {
	text := strings.TrimSpace(a.mail.searchQuery)
	if text == entry.text {
		return
	}
	entry.text, a.mail.picked = text, nil
	a.namedScroll("mail-list").ScrollTo(0, 0)
	a.loadMail(entry, false)
}

func (a *App) loadMail(entry *mailAccountState, older bool) {
	if entry.ctx == nil || older && (entry.loading || len(entry.messages) == 0) {
		return
	}
	query := mailbox.Query{Folder: entry.box(), Text: entry.text, Unread: entry.filter == 1, Flagged: entry.filter == 3}
	if older {
		query.Before = entry.messages[len(entry.messages)-1].UID
	}
	entry.request++
	request := entry.request
	entry.loading, entry.listError = true, ""
	ctx, cancel := context.WithTimeout(entry.ctx, 30*time.Second)
	done := func(page mailbox.Page, problem string) {
		if entry.request != request {
			return
		}
		entry.loading = false
		if problem != "" {
			entry.listError = problem
			return
		}
		if older && page.Validity == entry.validity {
			entry.messages = append(slices.Clone(entry.messages), page.Messages...)
		} else {
			entry.messages = page.Messages
		}
		entry.validity, entry.more, entry.loaded = page.Validity, page.More, true
	}
	a.startAsync(func() {
		defer cancel()
		page, err := mailbox.List(ctx, entry.account, query)
		a.applyAsync(func() {
			if err != nil {
				done(page, err.Error())
				return
			}
			done(page, "")
		})
	}, func(any) { done(mailbox.Page{}, "读取邮件列表时发生内部异常，请重试。") })
}

// changeMail applies a change here at once and undoes it if the server refuses.
func (a *App) changeMail(entry *mailAccountState, what string, apply, undo func(), remote func(ctx context.Context, folder string, validity uint32) error, after func()) {
	if entry == nil || entry.ctx == nil || entry.validity == 0 {
		return
	}
	folder, validity := entry.box(), entry.validity
	entry.edits.Add(1)
	apply()
	a.Refresh()
	ctx, cancel := context.WithTimeout(entry.ctx, 20*time.Second)
	fail := func(reason string) {
		entry.edits.Add(1)
		if entry.box() == folder && entry.validity == validity {
			undo()
		}
		a.pushToast(what + "失败：" + reason)
	}
	a.startAsync(func() {
		defer cancel()
		err := remote(ctx, folder, validity)
		a.applyAsync(func() {
			if err != nil {
				fail(err.Error())
				return
			}
			entry.edits.Add(1)
			if after != nil {
				after()
				entry.nudge()
			}
		})
	}, func(any) { fail("发生内部异常") })
}

// setFlag changes the listed messages and reports which ones differed before.
func (m *mailState) setFlag(entry *mailAccountState, uids []uint32, flag func(*mailbox.Message) *bool, value bool) []uint32 {
	var changed []uint32
	messages := slices.Clone(entry.messages)
	for i := range messages {
		if p := flag(&messages[i]); slices.Contains(uids, messages[i].UID) && *p != value {
			*p = value
			changed = append(changed, messages[i].UID)
		}
	}
	entry.messages = messages
	if m.read != nil && m.read.account == entry && slices.Contains(uids, m.read.message.UID) {
		*flag(&m.read.message) = value
	}
	return changed
}

func (a *App) markMail(entry *mailAccountState, uids []uint32, seen bool) {
	unread := func(msg *mailbox.Message) *bool { return &msg.Unread }
	step := 1
	if seen {
		step = -1
	}
	var changed []uint32
	a.changeMail(entry, "更新已读状态", func() {
		changed = a.mail.setFlag(entry, uids, unread, !seen)
		entry.addUnread(step * len(changed))
	}, func() {
		a.mail.setFlag(entry, changed, unread, seen)
		entry.addUnread(-step * len(changed))
	}, func(ctx context.Context, folder string, validity uint32) error {
		return mailbox.SetSeen(ctx, entry.account, folder, validity, uids, seen)
	}, nil)
}

func (a *App) starMail(entry *mailAccountState, uids []uint32, starred bool) {
	flagged := func(msg *mailbox.Message) *bool { return &msg.Flagged }
	var changed []uint32
	a.changeMail(entry, "更新星标", func() {
		changed = a.mail.setFlag(entry, uids, flagged, starred)
	}, func() {
		a.mail.setFlag(entry, changed, flagged, !starred)
	}, func(ctx context.Context, folder string, validity uint32) error {
		return mailbox.SetFlagged(ctx, entry.account, folder, validity, uids, starred)
	}, nil)
}

// dropMail removes messages from the list, and restores it if remote fails.
func (a *App) dropMail(entry *mailAccountState, uids []uint32, what, done string, remote func(ctx context.Context, folder string, validity uint32) error) {
	m := &a.mail
	before, unread := entry.messages, 0
	a.changeMail(entry, what, func() {
		for _, msg := range before {
			if msg.Unread && slices.Contains(uids, msg.UID) {
				unread++
			}
		}
		entry.messages = slices.DeleteFunc(slices.Clone(before), func(msg mailbox.Message) bool { return slices.Contains(uids, msg.UID) })
		entry.addUnread(-unread)
		m.picked, m.purge = nil, nil
		if m.read != nil && m.read.account == entry && slices.Contains(uids, m.read.message.UID) {
			m.closeRead()
		}
	}, func() {
		entry.messages = before
		entry.addUnread(unread)
	}, remote, func() { a.pushToast(done) })
}

func (a *App) moveMail(entry *mailAccountState, uids []uint32, dest string) {
	a.dropMail(entry, uids, "移动邮件", "已移到「"+entry.folderLabel(dest)+"」", func(ctx context.Context, folder string, validity uint32) error {
		return mailbox.Move(ctx, entry.account, folder, validity, uids, dest)
	})
}

// trashMail moves to the trash. Without one, or inside it, deleting is final
// and needs a second click.
func (a *App) trashMail(entry *mailAccountState, uids []uint32) {
	if len(uids) == 0 {
		return
	}
	trash := entry.folderFor(mailbox.RoleTrash)
	if trash != "" && trash != entry.box() {
		a.moveMail(entry, uids, trash)
		return
	}
	if !slices.Equal(a.mail.purge, uids) {
		a.mail.purge = slices.Clone(uids)
		a.pushToast("再次点击「彻底删除」后无法恢复")
		a.Refresh()
		return
	}
	a.dropMail(entry, uids, "删除邮件", "已彻底删除", func(ctx context.Context, folder string, validity uint32) error {
		return mailbox.Purge(ctx, entry.account, folder, validity, uids)
	})
}

var mailRoleNames = map[mailbox.FolderRole]string{
	mailbox.RoleInbox: "收件箱", mailbox.RoleDrafts: "草稿箱", mailbox.RoleSent: "已发送",
	mailbox.RoleArchive: "归档", mailbox.RoleJunk: "垃圾邮件", mailbox.RoleTrash: "已删除",
}

func (e *mailAccountState) folderLabel(name string) string {
	for _, folder := range e.folders {
		if folder.Name == name && folder.Role != "" {
			return mailRoleNames[folder.Role]
		}
	}
	if strings.EqualFold(name, "INBOX") {
		return "收件箱"
	}
	return name
}
