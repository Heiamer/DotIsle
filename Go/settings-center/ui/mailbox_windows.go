package ui

import (
	"dotisle/settings/i18n"
	"dotisle/settings/mailbox"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"strings"
)

func (a *App) mailPluginRow(x, y, w float32) float32 {
	const height = 102
	if y+height < a.scrollY() || y > a.scrollY()+float32(clipH) {
		return y + height + 12
	}
	p, s := &a.Palette, &a.Palette.Scheme
	appleWidgetSurface(p, overviewRect{"", x, y, w, height})
	Label(tr(i18n.KeyUiMailboxWindows9ed627bc), x+22, y+16, 18, s.OnSurface, true, w-160)
	Label(tr(i18n.KeyUiMailboxWindowsFa87d39e), x+22, y+52, 12, s.OnSurfaceVariant, false, w-168)
	Button(p, tr(i18n.KeyUiMailboxWindows54ca8b06), x+w-131, y+29, 108, 38, tr(i18n.KeyUiMailboxWindows54ca8b06), "", true, true, func() { a.mailOpen = true; a.Refresh() })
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
			title := tr(i18n.KeyUiMailboxWindows9ed627bc)
			switch {
			case m.managing && !m.adding:
				title = tr(i18n.KeyUiMailboxWindowsE6fafc38)
			case m.adding || m.active() == nil && !m.unreadable:
				title = tr(i18n.KeyUiCoui2014ac719f)
			}
			Label(title, 24, 22, 21, s.OnSurface, true, mailDialogWidth-110)
			IconButton(p, tr(i18n.KeyUiMailboxWindows3423f5b1), mailDialogWidth-67, 14, 44, 44, "close", false, !m.working, dismiss)
			switch {
			case m.unreadable:
				Label(tr(i18n.KeyUiMailboxWindows51ee0329), 24, 60, 12, s.OnSurfaceVariant, false, mailDialogWidth-48)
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
		status = tr(i18n.KeyUiMailboxWindows5a559418)
	}
	Label(status, 24, 60, 12, s.OnSurfaceVariant, false, w-48)
	a.dialogFieldInput(p, 24, formTop, w-48, tr(i18n.KeyUiMailboxWindowsB13ddae6), &m.address, 254, false, m.working)
	a.dialogFieldInput(p, 24, formTop+dialogFieldHeight+gap, w-48, tr(i18n.KeyUiMailboxWindowsF4b6ddae), &m.server, 253, false, m.working)
	a.dialogFieldInput(p, 24, formTop+2*(dialogFieldHeight+gap), w-48, tr(i18n.KeyUiMailboxWindows8398b25c), &m.secret, 256, true, m.working)
	Label(tr(i18n.KeyUiMailboxWindows587921f9), 24, 344, 12, s.OnSurfaceVariant, false, w-48)
	Label(tr(i18n.KeyUiMailboxWindows5a4fb0eb), 24, 370, 12, s.OnSurfaceVariant, false, w-48)
	if len(m.accounts) != 0 {
		Button(p, tr(i18n.KeyUiMailboxWindows05700811), 24, h-62, 135, 38, tr(i18n.KeyUiMailboxWindows05700811), "", true, !m.working, func() {
			m.clearForm()
			m.adding, m.status = false, ""
			a.Refresh()
		})
	}
	Button(p, tr(i18n.KeyUiMailboxWindows86a83907), w-159, h-62, 135, 38, tr(i18n.KeyUiMailboxWindows86a83907), "", false, !m.working, a.connectMail)
}

func (a *App) mailAccountPicker() {
	m, p := &a.mail, &a.Palette
	s := &p.Scheme
	const w = mailDialogWidth
	Label(tr(i18n.KeyUiMailboxWindows175db37b), 24, 60, 12, s.OnSurfaceVariant, false, w-48)
	Button(p, tr(i18n.KeyUiMailboxWindowsDdcf44aa), 24, 84, 120, 36, tr(i18n.KeyUiMailboxWindowsDdcf44aa), "", true, true, func() { m.selectAccount(m.activeID); a.Refresh() })
	Button(p, tr(i18n.KeyUiCoui2014ac719f), w-144, 84, 120, 36, tr(i18n.KeyUiCoui2014ac719f), "", false, len(m.accounts) < mailbox.MaxAccounts, func() {
		m.clearForm()
		m.adding, m.status = true, ""
		a.Refresh()
	})
	for i, start := 0, m.accountPage*mailPageSize; start+i < len(m.accounts) && i < mailPageSize; i++ {
		entry := m.accounts[start+i]
		address := entry.account.Address
		y := float32(139 + i*49)
		Button(p, tr(i18n.KeyUiMailboxWindows3dc8777a)+address, 24, y, w-48, 38, "", "", true, true, func() { m.selectAccount(entry.account.ID()); a.Refresh() }).Tooltip(address)
		Label(address, 40, y+10, 14, s.OnSurface, true, w-162).IgnoreInput(true)
		if entry == m.active() {
			Label(tr(i18n.KeyUiMailboxWindows6370fcc8), w-101, y+11, 12, s.OnSurfaceVariant, false, 66).IgnoreInput(true)
		}
	}
	a.mailPageButtons(tr(i18n.KeyUiMailboxWindowsC3d92b20), m.accountPage, len(m.accounts), func(page int) { m.accountPage = page })
}

func (a *App) mailPageButtons(kind string, page, count int, setPage func(int)) {
	if page > 0 {
		Button(&a.Palette, tr(i18n.KeyUiExtensions20B41561d8)+kind, 24, 393, 86, 32, tr(i18n.KeyUiExtensions20B41561d8), "", true, true, func() { setPage(page - 1); a.Refresh() })
	}
	if (page+1)*mailPageSize < count {
		Button(&a.Palette, tr(i18n.KeyUiExtensions2067a246a3)+kind, 119, 393, 86, 32, tr(i18n.KeyUiExtensions2067a246a3), "", true, true, func() { setPage(page + 1); a.Refresh() })
	}
}

func (a *App) mailInbox(entry *mailAccountState) {
	m, p := &a.mail, &a.Palette
	s := &p.Scheme
	const w = mailDialogWidth
	if m.read != nil {
		read := m.read
		Button(p, tr(i18n.KeyUiMailboxWindowsDdcf44aa), 24, 86, 120, 36, tr(i18n.KeyUiMailboxWindowsDdcf44aa), "", true, true, func() { m.closeRead(); a.Refresh() })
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
			Label(tr(i18n.KeyUiMailboxWindows3016c0f7), 24, 205, 13, s.OnSurfaceVariant, false, w-48)
		}
		return
	}
	status := entry.status
	if m.confirming {
		status = tr(i18n.KeyUiMailboxWindowsE898b689)
	}
	if m.status != "" {
		status = m.status
	}
	Label(status, 24, 60, 12, s.OnSurfaceVariant, false, w-48)
	Label(entry.account.Address, 24, 94, 14, s.OnSurface, true, w-302).Tooltip(entry.account.Address)
	Button(p, tr(i18n.KeyUiMailboxWindowsE6fafc38), w-272, 84, 114, 36, tr(i18n.KeyUiMailboxWindowsE6fafc38), "", true, !m.confirming, func() { m.managing = true; a.Refresh() })
	Button(p, tr(i18n.KeyUiMailboxWindows9e7d405a), w-146, 84, 122, 36, tr(i18n.KeyUiMailboxWindows9e7d405a), "", true, !m.confirming, func() {
		select {
		case entry.refresh <- struct{}{}:
		default:
		}
	})
	if len(entry.messages) == 0 && entry.loaded {
		Label(tr(i18n.KeyUiMailboxWindowsC70334cd), 24, 148, 14, s.OnSurfaceVariant, false, w-48)
	}
	for i, start := 0, entry.page*mailPageSize; start+i < len(entry.messages) && i < mailPageSize; i++ {
		msg := entry.messages[start+i]
		y := float32(139 + i*49)
		subject := mailSubject(msg)
		Button(p, tr(i18n.KeyUiExtensions2009e8c306)+subject, 24, y, w-164, 38, "", "", true, !m.confirming, func() { a.readMail(entry, msg); a.Refresh() })
		Label(subject, 40, y+10, 14, s.OnSurface, false, w-196).IgnoreInput(true)
		Label(msg.Date.Local().Format("01-02 15:04"), w-126, y+11, 12, s.OnSurfaceVariant, false, 103)
	}
	if !m.confirming {
		a.mailPageButtons(tr(i18n.KeyUiMailboxWindows1c8e4641), entry.page, len(entry.messages), func(page int) { entry.page = page })
	}
	a.mailRemoveActions(entry)
}

func mailSubject(msg mailbox.Message) string {
	if msg.Subject == "" {
		return tr(i18n.KeyUiMailboxWindowsF2495d9f)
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
		Button(p, tr(i18n.KeyUiMailboxWindowsF1699ebf), x, y, 102, 32, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, func() { m.confirming, m.status = false, ""; a.Refresh() })
		Button(p, tr(i18n.KeyUiMailboxWindows06ccf7f9), x+114, y, 136, 32, tr(i18n.KeyUiMailboxWindows050ff5c7), "", false, true, func() { a.removeMail(entry); a.Refresh() })
		return
	}
	label := tr(i18n.KeyUiMailboxWindows1c1c39e0)
	if entry == nil {
		label = tr(i18n.KeyUiMailboxWindows32e43d3a)
	}
	Button(p, label, x, y, 172, 32, label, "", true, true, func() {
		m.confirming = true
		if entry == nil {
			m.status = tr(i18n.KeyUiMailboxWindowsCc53fe26)
		}
		a.Refresh()
	})
}
