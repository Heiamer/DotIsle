package ui

import (
	"fmt"
	"slices"
	"strconv"
	"time"

	"dotisle/settings/mailbox"
	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	mailNavW60     float32 = 188
	mailRowH60     float32 = 64
	mailToolbarH60 float32 = 52
)

var mailRoleIcons = map[mailbox.FolderRole]string{
	mailbox.RoleInbox: "inbox", mailbox.RoleDrafts: "file_pen", mailbox.RoleSent: "send",
	mailbox.RoleArchive: "archive", mailbox.RoleJunk: "shield_alert", mailbox.RoleTrash: "delete", "": "folder",
}

// mailClient60 fills the window: folders, the message list and the reader. A
// narrow window shows the list or the reader, whichever is in use.
func (a *App) mailClient60(t *tokens60, w, h float32) {
	m := &a.mail
	entry := m.active()
	if entry == nil {
		entry = m.accounts[0]
		m.activeID = entry.account.ID()
	}
	a.mailShortcuts60(entry)
	navW := mailNavW60
	if w < 900 {
		navW = 60
	}
	a.mailNav60(t, entry, navW, h)
	x, rest := navW, w-navW
	reading := m.composing || m.read != nil
	if rest < 700 {
		if reading {
			a.mailReader60(t, entry, x, rest, h, true)
		} else {
			a.mailList60(t, entry, x, rest, h, true)
		}
		return
	}
	listW := min(float32(380), max(float32(300), rest*.36))
	a.mailList60(t, entry, x, listW, h, false)
	a.mailReader60(t, entry, x+listW, rest-listW, h, false)
}

func mailRuleV60(t *tokens60, x, h float32) {
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(0), s.Width(1), s.Height(h), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
}

func (a *App) mailShortcuts60(entry *mailAccountState) {
	m := &a.mail
	step := func(by int) func() {
		return func() {
			if m.composing {
				return
			}
			messages := m.filteredMessages(entry)
			at := -1
			for i, msg := range messages {
				if m.read != nil && m.read.message.UID == msg.UID {
					at = i
				}
			}
			if at += by; at < 0 || at >= len(messages) {
				return
			}
			a.openMail60(entry, messages[at])
			list := a.namedScroll("mail-list")
			if top := float32(at) * mailRowH60; top < list.Y() {
				list.ScrollTo(0, top)
			} else if bottom := top + mailRowH60 - (float32(clipH) - 152); bottom > list.Y() {
				list.ScrollTo(0, bottom)
			}
		}
	}
	ui.Shortcut(0, ui.KeyDown, step(1))
	ui.Shortcut(0, ui.KeyUp, step(-1))
	ui.Shortcut(0, ui.KeyDelete, func() {
		if uids := m.targets(); !m.composing && len(uids) > 0 {
			a.trashMail(entry, uids)
		}
	})
	ui.Shortcut(ui.Cmd, ui.KeyN, func() {
		m.openComposeNew()
		a.Refresh()
	})
	ui.Shortcut(ui.Cmd, ui.KeyR, func() {
		if m.read != nil && !m.composing {
			m.openComposeReply(m.read.message)
			a.Refresh()
		}
	})
	ui.Shortcut(ui.Cmd, ui.KeyEnter, func() {
		if m.composing {
			a.sendComposedMail()
		}
	})
}

// openMail60 shows a message and marks it read, as mail programs do.
func (a *App) openMail60(entry *mailAccountState, msg mailbox.Message) {
	m := &a.mail
	m.composing, m.picked, m.purge = false, nil, nil
	a.readMailInline(entry, msg)
	if msg.Unread {
		a.markMail(entry, []uint32{msg.UID}, true)
	}
	a.Refresh()
}

// ---------------------------------------------------------------------------
// Accounts and folders

func (a *App) mailNav60(t *tokens60, entry *mailAccountState, w, h float32) {
	m := &a.mail
	icons := w < 100
	mailRuleV60(t, w-1, h)
	write := func() {
		m.openComposeNew()
		a.Refresh()
	}
	if icons {
		Button60(t, "写邮件", 12, 12, 36, 36, "", "edit", ButtonKindPrimary, true, write).Label("写邮件").Tooltip("写邮件")
	} else {
		text := "写邮件"
		if m.composeDirty() && !m.composing {
			text = "继续写信"
		}
		Button60(t, "写邮件", 12, 12, w-25, 36, text, "edit", ButtonKindPrimary, true, write).Label("写邮件")
	}

	const footH float32 = 56
	item := func(y float32, key, label, icon string, count int, selected bool, run func()) {
		btn := ui.ButtonBase().Key("mail-nav-"+key).Label(label).AccessSelected(selected).Tooltip(label).Style(
			s.Position(s.Absolute), s.Left(8), s.Top(y), s.Width(w-17), s.Height(34), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer))
		ink, weight := t.secondary, 400
		if selected {
			ink, weight = t.blue, 600
			btn.Style(s.Background(activeFill60(t)))
		} else {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		btn.OnClick(wrapClick(run))
		btn.Children(func() {
			icon60(icon, 13, 9, 16, ink).IgnoreInput(true)
			if icons {
				if count > 0 {
					ui.Box().Style(s.Position(s.Absolute), s.Left(30), s.Top(6), s.Width(7), s.Height(7), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
				}
				return
			}
			label60(label, 38, 8, 13, ink, weight, w-17-38-38).IgnoreInput(true)
			if count > 0 {
				rightLabel60(strconv.Itoa(count), w-17-44, 9, 34, 12, t.blue, false).IgnoreInput(true)
			}
		})
	}
	folders := entry.folders
	if len(folders) == 0 {
		folders = []mailbox.Folder{{Name: "INBOX", Role: mailbox.RoleInbox, Unread: entry.unreadCount}}
	}
	scroll := a.namedScroll("mail-nav")
	view := ui.ScrollView().Key("mail-nav").Scrollbars(false).TrackScroll(scroll).Style(s.Position(s.Absolute), s.Left(0), s.Top(58), s.Width(w-1), s.Height(h-58-footH))
	view.Children(func() {
		total := 34 + float32(len(m.accounts)+len(folders)+1)*36 + 46
		ui.Box().Style(s.Width(w-1), s.Height(total)).Children(func() {
			y := float32(0)
			if !icons {
				label60("账户", 16, y+4, 12, t.muted, 500, w-40)
				y += 26
			}
			for _, account := range m.accounts {
				id := account.account.ID()
				item(y, "account-"+id, account.account.Address, "mail", account.unreadCount, account == entry, func() {
					if account != entry {
						m.selectAccount(id)
						m.filterTab, m.searchQuery = account.filter, account.text
					}
				})
				y += 36
			}
			y += 8
			rule60(t, 12, y, w-25)
			y += 10
			for _, folder := range folders {
				label := folder.Name
				if folder.Role != "" {
					label = mailRoleNames[folder.Role]
				}
				count := folder.Unread
				if folder.Role != mailbox.RoleInbox && folder.Role != "" {
					count = 0
				}
				item(y, "folder-"+folder.Name, label, mailRoleIcons[folder.Role], count, !m.showCodes && folder.Name == entry.box(), func() {
					m.showCodes = false
					a.openMailFolder(entry, folder.Name)
				})
				y += 36
			}
			item(y, "codes", "验证码", "key_round", 0, m.showCodes, func() {
				m.closeRead()
				m.showCodes, m.composing = true, false
			})
		})
	})
	rule60(t, 12, h-footH, w-25)
	manage := func() {
		m.managing, m.adding, m.confirming = true, false, false
		a.mailOpen = true
		a.Refresh()
	}
	if icons {
		shellIconButton60(t, "mail-manage", "管理邮箱账户", "settings", 14, h-footH+12, 32, manage)
	} else {
		Button60(t, "管理邮箱账户", 12, h-footH+12, w-25, 32, "账户与提醒", "settings", ButtonKindSecondary, true, manage).Label("管理邮箱账户")
	}
}

// ---------------------------------------------------------------------------
// Message list

func (a *App) mailList60(t *tokens60, entry *mailAccountState, x, w, h float32, narrow bool) {
	m := &a.mail
	mailRuleV60(t, x+w-1, h)
	if m.showCodes {
		a.mailCodes60(t, x, w, h)
		return
	}
	heading60(entry.folderLabel(entry.box()), x+16, 15, 16, t.text, w-150)
	state := ""
	if entry.loading {
		state = "正在更新…"
	}
	rightLabel60(state, x+w-138, 18, 84, 12, t.muted, false)
	shellIconButton60(t, "mail-refresh", "刷新", "restart_alt", x+w-46, 10, 32, func() {
		entry.nudge()
		a.loadMail(entry, false)
		a.Refresh()
	})

	box := ui.Box().Style(s.Position(s.Absolute), s.Left(x+12), s.Top(50), s.Width(w-25), s.Height(34), s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t))
	box.Children(func() {
		icon60("search", 10, 9, 15, t.muted).IgnoreInput(true)
		text := a.namedStringSignal("mail-search", m.searchQuery)
		ui.Effect(func() { m.searchQuery = text.Get() })
		ui.TextInputBase(text).Placeholder("搜索发件人、主题或正文，按回车").OnTextKey(func(k ui.TextKey) bool {
			if k.Mods != 0 || k.Key != ui.KeyEnter {
				return false
			}
			m.searchQuery = k.Text()
			a.searchMail(entry)
			a.Refresh()
			return true
		}).Style(s.Position(s.Absolute), s.Left(32), s.Top(7), s.Width(w-25-66), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12.5),
			s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label("搜索邮件")
		if entry.text != "" {
			shellIconButton60(t, "mail-search-clear", "清除搜索", "close", w-25-30, 4, 26, func() {
				m.searchQuery = ""
				a.searchMail(entry)
				a.Refresh()
			})
		}
	})
	const tabsY float32 = 88
	listY := float32(128)
	narrowBulk := narrow && len(m.picked) > 0
	if narrowBulk {
		listY += 40
	}
	rule60(t, x, listY-1, w-1)
	messages := m.filteredMessages(entry)
	if len(m.picked) > 0 {
		all := len(m.picked) == len(messages)
		Button60(t, "mail-pick-all", x+12, tabsY+4, 62, 28, boolText(all, "全不选", "全选"), "", ButtonKindText, true, func() {
			m.picked = nil
			if !all {
				for _, msg := range messages {
					m.pick(msg.UID)
				}
			}
			a.requestRebuild()
		})
		label60(fmt.Sprintf("已选 %d 封", len(m.picked)), x+80, tabsY+9, 13, t.text, 500, 90)
		Button60(t, "mail-pick-cancel", x+w-66, tabsY+4, 52, 28, "取消", "", ButtonKindText, true, func() {
			m.picked = nil
			a.requestRebuild()
		})
		if narrowBulk {
			a.mailNarrowBulkBar60(t, entry, x+12, tabsY+38, w-24)
		}
	} else {
		left := x + 8
		for i, name := range []string{"全部", "未读", "验证码", "星标"} {
			tabW := textWidth60(name, 13) + 24
			tabItem60(t, "mail-tab-"+strconv.Itoa(i), name, name, left, tabsY, tabW, 40, m.filterTab == i, func() { a.setMailFilter(entry, i) })
			left += tabW
		}
	}

	if len(messages) == 0 {
		title, detail := "没有邮件", ""
		switch {
		case entry.listError != "":
			title, detail = "没有读取到邮件", entry.listError
		case entry.loading || !entry.loaded:
			title = "正在读取邮件…"
		case entry.text != "":
			title, detail = "没有找到邮件", "换个关键词，或清除搜索后再试。"
		}
		centered60(title, x+16, listY+80, w-32, 24, 14, t.text, 600)
		centered60(detail, x+16, listY+108, w-32, 20, 12.5, t.secondary, 400)
		if entry.listError != "" {
			Button60(t, "mail-retry", x+w/2-40, listY+138, 80, 32, "重试", "", ButtonKindSecondary, true, func() { a.loadMail(entry, false) })
		}
		return
	}
	scroll := a.namedScroll("mail-list")
	view := ui.ScrollView().Key("mail-list").TrackScroll(scroll).Style(s.Position(s.Absolute), s.Left(x), s.Top(listY), s.Width(w-1), s.Height(h-listY))
	if a.Win != nil {
		attachSmoothWheel(&view, scroll, 2.4)
	}
	total := float32(len(messages)) * mailRowH60
	more := entry.more && m.filterTab != 2
	if more {
		total += 56
	}
	view.Children(func() {
		ui.Box().Style(s.Width(w-1), s.Height(max(total, h-listY))).Children(func() {
			for i, msg := range messages {
				a.mailRow60(t, entry, msg, float32(i)*mailRowH60, w-1)
			}
			if more {
				Button60(t, "mail-more", w/2-60, total-44, 120, 32, boolText(entry.loading, "正在读取…", "加载更早的邮件"), "", ButtonKindSecondary, !entry.loading, func() { a.loadMail(entry, true) })
			}
		})
	})
}

func mailWhen60(at, now time.Time) string {
	at, now = at.Local(), now.Local()
	switch {
	case at.IsZero():
		return ""
	case at.Format("20060102") == now.Format("20060102"):
		return at.Format("15:04")
	case at.Year() == now.Year():
		return fmt.Sprintf("%d月%d日", int(at.Month()), at.Day())
	}
	return at.Format("2006-01-02")
}

func (a *App) mailRow60(t *tokens60, entry *mailAccountState, msg mailbox.Message, y, w float32) {
	m := &a.mail
	uid := strconv.FormatUint(uint64(msg.UID), 10)
	open := !m.composing && m.read != nil && m.read.account == entry && m.read.message.UID == msg.UID
	picked := m.picked[msg.UID]
	row := ui.ButtonBase().Key("mail-row-"+uid).Label("查看邮件 "+mailSubject(msg)).AccessSelected(open).Style(
		s.Position(s.Absolute), s.Left(0), s.Top(y), s.Width(w), s.Height(mailRowH60), s.Cursor(s.CursorPointer))
	if open || picked {
		row.Style(s.Background(activeFill60(t)))
	} else {
		row.Style(s.Hover(s.Background(hoverFill60(t))))
	}
	row.OnClick(func() { a.openMail60(entry, msg) })
	row.ContextMenu(func(menu *ui.Menu) { a.mailMenu60(menu, entry, msg) })
	row.Children(func() {
		name, weight := mailFromShort(msg.From), 400
		if role := entry.role(); role == mailbox.RoleSent || role == mailbox.RoleDrafts {
			name = "收件人：" + boolText(msg.To == "", "未填写", msg.To)
		}
		if msg.Unread {
			weight = 600
			ui.Box().Style(s.Position(s.Absolute), s.Left(4), s.Top(28), s.Width(7), s.Height(7), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
		}
		label60(name, 42, 12, 13.5, t.text, weight, w-42-100).IgnoreInput(true)
		rightLabel60(mailWhen60(msg.Date, time.Now()), w-94, 13, 80, 12, t.muted, false).IgnoreInput(true)
		right := w - 14
		if msg.Flagged {
			right -= 18
			icon60("star", right+2, 36, 14, t.orange).IgnoreInput(true)
		}
		if isCodeLikeMessage(msg) {
			right -= 54
			chip60(t, "验证码", right+2, 33, 50, 20, t.blue, false)
		}
		label60(mailSubject(msg), 42, 35, 13, boolColor(msg.Unread, t.text, t.secondary), 400, right-48).IgnoreInput(true)
	})
	rule60(t, 42, y+mailRowH60-1, w-42)
	mark := ui.ButtonBase().Key("mail-pick-"+uid).Label("选择邮件 "+mailSubject(msg)).AccessSelected(picked).Style(
		s.Position(s.Absolute), s.Left(12), s.Top(y+22), s.Width(20), s.Height(20), s.Radius(5), s.Cursor(s.CursorPointer),
		s.BorderWidth(1), s.BorderColor(Col(boolColor(picked, t.blue, t.muted))), s.Background(Col(boolColor(picked, t.blue, t.surface))))
	mark.OnClick(wrapClick(func() { m.pick(msg.UID) }))
	if picked {
		mark.Children(func() { icon60("check", 2, 2, 14, t.onBlue).IgnoreInput(true) })
	}
}

func (m *mailState) pick(uid uint32) {
	if m.picked == nil {
		m.picked = map[uint32]bool{}
	}
	if m.purge = nil; m.picked[uid] {
		delete(m.picked, uid)
		return
	}
	m.picked[uid] = true
}

func (a *App) mailMenu60(menu *ui.Menu, entry *mailAccountState, msg mailbox.Message) {
	m, uids := &a.mail, []uint32{msg.UID}
	menu.Item(boolText(msg.Unread, "标为已读", "标为未读")).OnClick(func() { a.markMail(entry, uids, msg.Unread) })
	menu.Item(boolText(msg.Flagged, "取消星标", "加星标")).OnClick(func() { a.starMail(entry, uids, !msg.Flagged) })
	menu.Item("选择").OnClick(func() {
		m.pick(msg.UID)
		a.Refresh()
	})
	menu.Separator()
	menu.Submenu("移动到", func(menu *ui.Menu) { a.mailMoveMenu60(menu, entry, uids) })
	if trash := entry.folderFor(mailbox.RoleTrash); trash != "" && trash != entry.box() {
		menu.Item("删除").OnClick(func() { a.trashMail(entry, uids) })
	}
}

func (a *App) mailMoveMenu60(menu *ui.Menu, entry *mailAccountState, uids []uint32) {
	for _, folder := range entry.folders {
		if folder.Name != entry.box() && folder.Role != mailbox.RoleDrafts && folder.Role != mailbox.RoleSent {
			menu.Item(entry.folderLabel(folder.Name)).OnClick(func() { a.moveMail(entry, uids, folder.Name) })
		}
	}
}

// mailCodes60 lists the codes recognized since the app started.
func (a *App) mailCodes60(t *tokens60, x, w, h float32) {
	m := &a.mail
	heading60("验证码", x+16, 15, 16, t.text, 120)
	label60("只保留本次运行期间识别到的", x+16, 42, 12, t.secondary, 400, w-32)
	rule60(t, x, 69, w-1)
	if len(m.codes) == 0 {
		centered60("还没有验证码", x+16, 150, w-32, 24, 14, t.text, 600)
		centered60("新邮件里的验证码会出现在这里。", x+16, 178, w-32, 20, 12.5, t.secondary, 400)
		return
	}
	Button60(t, "清空验证码记录", x+w-66, 12, 52, 30, "清空", "", ButtonKindText, true, func() { m.codes = nil })
	for i, rec := range m.codes {
		y := 70 + float32(i)*62
		if y+62 > h {
			break
		}
		heading60(rec.Code, x+16, y+10, 17, t.blue, w-110)
		label60(rec.CapturedAt.Local().Format("15:04")+" · "+rec.Subject, x+16, y+36, 12, t.secondary, 400, w-110)
		Button60(t, fmt.Sprintf("mail-code-%d", i), x+w-72, y+15, 58, 32, "复制", "", ButtonKindSecondary, true, func() {
			if copyTextToClipboard(rec.Code) {
				a.pushToast("已复制验证码")
			}
		}).Label("复制验证码 " + rec.Code)
		rule60(t, x+16, y+61, w-17)
	}
}

// mailNarrowBulkBar60 在窄窗（右侧阅读栏隐藏）多选态下直接于列表顶栏展示批量操作按钮，
// 复用与 mailToolbar60 一致的已读/星标/归档/移动/删除逻辑。
func (a *App) mailNarrowBulkBar60(t *tokens60, entry *mailAccountState, x, y, w float32) {
	m := &a.mail
	uids := m.targets()
	if len(uids) == 0 {
		return
	}
	unread, starred := false, true
	for _, msg := range entry.messages {
		if slices.Contains(uids, msg.UID) {
			unread = unread || msg.Unread
			starred = starred && msg.Flagged
		}
	}
	left, right := x, x+w
	place := func(key, text, icon string, kind int, run func()) {
		const width float32 = 34
		if left+width > right {
			return
		}
		Button60(t, "mail-narrow-act-"+key, left, y, width, 30, "", icon, kind, true, run).Label(text).Tooltip(text)
		left += width + 6
	}
	place("seen", boolText(unread, "标为已读", "标为未读"), boolText(unread, "mail_open", "mail"), ButtonKindSecondary, func() {
		a.markMail(entry, uids, unread)
	})
	place("star", boolText(starred, "取消星标", "加星标"), "star", boolKind60(starred), func() {
		a.starMail(entry, uids, !starred)
	})
	if archive := entry.folderFor(mailbox.RoleArchive); archive != "" && archive != entry.box() {
		place("archive", "归档", "archive", ButtonKindSecondary, func() {
			a.moveMail(entry, uids, archive)
		})
	}
	if left+78 <= right && len(entry.folders) > 1 {
		ui.ButtonBase().Key("mail-narrow-act-move").Label("移动到").PopoverMenuButton(func(menu *ui.Menu) {
			a.mailMoveMenu60(menu, entry, uids)
		}).Style(
			s.Position(s.Absolute), s.Left(left), s.Top(y), s.Width(78), s.Height(30), s.Radius(themes.RadiusControl60), s.BorderWidth(1), hairline60(t),
			s.Background(Col(boolColor(t.dark, t.control, t.surface))), s.Hover(s.Background(hoverFill60(t))), s.Cursor(s.CursorPointer),
		).Children(func() {
			label60("移动到", 10, 5, 12.5, t.text, 500, 44).IgnoreInput(true)
			ui.Box().Style(s.Position(s.Absolute), s.Left(56), s.Top(8), s.Width(14), s.Height(14), s.Rotate(90)).IgnoreInput(true).Children(func() {
				icon60("chevron_right", 0, 0, 14, t.muted).IgnoreInput(true)
			})
		})
		left += 84
	}
	purge := slices.Equal(m.purge, uids)
	trash := entry.folderFor(mailbox.RoleTrash)
	final := trash == "" || trash == entry.box()
	place("delete", boolText(final, "彻底删除", "删除"), "delete", boolKind(purge), func() {
		a.trashMail(entry, uids)
	})
}
