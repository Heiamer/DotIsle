package ui

import (
	"fmt"
	"slices"
	"strconv"
	"strings"
	"time"

	"dotisle/settings/mailbox"
	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	mailNavW60     float32 = 204
	mailRowH60     float32 = 80
	mailToolbarH60 float32 = 52
)

var mailRoleIcons = map[mailbox.FolderRole]string{
	mailbox.RoleInbox: "inbox", mailbox.RoleDrafts: "file_pen", mailbox.RoleSent: "send",
	mailbox.RoleArchive: "archive", mailbox.RoleJunk: "shield_alert", mailbox.RoleTrash: "delete", "": "folder",
}

// mailAvatarPalette60 为发件人生成稳定、低刺眼的桌面邮件客户端头像配色。
var mailAvatarPalette60 = [...]uint32{
	0x2563EB, 0x7C3AED, 0x059669, 0xD97706, 0xE11D48, 0x0891B2, 0x4F46E5, 0x0D9488,
}

func mailAvatarColor60(seed string) uint32 {
	var h uint32 = 2166136261
	for i := 0; i < len(seed); i++ {
		h ^= uint32(seed[i])
		h *= 16777619
	}
	return mailAvatarPalette60[int(h)%len(mailAvatarPalette60)]
}

func mailAvatarInitial60(name string) string {
	trimmed := strings.TrimSpace(name)
	if trimmed == "" {
		return "M"
	}
	for _, r := range trimmed {
		if r == '"' || r == '\'' || r == '<' || r == '(' {
			continue
		}
		return strings.ToUpper(string(r))
	}
	return "M"
}

// mailClient60 呈现标准三栏桌面邮箱工作台：左侧文件夹栏 + 中间邮件列表 + 右侧信纸阅读/写信区。
// 窄窗口自动在列表与阅读区之间平滑切换。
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
	listW := min(float32(384), max(float32(316), rest*.37))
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
			} else if bottom := top + mailRowH60 - (float32(clipH) - 160); bottom > list.Y() {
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
// Left Pane: Accounts and Folders (Apple Mail / Spark 风格文件夹侧栏)

func (a *App) mailNav60(t *tokens60, entry *mailAccountState, w, h float32) {
	m := &a.mail
	icons := w < 100
	ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(w-1), s.Height(h), s.Background(Col(t.sidebar))).IgnoreInput(true)
	mailRuleV60(t, w-1, h)

	write := func() {
		m.openComposeNew()
		a.Refresh()
	}
	if icons {
		Button60(t, "写邮件", 12, 12, 36, 36, "", "edit", ButtonKindPrimary, true, write).Label("写邮件").Tooltip("写邮件 (Ctrl+N)")
	} else {
		text := "写邮件"
		if m.composeDirty() && !m.composing {
			text = "继续写信"
		}
		Button60(t, "写邮件", 14, 12, w-29, 36, text, "edit", ButtonKindPrimary, true, write).Label("写邮件")
	}

	const footH float32 = 54
	folderItem := func(y float32, key, label, icon string, count int, selected bool, run func()) {
		btn := ui.ButtonBase().Key("mail-nav-"+key).Label(label).AccessSelected(selected).Tooltip(label).Style(
			s.Position(s.Absolute), s.Left(10), s.Top(y), s.Width(w-21), s.Height(34), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
			s.Pressed(s.Scale(0.98)), poseOnlySnappy,
		)
		ink, weight := t.secondary, 400
		if selected {
			ink, weight = t.blue, 600
			btn.Style(s.Background(activeFill60(t)))
		} else {
			btn.Style(s.Hover(s.Background(hoverFill60(t))))
		}
		btn.OnClick(wrapClick(run))
		btn.Children(func() {
			if selected && !icons {
				ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(8), s.Width(3), s.Height(18), s.Radius(1.5), s.Background(Col(t.blue))).IgnoreInput(true)
			}
			icon60(icon, 12, 9, 16, ink).IgnoreInput(true)
			if icons {
				if count > 0 {
					ui.Box().Style(s.Position(s.Absolute), s.Left(28), s.Top(6), s.Width(7), s.Height(7), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
				}
				return
			}
			badgeReserve := float32(10)
			if count > 0 {
				badgeText := strconv.Itoa(count)
				if count > 99 {
					badgeText = "99+"
				}
				bw := max(float32(22), textWidth60(badgeText, 11)+12)
				badgeReserve = bw + 14
				bx := w - 21 - bw - 8
				bg := AlphaCol(t.blue, 0.14)
				fg := t.blue
				if selected {
					bg = Col(t.blue)
					fg = t.onBlue
				}
				ui.Box().Style(s.Position(s.Absolute), s.Left(bx), s.Top(8), s.Width(bw), s.Height(18), s.Radius(9), s.Background(bg)).IgnoreInput(true)
				centered60(badgeText, bx, 8, bw, 18, 11, fg, 600).IgnoreInput(true)
			}
			label60(label, 36, 8, 13, ink, weight, w-21-36-badgeReserve).IgnoreInput(true)
		})
	}

	folders := entry.folders
	if len(folders) == 0 {
		folders = []mailbox.Folder{{Name: "INBOX", Role: mailbox.RoleInbox, Unread: entry.unreadCount}}
	}
	scroll := a.namedScroll("mail-nav")
	view := ui.ScrollView().Key("mail-nav").Scrollbars(false).TrackScroll(scroll).Style(s.Position(s.Absolute), s.Left(0), s.Top(58), s.Width(w-1), s.Height(h-58-footH))
	view.Children(func() {
		acctH := float32(len(m.accounts)) * 42
		total := 28 + acctH + 34 + float32(len(folders)+1)*36 + 32
		ui.Box().Style(s.Width(w-1), s.Height(total)).Children(func() {
			y := float32(0)
			if !icons {
				label60("邮箱账户", 18, y+4, 11.5, t.muted, 600, w-36).IgnoreInput(true)
				y += 24
			}
			for _, account := range m.accounts {
				account := account
				id := account.account.ID()
				selected := account == entry
				avCol := mailAvatarColor60(account.account.Address)
				btn := ui.ButtonBase().Key("mail-nav-account-"+id).Label(account.account.Address).AccessSelected(selected).Tooltip(account.account.Address).Style(
					s.Position(s.Absolute), s.Left(10), s.Top(y), s.Width(w-21), s.Height(38), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
					s.Pressed(s.Scale(0.98)), poseOnlySnappy,
				)
				if selected {
					btn.Style(s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t))
				} else {
					btn.Style(s.Hover(s.Background(hoverFill60(t))))
				}
				btn.OnClick(wrapClick(func() {
					if account != entry {
						m.selectAccount(id)
						m.filterTab, m.searchQuery = account.filter, account.text
					}
				}))
				btn.Children(func() {
					if icons {
						ui.Box().Style(s.Position(s.Absolute), s.Left(8), s.Top(7), s.Width(24), s.Height(24), s.Radius(12), s.Background(Col(avCol))).IgnoreInput(true)
						centered60(mailAvatarInitial60(account.account.Address), 8, 7, 24, 24, 11, 0xFFFFFF, 600).IgnoreInput(true)
						return
					}
					ui.Box().Style(s.Position(s.Absolute), s.Left(9), s.Top(7), s.Width(24), s.Height(24), s.Radius(12), s.Background(Col(avCol))).IgnoreInput(true)
					centered60(mailAvatarInitial60(account.account.Address), 9, 7, 24, 24, 11, 0xFFFFFF, 600).IgnoreInput(true)
					nameW := w - 21 - 40 - 10
					if account.unreadCount > 0 {
						badgeText := strconv.Itoa(account.unreadCount)
						bw := max(float32(20), textWidth60(badgeText, 10.5)+10)
						nameW -= bw + 6
						ui.Box().Style(s.Position(s.Absolute), s.Left(w-21-bw-8), s.Top(10), s.Width(bw), s.Height(18), s.Radius(9), s.Background(AlphaCol(t.blue, 0.14))).IgnoreInput(true)
						centered60(badgeText, w-21-bw-8, 10, bw, 18, 10.5, t.blue, 600).IgnoreInput(true)
					}
					label60(account.account.Address, 40, 10, 12.5, boolColor(selected, t.text, t.secondary), boolWeight(selected, 600, 400), nameW).IgnoreInput(true)
				})
				y += 42
			}

			y += 8
			rule60(t, 14, y, w-29)
			y += 10
			if !icons {
				label60("文件夹", 18, y+2, 11.5, t.muted, 600, w-36).IgnoreInput(true)
				y += 22
			}
			for _, folder := range folders {
				folder := folder
				label := folder.Name
				if folder.Role != "" {
					label = mailRoleNames[folder.Role]
				}
				count := folder.Unread
				if folder.Role != mailbox.RoleInbox && folder.Role != "" {
					count = 0
				}
				folderItem(y, "folder-"+folder.Name, label, mailRoleIcons[folder.Role], count, !m.showCodes && folder.Name == entry.box(), func() {
					m.showCodes = false
					a.openMailFolder(entry, folder.Name)
				})
				y += 36
			}
			folderItem(y, "codes", "验证码", "key_round", len(m.codes), m.showCodes, func() {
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
		shellIconButton60(t, "mail-manage", "管理邮箱账户", "settings", 14, h-footH+11, 32, manage)
	} else {
		Button60(t, "管理邮箱账户", 14, h-footH+11, w-29, 32, "账户与提醒", "settings", ButtonKindSecondary, true, manage).Label("管理邮箱账户")
	}
}

// ---------------------------------------------------------------------------
// Middle Pane: Message List (独立纯净列表面板 + 发件人彩色头像 + 3 行邮件预览)

func (a *App) mailList60(t *tokens60, entry *mailAccountState, x, w, h float32, narrow bool) {
	m := &a.mail
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(0), s.Width(w-1), s.Height(h), s.Background(Col(t.surface))).IgnoreInput(true)
	mailRuleV60(t, x+w-1, h)
	if m.showCodes {
		a.mailCodes60(t, x, w, h)
		return
	}

	// 顶部文件夹标题 + 未读数 + 刷新按钮
	folderTitle := entry.folderLabel(entry.box())
	heading60(folderTitle, x+16, 14, 16, t.text, w-156)
	state := ""
	if entry.loading {
		state = "正在更新…"
	} else if entry.role() == mailbox.RoleInbox && entry.unreadCount > 0 {
		state = fmt.Sprintf("%d 封未读", entry.unreadCount)
	} else if len(entry.messages) > 0 {
		state = fmt.Sprintf("%d 封邮件", len(entry.messages))
	}
	rightLabel60(state, x+w-142, 17, 90, 12, t.muted, false)
	shellIconButton60(t, "mail-refresh", "刷新", "restart_alt", x+w-44, 9, 32, func() {
		entry.nudge()
		a.loadMail(entry, false)
		a.Refresh()
	})

	// 圆角搜索框
	box := ui.Box().Style(
		s.Position(s.Absolute), s.Left(x+14), s.Top(48), s.Width(w-29), s.Height(34),
		s.Radius(17), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t),
	)
	box.Children(func() {
		icon60("search", 11, 9, 15, t.muted).IgnoreInput(true)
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
		}).Style(s.Position(s.Absolute), s.Left(33), s.Top(7), s.Width(w-29-66), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(12.5),
			s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label("搜索邮件")
		if entry.text != "" {
			shellIconButton60(t, "mail-search-clear", "清除搜索", "close", w-29-30, 4, 26, func() {
				m.searchQuery = ""
				a.searchMail(entry)
				a.Refresh()
			})
		}
	})

	// 紧凑筛选分段胶囊（多选态切换为批量工具栏）
	const tabsY float32 = 90
	listY := float32(132)
	narrowBulk := narrow && len(m.picked) > 0
	if narrowBulk {
		listY += 38
	}
	rule60(t, x, listY-1, w-1)
	messages := m.filteredMessages(entry)
	if len(m.picked) > 0 {
		all := len(m.picked) == len(messages)
		Button60(t, "mail-pick-all", x+12, tabsY+2, 62, 28, boolText(all, "全不选", "全选"), "", ButtonKindText, true, func() {
			m.picked = nil
			if !all {
				for _, msg := range messages {
					m.pick(msg.UID)
				}
			}
			a.requestRebuild()
		})
		label60(fmt.Sprintf("已选 %d 封", len(m.picked)), x+80, tabsY+7, 13, t.text, 600, 90)
		Button60(t, "mail-pick-cancel", x+w-66, tabsY+2, 52, 28, "取消", "", ButtonKindText, true, func() {
			m.picked = nil
			a.requestRebuild()
		})
		if narrowBulk {
			a.mailNarrowBulkBar60(t, entry, x+14, tabsY+36, w-28)
		}
	} else {
		segmented60(t, []string{"全部", "未读", "验证码", "星标"}, x+14, tabsY, w-29, 32, m.filterTab, func(i int) {
			a.setMailFilter(entry, i)
		})
	}

	if len(messages) == 0 {
		title, detail := "当前文件夹没有邮件", ""
		switch {
		case entry.listError != "":
			title, detail = "没有读取到邮件", entry.listError
		case entry.loading || !entry.loaded:
			title = "正在同步邮件…"
		case entry.text != "":
			title, detail = "没有找到匹配的邮件", "换个关键词，或清除搜索后再试。"
		}
		icon60("inbox", x+w/2-18, listY+64, 36, t.muted).IgnoreInput(true)
		centered60(title, x+16, listY+108, w-32, 24, 14, t.text, 600)
		centered60(detail, x+16, listY+136, w-32, 20, 12.5, t.secondary, 400)
		if entry.listError != "" {
			Button60(t, "mail-retry", x+w/2-40, listY+166, 80, 32, "重试", "", ButtonKindSecondary, true, func() { a.loadMail(entry, false) })
		}
		return
	}

	scroll := a.namedScroll("mail-list")
	view := ui.ScrollView().Key("mail-list").TrackScroll(scroll).Style(s.Position(s.Absolute), s.Left(x), s.Top(listY), s.Width(w-1), s.Height(h-listY))
	if a.Win != nil {
		attachSmoothWheel(&view, scroll, 2.4)
	}
	total := float32(len(messages))*mailRowH60 + 8
	more := entry.more && m.filterTab != 2
	if more {
		total += 52
	}
	view.Children(func() {
		ui.Box().Style(s.Width(w-1), s.Height(max(total, h-listY))).Children(func() {
			for i, msg := range messages {
				a.mailRow60(t, entry, msg, 4+float32(i)*mailRowH60, w-1)
			}
			if more {
				Button60(t, "mail-more", w/2-64, total-44, 128, 32, boolText(entry.loading, "正在读取…", "加载更早的邮件"), "", ButtonKindSecondary, !entry.loading, func() { a.loadMail(entry, true) })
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
	selecting := len(m.picked) > 0

	name := mailFromShort(msg.From)
	subMeta := mailSenderAddress(msg)
	if role := entry.role(); role == mailbox.RoleSent || role == mailbox.RoleDrafts {
		name = "收件人：" + boolText(msg.To == "", "未填写", msg.To)
		subMeta = boolText(role == mailbox.RoleDrafts, "草稿 · 点击继续编辑", "已发送邮件")
	}
	if subMeta == "" || strings.EqualFold(subMeta, name) {
		subMeta = entry.folderLabel(entry.box())
	}
	avCol := mailAvatarColor60(name + subMeta)

	// 圆角浮卡邮件行，选中态柔和填充 + 左侧蓝色指示条
	row := ui.ButtonBase().Key("mail-row-"+uid).Label("查看邮件 "+mailSubject(msg)).AccessSelected(open).Style(
		s.Position(s.Absolute), s.Left(6), s.Top(y+2), s.Width(w-12), s.Height(mailRowH60-4),
		s.Radius(10), s.Cursor(s.CursorPointer),
	)
	if open || picked {
		row.Style(s.Background(activeFill60(t)))
	} else {
		row.Style(s.Hover(s.Background(hoverFill60(t))))
	}
	row.OnClick(func() { a.openMail60(entry, msg) })
	row.ContextMenu(func(menu *ui.Menu) { a.mailMenu60(menu, entry, msg) })
	row.Children(func() {
		rw := w - 12
		if msg.Unread {
			ui.Box().Style(s.Position(s.Absolute), s.Left(2), s.Top(20), s.Width(3), s.Height(36), s.Radius(1.5), s.Background(Col(t.blue))).IgnoreInput(true)
		}
		// 左侧 34×34 彩色发件人头像（未选中时展示头像，选中时由下方覆盖层呈现蓝色对勾）
		if !picked {
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(12), s.Top(21), s.Width(34), s.Height(34), s.Radius(17),
				s.Background(AlphaCol(avCol, boolFloat(t.dark, 0.28, 0.14))),
			).IgnoreInput(true)
			centered60(mailAvatarInitial60(name), 12, 21, 34, 34, 13.5, avCol, 600).IgnoreInput(true)
		}

		// Row 1: 发件人 + 时间
		const textX float32 = 56
		timeCol := t.muted
		if msg.Unread {
			timeCol = t.blue
		}
		label60(name, textX, 10, 13.5, t.text, boolWeight(msg.Unread, 600, 500), rw-textX-76).IgnoreInput(true)
		rightLabel60(mailWhen60(msg.Date, time.Now()), rw-72, 11, 62, 11.5, timeCol, msg.Unread).IgnoreInput(true)

		// Row 2: 邮件主题 + 星标/验证码徽章
		right := rw - 10
		if msg.Flagged {
			right -= 18
			icon60("star", right+2, 32, 14, t.orange).IgnoreInput(true)
		}
		if isCodeLikeMessage(msg) {
			right -= 54
			chip60(t, "验证码", right+2, 29, 50, 20, t.blue, false)
		}
		label60(mailSubject(msg), textX, 31, 13, boolColor(msg.Unread, t.text, t.secondary), boolWeight(msg.Unread, 500, 400), max(60, right-textX-6)).IgnoreInput(true)

		// Row 3: 发件地址 / 辅助信息
		label60(subMeta, textX, 51, 11.5, t.muted, 400, rw-textX-12).Style(s.Overflow(s.Clip)).IgnoreInput(true)
	})

	if !open && !picked {
		rule60(t, 62, y+mailRowH60-1, w-74)
	}

	// 头像即多选热区（保留完整「选择邮件」无障碍标签，日常不露丑陋方框，点击/多选即变蓝勾）
	mark := ui.ButtonBase().Key("mail-pick-"+uid).Label("选择邮件 "+mailSubject(msg)).AccessSelected(picked).Tooltip("选择此邮件").Style(
		s.Position(s.Absolute), s.Left(18), s.Top(y+23), s.Width(34), s.Height(34), s.Radius(17), s.Cursor(s.CursorPointer),
	)
	if picked {
		mark.Style(s.Background(Col(t.blue)), s.BorderWidth(0))
	} else if selecting {
		mark.Style(s.Background(Col(t.surface)), s.BorderWidth(1.5), s.BorderColor(Col(t.muted)), s.Hover(s.BorderColor(Col(t.blue))))
	} else {
		mark.Style(s.Background(s.Transparent), s.Hover(s.Of(s.Background(AlphaCol(t.blue, 0.16)), s.BorderWidth(1.5), s.BorderColor(Col(t.blue)))))
	}
	mark.OnClick(wrapClick(func() { m.pick(msg.UID) }))
	if picked {
		mark.Children(func() { icon60("check", 9, 9, 16, t.onBlue).IgnoreInput(true) })
	}
}

func boolFloat(cond bool, a, b float64) float64 {
	if cond {
		return a
	}
	return b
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
			folder := folder
			menu.Item(entry.folderLabel(folder.Name)).OnClick(func() { a.moveMail(entry, uids, folder.Name) })
		}
	}
}

// mailCodes60 lists the codes recognized since the app started.
func (a *App) mailCodes60(t *tokens60, x, w, h float32) {
	m := &a.mail
	heading60("验证码", x+16, 15, 16, t.text, 120)
	label60("只保留本次运行期间识别到的验证码", x+16, 42, 12, t.secondary, 400, w-32)
	rule60(t, x, 69, w-1)
	if len(m.codes) == 0 {
		icon60("key_round", x+w/2-18, 126, 36, t.muted).IgnoreInput(true)
		centered60("还没有验证码", x+16, 170, w-32, 24, 14, t.text, 600)
		centered60("新邮件里的验证码会自动提取并出现在这里。", x+16, 198, w-32, 20, 12.5, t.secondary, 400)
		return
	}
	Button60(t, "清空验证码记录", x+w-66, 12, 52, 30, "清空", "", ButtonKindText, true, func() { m.codes = nil })
	for i, rec := range m.codes {
		rec := rec
		y := 74 + float32(i)*68
		if y+68 > h {
			break
		}
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+12), s.Top(y), s.Width(w-25), s.Height(60), s.Radius(10), s.Background(Col(t.inset))).IgnoreInput(true)
		heading60(rec.Code, x+24, y+8, 18, t.blue, w-120)
		label60(rec.CapturedAt.Local().Format("15:04")+" · "+rec.Subject, x+24, y+34, 12, t.secondary, 400, w-120)
		Button60(t, fmt.Sprintf("mail-code-%d", i), x+w-82, y+14, 58, 32, "复制", "", ButtonKindPrimary, true, func() {
			if copyTextToClipboard(rec.Code) {
				a.pushToast("已复制验证码")
			}
		}).Label("复制验证码 " + rec.Code)
	}
}

// mailNarrowBulkBar60 在窄窗（右侧阅读栏隐藏）多选态下直接于列表顶栏展示批量操作按钮。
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
		a.popoverMenu60("mail-narrow-act-move", "移动到", "移动到", func(menu *ui.Menu) {
			a.mailMoveMenu60(menu, entry, uids)
		}).Style(s.Position(s.Absolute), s.Left(left), s.Top(y), s.Width(78), s.Height(30))
		left += 84
	}
	purge := slices.Equal(m.purge, uids)
	trash := entry.folderFor(mailbox.RoleTrash)
	final := trash == "" || trash == entry.box()
	place("delete", boolText(final, "彻底删除", "删除"), "delete", boolKind(purge), func() {
		a.trashMail(entry, uids)
	})
}
