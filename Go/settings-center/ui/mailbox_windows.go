package ui

import (
	"dotisle/settings/mailbox"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"strings"
)

func (a *App) mailPluginRow(x, y, w float32) float32 {
	const height = 102
	p, s := &a.Palette, &a.Palette.Scheme
	appleWidgetSurface(p, overviewRect{"", x, y, w, height})
	Label("邮箱", x+22, y+16, 18, s.OnSurface, true, w-160)
	Label("管理多个邮箱 · 验证码可在灵动岛复制", x+22, y+52, 12, s.OnSurfaceVariant, false, w-168)
	Button(p, "打开邮箱", x+w-131, y+29, 108, 38, "打开邮箱", "", true, true, func() { a.mailOpen = true; a.Refresh() })
	return y + height + 12
}

const mailDialogWidth, mailDialogHeight float32 = 620, 489

func (a *App) mailDialog() {
	m, p := &a.mail, &a.Palette
	s := &p.Scheme
	open := true
	dismiss := func() {
		if !m.working {
			a.closeMailDialog()
			a.requestRebuild()
		}
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .42)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(mailDialogWidth)).Style(style.Height(mailDialogHeight))
		setupDialogStyle(&panel, p)
		panel.Children(func() {
			title := "邮箱"
			switch {
			case m.managing && !m.adding:
				title = "邮箱账户"
			case m.adding || m.active() == nil && !m.unreadable:
				title = "添加邮箱"
			}
			Label(title, 24, 22, 21, s.OnSurface, true, mailDialogWidth-110)
			IconButton(p, "关闭邮箱", mailDialogWidth-67, 14, 44, 44, "close", false, !m.working, dismiss)
			switch {
			case m.unreadable:
				Label("本机邮箱凭据不可读取，未改动原文件。", 24, 60, 12, s.OnSurfaceVariant, false, mailDialogWidth-48)
				a.mailRemoveActions(nil)
			case m.adding || m.active() == nil:
				a.mailAddForm()
			case m.managing:
				a.mailAccountPicker()
			default:
				a.mailInbox(m.active())
			}
		})
	})
	if !open && !m.working {
		a.closeMailDialog()
	}
}

func (a *App) mailAddForm() {
	m, p := &a.mail, &a.Palette
	s := &p.Scheme
	const w, h = mailDialogWidth, mailDialogHeight
	const formTop, gap = 96, 12
	status := m.status
	if status == "" {
		status = "请在邮箱网站开启 IMAP，并生成专用授权码。"
	}
	Label(status, 24, 60, 12, s.OnSurfaceVariant, false, w-48)
	a.dialogFieldInput(p, 24, formTop, w-48, "邮箱地址", &m.address, 254, false, m.working)
	a.dialogFieldInput(p, 24, formTop+dialogFieldHeight+gap, w-48, "IMAP 域名 · QQ / 163 / 126 可留空", &m.server, 253, false, m.working)
	a.dialogFieldInput(p, 24, formTop+2*(dialogFieldHeight+gap), w-48, "IMAP 授权码", &m.secret, 256, true, m.working)
	Label("授权码用 Windows 用户级加密保存在本机，邮件直接与邮箱服务器收发。", 24, 344, 12, s.OnSurfaceVariant, false, w-48)
	Label("邮件正文不会保存到硬盘。打开未读邮件会标为已读，并同步到服务器。", 24, 370, 12, s.OnSurfaceVariant, false, w-48)
	if len(m.accounts) != 0 {
		Button(p, "返回邮箱账户", 24, h-62, 135, 38, "返回邮箱账户", "", true, !m.working, func() {
			m.clearForm()
			m.adding, m.status = false, ""
			a.Refresh()
		})
	}
	Button(p, "连接邮箱", w-159, h-62, 135, 38, "连接邮箱", "", false, !m.working, a.connectMail)
}

func (a *App) mailAccountPicker() {
	m, p := &a.mail, &a.Palette
	s := &p.Scheme
	const w = mailDialogWidth
	Label("新邮件上岛", 24, 60, 13, s.OnSurface, false, 80)
	t := theme60(p)
	notify := !a.mailNotifyMuted.Load()
	toggle60(&t, 106, 56, notify, func() { a.setMailNotifyMuted(notify) }).Label("新邮件上岛").AccessSelected(notify)
	codes := a.settings()["VerificationCodeEnabled"] != false
	Label("验证码上岛", 176, 60, 13, s.OnSurface, false, 80)
	toggle60(&t, 258, 56, codes, func() { a.pushNative("VerificationCodeEnabled", !codes) }).Label("验证码上岛").AccessSelected(codes)
	Button(p, "返回收件箱", 24, 84, 120, 36, "返回收件箱", "", true, true, func() {
		m.selectAccount(m.activeID)
		a.mailOpen = a.mailOpen && a.Page != PageMail60
		a.Refresh()
	})
	Button(p, "添加邮箱", w-144, 84, 120, 36, "添加邮箱", "", false, len(m.accounts) < mailbox.MaxAccounts, func() {
		m.clearForm()
		m.adding, m.status = true, ""
		a.Refresh()
	})
	for i, start := 0, m.accountPage*mailPageSize; start+i < len(m.accounts) && i < mailPageSize; i++ {
		entry := m.accounts[start+i]
		address := entry.account.Address
		y := float32(139 + i*49)
		Button(p, "切换至 "+address, 24, y, w-48, 38, "", "", true, true, func() {
			m.selectAccount(entry.account.ID())
			m.filterTab, m.searchQuery = entry.filter, entry.text
			a.mailOpen = a.mailOpen && a.Page != PageMail60
			a.Refresh()
		}).Tooltip(address)
		Label(address, 40, y+10, 14, s.OnSurface, true, w-162).IgnoreInput(true)
		if entry == m.active() {
			Label("当前账户", w-101, y+11, 12, s.OnSurfaceVariant, false, 66).IgnoreInput(true)
		}
	}
	a.mailPageButtons("账户", m.accountPage, len(m.accounts), func(page int) { m.accountPage = page })
	if entry := m.active(); a.Page == PageMail60 && entry != nil {
		if m.confirming {
			Label("将移除 "+entry.account.Address+" 的本机凭据，邮件不受影响。", 24, 425, 12, s.OnSurfaceVariant, false, w-48)
		}
		a.mailRemoveActions(entry)
	}
}

func (a *App) mailPageButtons(kind string, page, count int, setPage func(int)) {
	if page > 0 {
		Button(&a.Palette, "上一页"+kind, 24, 393, 86, 32, "上一页", "", true, true, func() { setPage(page - 1); a.Refresh() })
	}
	if (page+1)*mailPageSize < count {
		Button(&a.Palette, "下一页"+kind, 119, 393, 86, 32, "下一页", "", true, true, func() { setPage(page + 1); a.Refresh() })
	}
}

func (a *App) mailInbox(entry *mailAccountState) {
	m, p := &a.mail, &a.Palette
	s := &p.Scheme
	const w = mailDialogWidth
	if m.read != nil {
		read := m.read
		Button(p, "返回收件箱", 24, 86, 120, 36, "返回收件箱", "", true, true, func() { m.closeRead(); a.Refresh() })
		Label(entry.account.Address, 24, 60, 12, s.OnSurfaceVariant, false, w-48)
		Label(mailSubject(read.message), 24, 140, 17, s.OnSurface, true, w-48)
		Label(read.message.From, 24, 168, 12, s.OnSurfaceVariant, false, w-48)
		// Plain text only; HTML never runs and remote images are never loaded.
		if read.preview == nil {
			Label(read.status, 24, 205, 13, s.OnSurfaceVariant, false, w-48)
		} else if !read.preview.Read(func(raw []byte) {
			runes := []rune(string(raw))
			defer clear(runes)
			for i, y := 0, float32(205); i < len(runes) && y < 450; y += 22 {
				n := min(i+42, len(runes))
				Label(strings.TrimSpace(string(runes[i:n])), 24, y, 13, s.OnSurface, false, w-48)
				i = n
			}
		}) {
			Label("暂时无法解密预览，请返回收件箱后重试。", 24, 205, 13, s.OnSurfaceVariant, false, w-48)
		}
		return
	}
	status := entry.status
	if m.confirming {
		status = "移除后将停止此账户的验证码检测，并删除本机凭据。"
	}
	if m.status != "" {
		status = m.status
	}
	Label(status, 24, 60, 12, s.OnSurfaceVariant, false, w-48)
	Label(entry.account.Address, 24, 94, 14, s.OnSurface, true, w-302).Tooltip(entry.account.Address)
	Button(p, "邮箱账户", w-272, 84, 114, 36, "邮箱账户", "", true, !m.confirming, func() { m.managing = true; a.Refresh() })
	Button(p, "刷新收件箱", w-146, 84, 122, 36, "刷新收件箱", "", true, !m.confirming, func() {
		select {
		case entry.refresh <- struct{}{}:
		default:
		}
	})
	if len(entry.messages) == 0 && entry.loaded {
		Label("暂时没有最近邮件。", 24, 148, 14, s.OnSurfaceVariant, false, w-48)
	}
	for i, start := 0, entry.page*mailPageSize; start+i < len(entry.messages) && i < mailPageSize; i++ {
		msg := entry.messages[start+i]
		y := float32(139 + i*49)
		subject := mailSubject(msg)
		Button(p, "查看邮件 "+subject, 24, y, w-164, 38, "", "", true, !m.confirming, func() { a.readMail(entry, msg); a.Refresh() })
		Label(subject, 40, y+10, 14, s.OnSurface, false, w-196).IgnoreInput(true)
		Label(msg.Date.Local().Format("01-02 15:04"), w-126, y+11, 12, s.OnSurfaceVariant, false, 103)
	}
	if !m.confirming {
		a.mailPageButtons("邮件", entry.page, len(entry.messages), func(page int) { entry.page = page })
	}
	a.mailRemoveActions(entry)
}

func mailSubject(msg mailbox.Message) string {
	if msg.Subject == "" {
		return "（无主题）"
	}
	return msg.Subject
}

func (a *App) mailRemoveActions(entry *mailAccountState) {
	m, p := &a.mail, &a.Palette
	const x, y = 24, mailDialogHeight - 49
	if m.unreadable && m.status != "" {
		Label(m.status, x, 94, 12, p.Scheme.OnSurfaceVariant, false, mailDialogWidth-48)
	}
	if m.confirming {
		Button(p, "取消移除", x, y, 102, 32, "取消", "", true, true, func() { m.confirming, m.status = false, ""; a.Refresh() })
		Button(p, "确认删除本机邮箱凭据", x+114, y, 136, 32, "确认移除", "", false, true, func() { a.removeMail(entry); a.Refresh() })
		return
	}
	label := "移除此邮箱"
	if entry == nil {
		label = "清除本机邮箱凭据"
	}
	Button(p, label, x, y, 172, 32, label, "", true, true, func() {
		m.confirming = true
		if entry == nil {
			m.status = "确认后会删除所有无法读取的本机邮箱凭据。"
		}
		a.Refresh()
	})
}
