package ui

import (
	"dotisle/settings/mailbox"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
	"strings"
)

func (a *App) mailPluginRow(c *ui.Context, x, y, w float32) float32 {
	const height = 102
	if y+height < a.scrollY() || y > a.scrollY()+float32(clipH) {
		return y + height + 12
	}
	t := theme60(&a.Palette)
	card60(c, &t, x, y, w, height, themes.RadiusCard60)
	heading60(c, "邮箱", x+22, y+16, 18, t.text, w-160)
	label60(c, "管理多个邮箱 · 验证码可在灵动岛复制", x+22, y+52, 12, t.secondary, 400, w-168)
	Button60(c, &t, "打开邮箱", x+w-131, y+29, 108, 38, "打开邮箱", "", 1, true, func() { a.mailOpen = true; a.Refresh() })
	return y + height + 12
}

const mailDialogWidth, mailDialogHeight float32 = 620, 489

func (a *App) mailDialog(c *ui.Context) {
	m, p := &a.mail, &a.Palette
	t := theme60(p)
	open := true
	winW, winH := c.Size()
	dw := min(mailDialogWidth, max(float32(360), winW-32))
	dh := min(mailDialogHeight, max(float32(320), winH-32))
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, .42))
		panel.Width(dw).Height(dh)
		modalSurface60(&panel, &t)
		modalMotion60(c, &t, &backdrop, &panel)
		panel.Children(func() {
			title := "邮箱"
			switch {
			case m.managing && !m.adding:
				title = "邮箱账户"
			case m.adding || m.active() == nil && !m.unreadable:
				title = "添加邮箱"
			}
			heading60(c, title, 24, 22, 21, t.text, dw-110)
			iconButton60(c, &t, "关闭邮箱", dw-67, 14, 44, 44, "close", false, !m.working, func() { open = false })
			switch {
			case m.unreadable:
				label60(c, "本机邮箱凭据不可读取，未改动原文件。", 24, 60, 12, t.secondary, 400, dw-48)
				a.mailRemoveActions(c, nil, dw, dh)
			case m.adding || m.active() == nil:
				a.mailAddForm(c, dw, dh)
			case m.managing:
				a.mailAccountPicker(c, dw)
			default:
				a.mailInbox(c, m.active(), dw, dh)
			}
		})
	})
	if !open && !m.working {
		a.closeMailDialog()
	}
}

func (a *App) mailAddForm(c *ui.Context, w, h float32) {
	m, p := &a.mail, &a.Palette
	t := theme60(p)
	const formTop, gap = 96, 12
	status := m.status
	if status == "" {
		status = "请在邮箱网站开启 IMAP，并生成专用授权码。"
	}
	label60(c, status, 24, 60, 12, t.secondary, 400, w-48)
	a.dialogFieldInput(c, p, 24, formTop, w-48, "邮箱地址", &m.address, 254, false, m.working)
	a.dialogFieldInput(c, p, 24, formTop+dialogFieldHeight+gap, w-48, "IMAP 域名 · QQ / 163 / 126 可留空", &m.server, 253, false, m.working)
	a.dialogFieldInput(c, p, 24, formTop+2*(dialogFieldHeight+gap), w-48, "IMAP 授权码", &m.secret, 256, true, m.working)
	label60(c, "只读收件箱，授权码用 Windows 用户级加密保存。", 24, 344, 12, t.secondary, 400, w-48)
	label60(c, "正文只加密暂存，不落盘、不标已读；只检查新邮件验证码。", 24, 370, 12, t.secondary, 400, w-48)
	if len(m.accounts) != 0 {
		Button60(c, &t, "返回邮箱账户", 24, h-62, 135, 38, "返回邮箱账户", "", 1, !m.working, func() {
			m.clearForm()
			m.adding, m.status = false, ""
			a.Refresh()
		})
	}
	Button60(c, &t, "连接邮箱", w-159, h-62, 135, 38, "连接邮箱", "", 0, !m.working, a.connectMail)
}

func (a *App) mailAccountPicker(c *ui.Context, w float32) {
	m, p := &a.mail, &a.Palette
	t := theme60(p)
	label60(c, "每个邮箱独立收信和检测新验证码。", 24, 60, 12, t.secondary, 400, w-48)
	Button60(c, &t, "返回收件箱", 24, 84, 120, 36, "返回收件箱", "", 1, true, func() { m.selectAccount(m.activeID); a.Refresh() })
	Button60(c, &t, "添加邮箱", w-144, 84, 120, 36, "添加邮箱", "", 0, len(m.accounts) < mailbox.MaxAccounts, func() {
		m.clearForm()
		m.adding, m.status = true, ""
		a.Refresh()
	})
	for i, start := 0, m.accountPage*mailPageSize; start+i < len(m.accounts) && i < mailPageSize; i++ {
		entry := m.accounts[start+i]
		address := entry.account.Address
		y := float32(139 + i*49)
		Button60(c, &t, "切换至 "+address, 24, y, w-48, 38, "", "", 3, true, func() { m.selectAccount(entry.account.ID()); a.Refresh() }).
			Label("切换至 " + address).Tooltip(address)
		label60(c, address, 40, y+10, 14, t.text, 500, w-162).IgnoreInput(true)
		if entry == m.active() {
			label60(c, "当前账户", w-101, y+11, 12, t.secondary, 400, 66).IgnoreInput(true)
		}
	}
	a.mailPageButtons(c, "账户", m.accountPage, len(m.accounts), func(page int) { m.accountPage = page })
}

func (a *App) mailPageButtons(c *ui.Context, kind string, page, count int, setPage func(int)) {
	t := theme60(&a.Palette)
	if page > 0 {
		Button60(c, &t, "上一页"+kind, 24, 393, 86, 32, "上一页", "", 1, true, func() { setPage(page - 1); a.Refresh() }).Label("上一页" + kind)
	}
	if (page+1)*mailPageSize < count {
		Button60(c, &t, "下一页"+kind, 119, 393, 86, 32, "下一页", "", 1, true, func() { setPage(page + 1); a.Refresh() }).Label("下一页" + kind)
	}
}

func (a *App) mailInbox(c *ui.Context, entry *mailAccountState, w, h float32) {
	m, p := &a.mail, &a.Palette
	t := theme60(p)
	if m.read != nil {
		read := m.read
		Button60(c, &t, "返回收件箱", 24, 86, 120, 36, "返回收件箱", "", 1, true, func() { m.closeRead(); a.Refresh() })
		label60(c, entry.account.Address, 24, 60, 12, t.secondary, 400, w-48)
		heading60(c, mailSubject(read.message), 24, 140, 17, t.text, w-48)
		label60(c, read.message.From, 24, 168, 12, t.secondary, 400, w-48)
		// Plain text only; HTML never runs and remote images are never loaded.
		if read.preview == nil {
			label60(c, read.status, 24, 205, 13, t.secondary, 400, w-48)
		} else if !read.preview.Read(func(raw []byte) {
			runes := []rune(string(raw))
			defer clear(runes)
			const previewTop, previewBottom float32 = 205, 24
			previewW := w - 48
			previewH := h - previewTop - previewBottom
			ui.Scroll(c).Scrollbars(false).Key("mail-preview-body").Absolute().Left(24).Top(previewTop).Width(previewW).Height(previewH).
				TrackScroll(&read.scroll).Label("邮件正文预览").Children(func() {
				ui.Box(c).Width(previewW - 8).Gap(4).Children(func() {
					for i := 0; i < len(runes); {
						end := min(i+42, len(runes))
						next := end
						for j := i; j < end; j++ {
							if runes[j] == '\n' {
								end = j
								next = j + 1
								break
							}
						}
						line := strings.TrimSpace(string(runes[i:end]))
						ui.Text(c, line).Width(previewW - 8).Font(textFamily(line)).FontSize(13).FixedLineHeight(22).TextColor(Col(t.text))
						i = next
					}
				})
			})
		}) {
			label60(c, "暂时无法解密预览，请返回收件箱后重试。", 24, 205, 13, t.secondary, 400, w-48)
		}
		return
	}
	status := entry.status
	if entry.refreshing {
		status = "正在刷新收件箱…"
	}
	if m.confirming {
		status = "移除后将停止此账户的验证码检测，并删除本机凭据。"
	}
	if m.status != "" {
		status = m.status
	}
	statusColor := t.secondary
	if !m.confirming && m.status == "" && !entry.refreshing && entry.syncState == mailError {
		statusColor = t.red
	}
	label60(c, status, 24, 60, 12, statusColor, 400, w-48)
	label60(c, entry.account.Address, 24, 94, 14, t.text, 500, w-302).Tooltip(entry.account.Address)
	Button60(c, &t, "邮箱账户", w-272, 84, 114, 36, "邮箱账户", "", 1, !m.confirming, func() { m.managing = true; a.Refresh() })
	refreshText := "刷新收件箱"
	if entry.refreshing {
		refreshText = "刷新中…"
	}
	Button60(c, &t, "刷新收件箱", w-146, 84, 122, 36, refreshText, "", 1, !m.confirming && !entry.refreshing, func() {
		a.triggerMailRefresh(entry)
	}).Label("刷新收件箱")
	if len(entry.messages) == 0 && entry.loaded {
		label60(c, "暂时没有最近邮件。", 24, 148, 14, t.secondary, 400, w-48)
	}
	for i, start := 0, entry.page*mailPageSize; start+i < len(entry.messages) && i < mailPageSize; i++ {
		msg := entry.messages[start+i]
		y := float32(139 + i*49)
		subject := mailSubject(msg)
		Button60(c, &t, "查看邮件 "+subject, 24, y, w-164, 38, "", "", 3, !m.confirming, func() { a.readMail(entry, msg); a.Refresh() }).
			Label("查看邮件 " + subject)
		label60(c, subject, 40, y+10, 14, t.text, 400, w-196).IgnoreInput(true)
		label60(c, msg.Date.Local().Format("01-02 15:04"), w-126, y+11, 12, t.secondary, 400, 103)
	}
	if !m.confirming {
		a.mailPageButtons(c, "邮件", entry.page, len(entry.messages), func(page int) { entry.page = page })
	}
	a.mailRemoveActions(c, entry, w, h)
}

func mailSubject(msg mailbox.Message) string {
	if msg.Subject == "" {
		return "（无主题）"
	}
	return msg.Subject
}

func (a *App) mailRemoveActions(c *ui.Context, entry *mailAccountState, w, h float32) {
	m, p := &a.mail, &a.Palette
	t := theme60(p)
	const x = 24
	y := h - 49
	if m.unreadable && m.status != "" {
		label60(c, m.status, x, 94, 12, t.secondary, 400, w-48)
	}
	if m.confirming {
		Button60(c, &t, "取消移除", x, y, 102, 32, "取消", "", 1, true, func() { m.confirming, m.status = false, ""; a.Refresh() }).Label("取消移除")
		Button60(c, &t, "确认删除本机邮箱凭据", x+114, y, 136, 32, "确认移除", "", 0, true, func() { a.removeMail(entry); a.Refresh() }).Label("确认删除本机邮箱凭据")
		return
	}
	label := "移除此邮箱"
	if entry == nil {
		label = "清除本机邮箱凭据"
	}
	Button60(c, &t, label, x, y, 172, 32, label, "", 1, true, func() {
		m.confirming = true
		if entry == nil {
			m.status = "确认后会删除所有无法读取的本机邮箱凭据。"
		}
		a.Refresh()
	})
}
