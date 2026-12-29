// DotIsle 2.0 × COUI 17 扩展功能页重做：
// 1. 邮箱验证（mail20Page）：桌面双栏，左侧一键服务商/已连账户，右侧近期邮件与只读安全说明，告别反人类配置。
// 2. 健康提醒（health20Page）：将「喝水提醒」与「久坐提醒」彻底合并为桌面 50%/50% 黄金双栏大卡，一屏全览。
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strconv"
	"strings"

	"dotisle/settings/mailbox"
	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// ---------------------------------------------------------------------------
// 智能邮箱工作台 2.0（PageMail60）：未读收件箱速览 + 4 维智能筛选 + 一键已读/星标 + 新邮件与验证码双上岛

func (a *App) mail20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	m := &a.mail
	otpEnabled := a.settings()["VerificationCodeEnabled"] != false
	notifyNewOn := !a.mailNotifyMuted.Load()
	const gap float32 = 16
	cursor := y

	// Separate the account summary from the two independent island alerts.
	heading60(tr(i18n.KeyUiExtensions20346db5e4), x, cursor+4, 18, t.text, 128)
	chip60(&t, tr(i18n.KeyUiExtensions20Ea3a0f99), x+132, cursor+5, 98, 22, t.blue, false)
	summary := fmt.Sprintf(tr(i18n.KeyUiExtensions209395b9f7), len(m.accounts), m.totalUnread(), len(m.codes))
	if len(m.accounts) == 0 {
		summary = tr(i18n.KeyUiExtensions2048414379)
	}
	label60(summary, x, cursor+37, 13, t.secondary, 400, w-16)
	left, top := x+w-330, cursor+14
	if w < 652 {
		left, top = x, cursor+70
		cursor += 54
	}
	label60(tr(i18n.KeyUiExtensions20764d2965), left, top+2, 14, t.text, 500, 86)
	toggle60(&t, left+88, top, notifyNewOn, func() {
		a.mailNotifyMuted.Store(notifyNewOn)
		if notifyNewOn {
			a.pushToast(tr(i18n.KeyUiExtensions2014fe7a4b))
		} else {
			a.pushToast(tr(i18n.KeyUiExtensions207d98aaf1))
		}
		a.Refresh()
	}).Label(tr(i18n.KeyUiExtensions20764d2965)).AccessSelected(notifyNewOn)
	label60(tr(i18n.KeyUiExtensions20464e2a9b), left+176, top+2, 14, t.text, 500, 86)
	toggle60(&t, left+268, top, otpEnabled, func() {
		a.pushNative("VerificationCodeEnabled", !otpEnabled)
	}).Label(tr(i18n.KeyUiExtensions20464e2a9b)).AccessSelected(otpEnabled)
	cursor += 76

	// 2. 已接入邮箱时，展示多邮箱快速切换条 + 网页直达 + 全部刷新
	if len(m.accounts) > 0 {
		cursor = a.mailAccountBar20(&t, m, x, cursor, w) + gap
	}

	// 3. 主工作台桌面双栏
	if len(m.accounts) == 0 {
		const introH float32 = 388
		if w >= 780 {
			leftW := (w - gap) * .48
			left := a.mailAccountsCard20(&t, m, x, cursor, leftW)
			right := a.mailShowcaseOrCodesCard20(&t, m, x+leftW+gap, cursor, w-gap-leftW, introH)
			cursor = max(left, right) + gap
		} else {
			cursor = a.mailAccountsCard20(&t, m, x, cursor, w) + gap
			cursor = a.mailShowcaseOrCodesCard20(&t, m, x, cursor, w, introH) + gap
		}
	} else {
		const boardH float32 = 456
		if w >= 820 {
			leftW := (w - gap) * 0.52
			rightW := w - gap - leftW
			hL := a.mailInboxCard20(&t, m, x, cursor, leftW, boardH)
			hR := a.mailDetailOrCodesCard20(&t, m, x+leftW+gap, cursor, rightW, boardH)
			cursor = max(hL, hR) + gap
		} else {
			cursor = a.mailInboxCard20(&t, m, x, cursor, w, boardH) + gap
			cursor = a.mailDetailOrCodesCard20(&t, m, x, cursor, w, 400) + gap
		}
	}

	// 4. 底部整宽 3 步配置与安全说明（简明短句，零省略号截断）
	cursor = a.mailGuideFooter20(&t, x, cursor, w)
	return cursor
}

// mailAccountBar20 渲染多邮箱切换胶囊条与快捷动作（刷新 / 网页版 / 管理）。
func (a *App) mailAccountBar20(t *tokens60, m *mailState, x, y, w float32) float32 {
	const h float32 = 54
	card60(t, x, y, w, h, themes.RadiusCard60)

	cx := x + 14
	rightLimit := x + w - 254
	for _, entry := range m.accounts {
		active := m.active() == entry
		title := entry.account.Address
		if entry.unreadCount > 0 {
			title = fmt.Sprintf("%s (%d)", title, entry.unreadCount)
		}
		bw := min(float32(210), max(float32(116), float32(len([]rune(title))*8+26)))
		if cx+bw > rightLimit {
			break
		}
		kind := ButtonKindInset
		if active {
			kind = ButtonKindChipOn
		}
		id := entry.account.ID()
		Button60(t, tr(i18n.KeyUiExtensions2000e05d51)+entry.account.Address, cx, y+11, bw, 32, title, "", kind, true, func() {
			m.selectAccount(id)
			a.Refresh()
		})
		cx += bw + 8
	}

	// 右侧快捷操作组：写邮件（主操作）+ 刷新 + 网页邮箱 + 管理账户
	rx := x + w - 14
	Button60(t, tr(i18n.KeyUiExtensions205b15d46f), rx-76, y+11, 76, 32, tr(i18n.KeyUiCoui207e0e3d0b), "", 1, true, func() {
		m.managing, m.adding, m.confirming = true, false, false
		a.mailOpen = true
		a.Refresh()
	}).Label(tr(i18n.KeyUiExtensions205b15d46f))
	rx -= 84
	if active := m.active(); active != nil {
		if webURL := mailbox.WebmailURL(active.account.Address); webURL != "" {
			Button60(t, tr(i18n.KeyUiExtensions20Ce3ebc29), rx-64, y+11, 64, 32, tr(i18n.KeyUiExtensions20624f3820), "", 1, true, func() {
				if err := quotaOpenLogin(webURL); err != nil {
					a.pushToast(err.Error())
				}
			})
			rx -= 72
		}
	}
	Button60(t, tr(i18n.KeyUiExtensions20E9d2825e), rx-58, y+11, 58, 32, tr(i18n.KeyUiExtensions2038108eaa), "", 1, true, func() {
		a.refreshAllMail()
		a.pushToast(tr(i18n.KeyUiExtensions20845e2a18))
	})
	rx -= 66
	Button60(t, tr(i18n.KeyUiExtensions20417fe2af), rx-82, y+11, 82, 32, tr(i18n.KeyUiExtensions20C4f5f7a1), "", ButtonKindPrimary, m.active() != nil, func() {
		m.openComposeNew()
		a.Refresh()
	}).Label(tr(i18n.KeyUiExtensions20417fe2af))
	return y + h
}

// mailInboxCard20 渲染左侧实时收件箱卡片：4 维智能筛选 + 未读蓝点 + 验证码/星标标识 + 点击即内联阅读。
func (a *App) mailInboxCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	card60(t, x, y, w, h, themes.RadiusCard60)
	active := m.active()
	if active == nil && len(m.accounts) > 0 {
		active = m.accounts[0]
		m.activeID = active.account.ID()
	}

	heading60(tr(i18n.KeyUiExtensions20Cd83e6e1), x+22, y+18, 16, t.text, 90)
	statusText := tr(i18n.KeyUiExtensions2065fe35c4)
	if active != nil && active.status != "" {
		statusText = active.status
	}
	rightLabel60(statusText, x+112, y+22, w-134, 12, t.secondary, false)

	// 4 维分段筛选：全部 / 未读 / 验证码 / 星标
	filters := []string{tr(i18n.KeyUiDesktopApple778fc8f9), tr(i18n.KeyUiExtensions201e230aa2), tr(i18n.KeyUiExtensions203e3d59a2), tr(i18n.KeyUiExtensions201801ad5a)}
	rule60(t, x+20, y+84, w-40)
	for i, label := range filters {
		i := i
		bw := min(float32(90), (w-32)/4)
		tabItem60(t, "mail-tab-"+strconv.Itoa(i), label, label, x+16+float32(i)*bw, y+46, bw, 38, m.filterTab == i, func() {
			m.filterTab = i
			if active != nil {
				active.page = 0
			}
		})
	}

	// 内嵌邮件实时搜索框（按发件人 / 主题过滤）
	searchY := y + 92
	searchBox := ui.Box().Style(s.Position(s.Absolute), s.Left(x+16), s.Top(searchY), s.Width(w-32), s.Height(32),
		s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t))
	searchBox.Children(func() {
		icon60("search", 10, 8, 15, t.muted).IgnoreInput(true)
		qSig := ui.NewSignal(m.searchQuery)
		ui.Effect(func() {
			if v := qSig.Get(); v != m.searchQuery {
				m.searchQuery = v
				if active != nil {
					active.page = 0
				}
				a.requestRebuild()
			}
		})
		ui.TextInputBase(qSig).Placeholder(tr(i18n.KeyUiExtensions20Cf593bd9)).
			Style(s.Position(s.Absolute), s.Left(30), s.Top(6), s.Width(max(80, w-68)), s.Height(18), s.FixedLineHeight(18),
				s.Font(UIFont), s.FontSize(12), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).
			Label(tr(i18n.KeyUiExtensions207d3577d2))
	})

	listTop := searchY + 38
	msgs := m.filteredMessages(active)
	if len(msgs) == 0 {
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(listTop), s.Width(w-40), s.Height(max(120, y+h-listTop-24)), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
		emptyTitle := tr(i18n.KeyUiExtensions2033655864)
		if strings.TrimSpace(m.searchQuery) != "" {
			emptyTitle = tr(i18n.KeyUiExtensions20D50e58d1) + strings.TrimSpace(m.searchQuery) + tr(i18n.KeyUiExtensions204a83c604)
		} else if active != nil && !active.loaded {
			emptyTitle = tr(i18n.KeyUiExtensions20F5cb854f)
		} else if m.filterTab == 1 {
			emptyTitle = tr(i18n.KeyUiExtensions20D2210627)
		} else if m.filterTab == 2 {
			emptyTitle = tr(i18n.KeyUiExtensions20E1642660)
		} else if m.filterTab == 3 {
			emptyTitle = tr(i18n.KeyUiExtensions204016bfd3)
		}
		centered60(emptyTitle, x+24, listTop+92, w-48, 24, 13.5, t.secondary, 500)
		return y + h
	}

	const rowH float32 = 56
	perPage := max(3, int((y+h-46-listTop)/rowH))
	totalPages := max(1, (len(msgs)+perPage-1)/perPage)
	page := 0
	if active != nil {
		if active.page >= totalPages {
			active.page = totalPages - 1
		}
		if active.page < 0 {
			active.page = 0
		}
		page = active.page
	}
	start := page * perPage
	end := min(len(msgs), start+perPage)
	for idx, msg := range msgs[start:end] {
		msg := msg
		ry := listTop + float32(idx)*rowH
		selected := !m.composing && m.read != nil && m.read.account == active && m.read.message.UID == msg.UID

		rowBtn := ui.ButtonBase().Key("mail-row-"+strconv.FormatUint(uint64(msg.UID), 10)).
			Style(s.Position(s.Absolute), s.Left(x+14), s.Top(ry), s.Width(w-28), s.Height(rowH-4), s.Radius(themes.RadiusInset60), s.Cursor(s.CursorPointer)).Label(tr(i18n.KeyUiExtensions2009e8c306) + mailSubject(msg))
		if selected {
			rowBtn.Style(s.Background(Col(t.rowActive)))
		} else {
			rowBtn.Style(s.Background(s.Transparent), s.Hover(s.Background(Col(t.inset))))
		}
		rowBtn.OnClick(func() {
			m.composing = false
			a.readMailInline(active, msg)
			a.Refresh()
		})
		rowBtn.Children(func() {
			if msg.Unread {
				ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top(14), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
			}
			if msg.Flagged {
				ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top(30), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.orange))).IgnoreInput(true)
			}
			weight := 400
			if msg.Unread {
				weight = 600
			}
			innerW := w - 28
			timeStr := ""
			if !msg.Date.IsZero() {
				timeStr = msg.Date.Local().Format("01-02 15:04")
			}
			label60(mailFromShort(msg.From), 26, 7, 13, t.text, weight, max(60, innerW-120)).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			rightLabel60(timeStr, innerW-92, 8, 82, 11, t.muted, false).IgnoreInput(true)

			subjMaxW := max(80, innerW-38)
			if isCodeLikeMessage(msg) {
				subjMaxW = max(60, innerW-92)
				chip60(t, tr(i18n.KeyUiExtensions203e3d59a2), innerW-62, 28, 52, 20, t.blue, false)
			}
			label60(mailSubject(msg), 26, 29, 12, t.secondary, 400, subjMaxW).Style(s.Overflow(s.Clip)).IgnoreInput(true)
		})
	}

	// 底部分页栏
	footY := y + h - 42
	label60(fmt.Sprintf(tr(i18n.KeyUiExtensions205bdac988), page+1, totalPages, len(msgs)), x+22, footY+6, 12, t.muted, 400, 180)
	if totalPages > 1 {
		Button60(t, tr(i18n.KeyUiExtensions20Abcf2085), x+w-146, footY, 60, 28, tr(i18n.KeyUiExtensions20B41561d8), "", 1, page > 0, func() {
			if active != nil && active.page > 0 {
				active.page--
			}
		})
		Button60(t, tr(i18n.KeyUiExtensions2014d47756), x+w-80, footY, 60, 28, tr(i18n.KeyUiExtensions2067a246a3), "", 1, page+1 < totalPages, func() {
			if active != nil && active.page+1 < totalPages {
				active.page++
			}
		})
	}
	return y + h
}

// mailDetailOrCodesCard20 渲染右栏：支持「写邮件/回复」「完整滚动正文阅读（含回复/已读/星标/删除/复制）」「验证码库」三态。
func (a *App) mailDetailOrCodesCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	if m.composing {
		return a.mailComposeCard20(t, m, x, y, w, h)
	}
	if m.read == nil {
		return a.mailCodesCard20(t, m, x, y, w, h)
	}
	read := m.read
	msg := read.message
	card60(t, x, y, w, h, themes.RadiusCard60)

	// 顶部完整客户端工具栏：回复 / 已读 / 星标 / 删除 / 验证码库
	seenLabel := tr(i18n.KeyUiExtensions20642ec8b5)
	nextSeen := true
	if !msg.Unread {
		seenLabel = tr(i18n.KeyUiExtensions201e230aa2)
		nextSeen = false
	}
	flagLabel := tr(i18n.KeyUiExtensions201801ad5a)
	nextFlag := true
	if msg.Flagged {
		flagLabel = tr(i18n.KeyUiExtensions208c64fd48)
		nextFlag = false
	}
	bx := x + 16
	Button60(t, tr(i18n.KeyUiExtensions2096293825), bx, y+15, 58, 30, tr(i18n.KeyIslandAiBadgeReply), "", ButtonKindPrimary, true, func() {
		m.openComposeReply(msg)
		a.Refresh()
	})
	bx += 64
	Button60(t, seenLabel, bx, y+15, 54, 30, seenLabel, "", ButtonKindInset, true, func() {
		a.toggleMailSeen(read.account, msg.UID, nextSeen)
	})
	bx += 60
	Button60(t, flagLabel, bx, y+15, 58, 30, flagLabel, "", ButtonKindInset, true, func() {
		a.toggleMailFlagged(read.account, msg.UID, nextFlag)
	})
	bx += 64
	if m.deleteConfirmUID == msg.UID {
		btn := Button60(t, tr(i18n.KeyUiExtensions20F83baf93), bx, y+15, 74, 30, tr(i18n.KeyUiExtensions203c06abe1), "", ButtonKindPrimary, true, func() {
			a.deleteMail(read.account, msg.UID)
		})
		btn.Style(s.Background(Col(t.red)))
	} else {
		Button60(t, tr(i18n.KeyUiExtensions204c862066), bx, y+15, 54, 30, tr(i18n.KeyUiExtensions203755f56f), "", ButtonKindInset, true, func() {
			m.deleteConfirmUID = msg.UID
			a.pushToast(tr(i18n.KeyUiExtensions2061ae416e))
			a.Refresh()
		})
	}
	Button60(t, tr(i18n.KeyUiExtensions20Aa26e409), x+w-88, y+15, 72, 30, tr(i18n.KeyUiExtensions20Ebce1b85), "", ButtonKindInset, true, func() {
		m.closeRead()
		a.Refresh()
	})

	rule60(t, x+18, y+54, w-36)

	// 邮件头信息 + 复制正文按钮
	heading60(mailSubject(msg), x+20, y+64, 15, t.text, w-106).Style(s.Overflow(s.Clip))
	if read.preview != nil {
		Button60(t, tr(i18n.KeyUiExtensions20D0bf088a), x+w-84, y+62, 66, 26, tr(i18n.KeyUiExtensions20Ecb629bb), "", ButtonKindInset, true, func() {
			var copied string
			read.preview.Read(func(raw []byte) { copied = string(raw) })
			if copied != "" && copyTextToClipboard(copied) {
				a.pushToast(tr(i18n.KeyUiExtensions20F89813a1))
			}
		})
	}
	metaLine := mailFromShort(msg.From)
	if !msg.Date.IsZero() {
		metaLine += " · " + msg.Date.Local().Format("2006-01-02 15:04")
	}
	label60(metaLine, x+20, y+90, 12, t.secondary, 400, w-40).Style(s.Overflow(s.Clip))

	bodyTop := y + 118
	if read.extractedCode != "" {
		codeVal := read.extractedCode
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+18), s.Top(bodyTop), s.Width(w-36), s.Height(42), s.Radius(themes.RadiusInset60), s.Background(Col(t.rowActive))).IgnoreInput(true)
		label60(tr(i18n.KeyUiExtensions209d90ca98), x+32, bodyTop+12, 12, t.secondary, 500, 96)
		heading60(codeVal, x+124, bodyTop+9, 17, t.blue, 120)
		Button60(t, tr(i18n.KeyUiExtensions20988e446d), x+w-96, bodyTop+6, 70, 30, tr(i18n.KeyIslandOsdCopied), "", ButtonKindPrimary, true, func() {
			if copyTextToClipboard(codeVal) {
				a.pushToast(tr(i18n.KeyUiExtensions203ccdfabd) + codeVal)
			}
		})
		bodyTop += 50
	}

	// 可滚动多段落正文全文阅读框
	bodyH := max(float32(140), y+h-18-bodyTop)
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+18), s.Top(bodyTop), s.Width(w-36), s.Height(bodyH), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	if read.status != "" {
		centered60(read.status, x+28, bodyTop+bodyH/2-12, w-56, 24, 13, t.secondary, 500)
	} else if read.preview != nil {
		var wrappedLines []string
		ok := read.preview.Read(func(raw []byte) {
			charsPerLine := max(18, int((w-72)/12.5))
			for _, para := range strings.Split(string(raw), "\n") {
				para = strings.TrimSpace(para)
				if para == "" {
					wrappedLines = append(wrappedLines, "")
					continue
				}
				runes := []rune(para)
				for i := 0; i < len(runes); i += charsPerLine {
					n := min(i+charsPerLine, len(runes))
					wrappedLines = append(wrappedLines, string(runes[i:n]))
				}
			}
		})
		if !ok {
			centered60(tr(i18n.KeyUiExtensions201b1f98a1), x+28, bodyTop+bodyH/2-12, w-56, 24, 13, t.secondary, 500)
		} else {
			const lineStep float32 = 21
			contentH := max(bodyH-16, float32(len(wrappedLines))*lineStep+20)
			ui.ScrollView().Key("mail-body-scroll-"+strconv.FormatUint(uint64(msg.UID), 10)).Style(
				s.Position(s.Absolute), s.Left(x+22), s.Top(bodyTop+6), s.Width(w-44), s.Height(bodyH-12),
			).Children(func() {
				ui.Box().Style(s.Width(w-48), s.Height(contentH)).Children(func() {
					for idx, ln := range wrappedLines {
						if ln == "" {
							continue
						}
						label60(ln, 8, 8+float32(idx)*lineStep, 12.5, t.text, 400, w-64).Style(s.Overflow(s.Clip))
					}
				})
			})
		}
	}
	return y + h
}

// mailComposeCard20 渲染原生写信 / 回复工作台，支持 TLS SMTP 直接发信。
func (a *App) mailComposeCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	card60(t, x, y, w, h, themes.RadiusCard60)
	title := tr(i18n.KeyUiExtensions20417fe2af)
	if m.composeInReplyTo != "" {
		title = tr(i18n.KeyUiExtensions2096293825)
	}
	heading60(title, x+20, y+18, 16, t.text, 160)
	if active := m.active(); active != nil {
		rightLabel60(tr(i18n.KeyUiExtensions20763080a3)+active.account.Address, x+170, y+21, w-190, 11.5, t.secondary, false)
	}
	rule60(t, x+18, y+52, w-36)

	toSig := ui.NewSignal(m.composeTo)
	ui.Effect(func() { m.composeTo = toSig.Get() })
	label60(tr(i18n.KeyUiExtensions20529414cf), x+20, y+66, 12.5, t.secondary, 500, 56)
	toBox := ui.Box().Style(s.Position(s.Absolute), s.Left(x+76), s.Top(y+60), s.Width(w-96), s.Height(34),
		s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t))
	toBox.Children(func() {
		ui.TextInputBase(toSig).Placeholder("name@example.com").Disabled(m.sending).
			Style(s.Position(s.Absolute), s.Left(10), s.Top(7), s.Width(max(80, w-116)), s.Height(18), s.FixedLineHeight(18),
				s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).
			Label(tr(i18n.KeyUiExtensions20Df4c209c))
	})

	subjSig := ui.NewSignal(m.composeSubject)
	ui.Effect(func() { m.composeSubject = subjSig.Get() })
	label60(tr(i18n.KeyUiExtensions20E848ddd4), x+20, y+110, 12.5, t.secondary, 500, 56)
	subjBox := ui.Box().Style(s.Position(s.Absolute), s.Left(x+76), s.Top(y+104), s.Width(w-96), s.Height(34),
		s.Radius(themes.RadiusControl60), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t))
	subjBox.Children(func() {
		ui.TextInputBase(subjSig).Placeholder(tr(i18n.KeyUiExtensions205ce6c870)).Disabled(m.sending).
			Style(s.Position(s.Absolute), s.Left(10), s.Top(7), s.Width(max(80, w-116)), s.Height(18), s.FixedLineHeight(18),
				s.Font(UIFont), s.FontSize(12.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).
			Label(tr(i18n.KeyUiExtensions20546e8c5f))
	})

	bodyTop := y + 150
	bodyH := max(float32(140), y+h-62-bodyTop)
	bodySig := ui.NewSignal(m.composeBody)
	ui.Effect(func() { m.composeBody = bodySig.Get() })
	field := ui.TextArea(bodySig).Placeholder(tr(i18n.KeyUiExtensions202ec686c5)).
		Style(s.Position(s.Absolute), s.Left(x+20), s.Top(bodyTop), s.Width(w-40), s.Height(bodyH)).
		Label(tr(i18n.KeyUiExtensions20B50e32cc))
	fieldStyle(&field, &a.Palette)
	field.Disabled(m.sending)

	btnY := y + h - 46
	sendText := tr(i18n.KeyUiExtensions204a37ce16)
	if m.sending {
		sendText = tr(i18n.KeyUiExtensions20C1b89448)
	}
	Button60(t, tr(i18n.KeyUiExtensions20F4a2dbe3), x+20, btnY, 76, 32, tr(i18n.KeyUiBackupPanel4d0b4688), "", ButtonKindInset, !m.sending, func() {
		m.closeCompose()
		a.Refresh()
	})
	Button60(t, tr(i18n.KeyUiExtensions204a37ce16), x+w-116, btnY, 96, 32, sendText, "", ButtonKindPrimary, !m.sending, func() {
		a.sendComposedMail()
	})
	return y + h
}

// mailCodesCard20 渲染「已提取的验证码记录」核心大卡：大号蓝字验证码 + 来源主题 + 捕获时间 + 一键复制剪贴板。
func (a *App) mailCodesCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60(fmt.Sprintf(tr(i18n.KeyUiExtensions20D1fb2976), len(m.codes)), x+22, y+20, 16, t.text, 220)
	label60(tr(i18n.KeyUiExtensions20E9d76883), x+22, y+44, 12, t.secondary, 400, w-150).Style(s.Overflow(s.Clip))

	if len(m.codes) > 0 {
		Button60(t, tr(i18n.KeyUiExtensions20D0cafa60), x+w-96, y+18, 74, 30, tr(i18n.KeyCommonActionClear), "", 1, true, func() {
			m.codes = nil
			a.pushToast(tr(i18n.KeyUiExtensions2093eae42c))
		})
	}

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(m.codes) == 0 {
		rule60(t, x+20, y+78, w-40)
		mid := y + (h+78)/2
		for i := 0; i < 6; i++ {
			dx := x + w/2 - 99 + float32(i)*34
			ui.Box().Style(s.Position(s.Absolute), s.Left(dx), s.Top(mid-58), s.Width(28), s.Height(38), s.Radius(8), s.Background(Col(t.inset))).IgnoreInput(true)
			ui.Box().Style(s.Position(s.Absolute), s.Left(dx+11), s.Top(mid-42), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(t.muted))).IgnoreInput(true)
		}
		hint := tr(i18n.KeyUiExtensions200f8348d9)
		if len(m.accounts) > 0 {
			hint = tr(i18n.KeyUiExtensions209e741b5c)
		}
		centered60(tr(i18n.KeyUiExtensions206a7d3658), x+16, mid+4, w-32, 24, 16, t.text, 600)
		centered60(hint, x+16, mid+36, w-32, 22, 13, t.secondary, 400)
		return y + h
	}

	maxShow := min(int((h-84)/64), len(m.codes))
	if maxShow < 1 {
		maxShow = 1
	}
	const rowH float32 = 64
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i := 0; i < maxShow; i++ {
		rec := m.codes[i]
		ry := y + 74 + float32(i)*rowH
		if i > 0 {
			rule60(t, x+22, ry, w-44)
		}
		codeW := float32(108)
		// TODO(mygo 1.0): .Top(ry + 12) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.rowActive)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(ry+12), s.Width(codeW), s.Height(40), s.Radius(12), s.Background(Col(t.rowActive))).IgnoreInput(true)
		centeredWeight60(rec.Code, x+20, ry+12, codeW, 40, 18, t.blue, 600).IgnoreInput(true)

		subj := rec.Subject
		if subj == "" {
			subj = tr(i18n.KeyUiExtensions201cefe872)
		}
		metaX := x + 20 + codeW + 14
		metaW := max(80, w-20-codeW-14-96)
		label60(subj, metaX, ry+13, 13, t.text, 500, metaW).Style(s.Overflow(s.Clip))
		label60(rec.CapturedAt.Local().Format("15:04:05")+" · "+rec.Account, metaX, ry+34, 12, t.secondary, 400, metaW).Style(s.Overflow(s.Clip))

		codeVal := rec.Code
		Button60(t, tr(i18n.KeyUiExtensions2067de01fa)+codeVal, x+w-88, ry+16, 68, 32, tr(i18n.KeyIslandOsdCopied), "", 0, true, func() {
			if copyTextToClipboard(codeVal) {
				a.pushToast(tr(i18n.KeyUiExtensions203ccdfabd) + codeVal)
			} else {
				a.pushToast(tr(i18n.KeyUiExtensions20746a3b37) + codeVal)
			}
		})
	}
	return y + h
}

// mailShowcaseOrCodesCard20 在未接入邮箱且暂无验证码时展示 6.0 完整桌面级邮箱工作台能力概览，
// 替代旧版「仅验证码占位符」的单一界面；有验证码记录时仍优先展示验证码列表。
func (a *App) mailShowcaseOrCodesCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	if len(m.codes) > 0 {
		return a.mailCodesCard20(t, m, x, y, w, h)
	}
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60(tr(i18n.KeyUiExtensions20033c5f4c), x+22, y+20, 16, t.text, 180)
	chip60(t, "IMAP + TLS SMTP", x+w-134, y+20, 112, 22, t.blue, false)
	label60(tr(i18n.KeyUiExtensions2079e7f40f), x+22, y+44, 12, t.secondary, 400, w-44).Style(s.Overflow(s.Clip))
	rule60(t, x+20, y+74, w-40)

	features := [4]struct {
		icon, title, desc string
		tone              uint32
	}{
		{"message", tr(i18n.KeyUiExtensions20E78a4a73), tr(i18n.KeyUiExtensions20Aaef3840), t.blue},
		{"mail", tr(i18n.KeyUiExtensions20871498c2), tr(i18n.KeyUiExtensions200bca1d6f), t.green},
		{"edit", tr(i18n.KeyUiExtensions205a3b5387), tr(i18n.KeyUiExtensions205f9601a2), t.orange},
		{"bolt", tr(i18n.KeyUiExtensions207b95adfe), tr(i18n.KeyUiExtensions20Bf8d8935), t.focus},
	}
	const rowH float32 = 58
	for i, ft := range features {
		ry := y + 84 + float32(i)*rowH
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(x+18), s.Top(ry), s.Width(w-36), s.Height(rowH-6),
			s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)),
		).IgnoreInput(true)
		iconTile60(t, ft.icon, x+28, ry+8, 36, ft.tone)
		label60(ft.title, x+74, ry+8, 13.5, t.text, 600, w-110).Style(s.Overflow(s.Clip))
		label60(ft.desc, x+74, ry+28, 11.5, t.secondary, 400, w-110).Style(s.Overflow(s.Clip))
	}

	// 底部快捷动作条：一键开启邮箱配置
	footY := y + h - 46
	label60(tr(i18n.KeyUiExtensions208459168d), x+22, footY+8, 12, t.muted, 400, w-156).Style(s.Overflow(s.Clip))
	Button60(t, tr(i18n.KeyUiExtensions20641abfd4), x+w-124, footY, 104, 32, tr(i18n.KeyUiExtensions2056830b5c), "plus", ButtonKindPrimary, true, func() {
		m.clearForm()
		m.adding, m.managing, m.status = true, false, ""
		a.mailOpen = true
		a.Refresh()
	})
	return y + h
}

func (a *App) mailAccountsCard20(t *tokens60, m *mailState, x, y, w float32) float32 {
	const h float32 = 388
	card60(t, x, y, w, h, themes.RadiusCard60)

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(m.accounts) == 0 {
		heading60(tr(i18n.KeyUiExtensions20242e733c), x+22, y+20, 16, t.text, 180)
		label60(tr(i18n.KeyUiExtensions201dcfc228), x+22, y+44, 12, t.secondary, 400, w-138).Style(s.Overflow(s.Clip))
		Button60(t, tr(i18n.KeyUiExtensions20Bfe4bb90), x+w-116, y+18, 94, 30, tr(i18n.KeyUiExtensions2042767ab3), "", 1, true, func() {
			m.clearForm()
			m.adding, m.managing, m.status = true, false, ""
			a.mailOpen = true
			a.Refresh()
		}).Label(tr(i18n.KeyUiExtensions20Bfe4bb90))

		providers := [4]struct {
			name, domain, hint string
			dot                uint32
		}{
			{tr(i18n.KeyUiExtensions20F86708d8), "imap.qq.com", tr(i18n.KeyUiExtensions20B9947c8c), 0x0080FF},
			{tr(i18n.KeyUiExtensions20E069667f), "imap.163.com", tr(i18n.KeyUiExtensions20A56d92c6), 0xDB382C},
			{tr(i18n.KeyUiExtensions20F337756e), "outlook.office365.com", tr(i18n.KeyUiExtensions209cb0dd07), 0x00A1FF},
			{tr(i18n.KeyUiExtensions209022a1a7), "", tr(i18n.KeyUiExtensions20B974952b), 0x5A47FF},
		}
		pw := w - 28
		const ph float32 = 64
		for i, pv := range providers {
			pv := pv
			px, py := x+14, y+82+float32(i)*68
			if i != 0 {
				rule60(t, x+22, py-2, w-44)
			}
			box := ui.ButtonBase().Key("mail20-pv-"+strconv.Itoa(i)).Style(s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pw), s.Height(ph), s.Radius(themes.RadiusInset60), s.Hover(s.Background(Col(t.rowActive))), s.Cursor(s.CursorPointer)).Label(tr(i18n.KeyUiExtensions207f3f43ee) + pv.name)
			// TODO(mygo 1.0): this handler changes m.server, m.adding, m.managing, m.status, a.mailOpen, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
			box.OnClick(func() {
				m.clearForm()
				m.server = pv.domain
				m.adding, m.managing, m.status = true, false, ""
				a.mailOpen = true
				a.Refresh()
			})
			box.Children(func() {
				// TODO(mygo 1.0): .Background(Col(pv.dot)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(8), s.Top(14), s.Width(36), s.Height(36), s.Radius(10), s.Background(AlphaCol(pv.dot, .12))).IgnoreInput(true)
				icon60("mail", 16, 22, 20, pv.dot).IgnoreInput(true)
				heading60(pv.name, 58, 10, 14, t.text, pw-98).IgnoreInput(true)
				label60(pv.hint, 58, 34, 12, t.secondary, 400, pw-98).Style(s.Overflow(s.Clip)).IgnoreInput(true)
				icon60("chevron_right", pw-30, 24, 16, t.muted).IgnoreInput(true)
			})
		}
		return y + h
	}

	heading60(fmt.Sprintf(tr(i18n.KeyUiExtensions20F0685835), len(m.accounts)), x+22, y+20, 16, t.text, 200)
	if active := m.active(); active != nil {
		Button60(t, tr(i18n.KeyUiExtensions20A2ea4c67), x+w-108, y+18, 86, 30, tr(i18n.KeyUiExtensions20B914633a), "", 1, true, func() {
			select {
			case active.refresh <- struct{}{}:
			default:
			}
		})
	}
	const rowH float32 = 64
	maxAcc := min(4, len(m.accounts))
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i := 0; i < maxAcc; i++ {
		entry := m.accounts[i]
		ry := y + 66 + float32(i)*rowH
		if i > 0 {
			rule60(t, x+22, ry, w-44)
		}
		state := entry.status
		if state == "" {
			state = tr(i18n.KeyUiExtensions204aad28e4)
		}
		// TODO(mygo 1.0): .Top(ry + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.green)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(ry+24), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.green))).IgnoreInput(true)
		label60(entry.account.Address, x+38, ry+12, 14, t.text, 500, w-152).Style(s.Overflow(s.Clip))
		label60(state, x+38, ry+34, 12, t.secondary, 400, w-152).Style(s.Overflow(s.Clip))
		Button60(t, tr(i18n.KeyUiExtensions205e95de08)+entry.account.Address, x+w-104, ry+16, 82, 32, tr(i18n.KeyUiExtensions20Cd83e6e1), "", 1, true, func() {
			m.selectAccount(entry.account.ID())
			m.managing, m.adding = false, false
			a.mailOpen = true
			a.Refresh()
		})
	}
	return y + h
}

func (a *App) mailGuideFooter20(t *tokens60, x, y, w float32) float32 {
	h := float32(96)
	if w < 740 {
		h = 224
	}
	card60(t, x, y, w, h, themes.RadiusCard60)
	steps := [3]struct{ num, title, desc string }{
		{"1", tr(i18n.KeyUiExtensions2032aa1b87), tr(i18n.KeyUiExtensions20D972a302)},
		{"2", tr(i18n.KeyUiExtensions2027e5afaa), tr(i18n.KeyUiExtensions203598e085)},
		{"3", tr(i18n.KeyUiExtensions20C6409243), tr(i18n.KeyUiExtensions20634bdee5)},
	}
	const gap float32 = 16
	sw := (w - 44 - gap*2) / 3
	for i, st := range steps {
		if w < 740 {
			yy := y + 14 + float32(i)*68
			heading60(st.title, x+20, yy, 14, t.text, w-40)
			label60(st.desc, x+20, yy+26, 13, t.secondary, 400, w-40)
			continue
		}
		sx := x + 22 + float32(i)*(sw+gap)
		// TODO(mygo 1.0): .Left(sx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.rowActive)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(sx), s.Top(y+22), s.Width(24), s.Height(24), s.Radius(12), s.Background(Col(t.rowActive))).IgnoreInput(true)
		centered60(st.num, sx, y+22, 24, 24, 12, t.blue, 600).IgnoreInput(true)
		heading60(st.title, sx+32, y+23, 14, t.text, sw-36)
		label60(st.desc, sx, y+54, 12, t.secondary, 400, sw)
	}
	return y + h
}

// ---------------------------------------------------------------------------
// 健康提醒 2.0（合并喝水提醒 PageHydration60 与久坐提醒 PageSedentary60）

func (a *App) health20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	const gap float32 = 16
	if w >= 780 {
		colW := (w - gap) / 2
		hL := a.healthHydrationCard20(&t, x, y, colW)
		hR := a.healthSedentaryCard20(&t, x+colW+gap, y, colW)
		return max(hL, hR)
	}
	hL := a.healthHydrationCard20(&t, x, y, w)
	return a.healthSedentaryCard20(&t, x, hL+gap, w)
}

func (a *App) healthHydrationCard20(t *tokens60, x, y, w float32) float32 {
	const cardH float32 = 590
	card60(t, x, y, w, cardH, themes.RadiusCard60)

	val, supported := a.reminderPluginMap60("hydration")
	available := a.Connected && supported
	on := val["enabled"] == true

	stats, _ := a.State["hydrationToday"].(map[string]any)
	drank, _ := stateFloat(stats, "drankMl")
	goal, hasGoal := stateFloat(val, "goalMl")
	if !hasGoal || goal <= 0 {
		goal = 2000
	}
	serving, hasServ := stateFloat(val, "servingMl")
	if !hasServ || serving <= 0 {
		serving = 250
	}
	mins, hasMins := stateFloat(val, "minutes")
	if !hasMins || mins <= 0 {
		mins = 60
	}

	seedField := func(idx int, native int) *leafEditField {
		f := &a.reminderFields[idx]
		ns := strconv.Itoa(native)
		if !f.seeded || ns != f.lastNative {
			f.text, f.lastNative, f.seeded = ns, ns, true
		}
		return f
	}
	fMins := seedField(1, int(mins))
	fGoal := seedField(2, int(goal))
	fServ := seedField(3, int(serving))

	// 卡片头部：水滴徽章 + 标题 + 总开关
	// TODO(mygo 1.0): .Background(AlphaCol(t.water, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(y+20), s.Width(40), s.Height(40), s.Radius(themes.RadiusInset60), s.Background(AlphaCol(t.water, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("water", 10, 10, 20, t.water)
	})
	heading60(tr(i18n.KeyUiExtensionManagementCd2ff969), x+72, y+19, 16, t.text, 160)
	label60(tr(i18n.KeyUiExtensions20Bd2ec804), x+72, y+41, 12, t.secondary, 400, w-160).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-56, y+26, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "enabled": !on})
	}).Label(tr(i18n.KeyUiExtensions20B149a26b))

	// 中部饮水进度圆环 + 一键打卡槽
	heroY := y + 76
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(heroY), s.Width(w-40), s.Height(138), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	frac := clampF64(drank/max(goal, 1), 0, 1)
	ring60(x+36, heroY+17, 104, 9, frac, t.water, t.control)
	centeredWeight60(fmt.Sprintf("%d%%", int(frac*100)), x+36, heroY+46, 104, 28, 22, t.text, 600)
	centered60(fmt.Sprintf("%.0fmL", drank), x+36, heroY+76, 104, 18, 12, t.secondary, 400)

	infoX := x + 158
	infoW := max(140, w-192)
	heading60(tr(i18n.KeyUiExtensions2054ede1ad), infoX, heroY+20, 15, t.text, infoW)
	goalSub := fmt.Sprintf(tr(i18n.KeyUiExtensions20Ac9fb00e), goal, mins)
	if drank >= goal {
		goalSub = fmt.Sprintf(tr(i18n.KeyUiExtensions207672798e), goal)
	}
	label60(goalSub, infoX, heroY+44, 12, t.secondary, 400, infoW).Style(s.Overflow(s.Clip))
	Button60(t, tr(i18n.KeyUiExtensions2085c10608), infoX, heroY+78, min(float32(180), infoW), 38, fmt.Sprintf(tr(i18n.KeyUiExtensions2065d86604), serving), "plus", 0, available || !a.Connected, func() {
		a.command("hydrationRecord", nil)
	})

	// 下部：3 组清爽 COUI 17 胶囊配置（间隔 / 每日目标 / 单杯容量）
	curY := heroY + 156
	heading60(tr(i18n.KeyUiExtensions20D1d7ffde), x+22, curY, 14, t.text, 220)
	curY += 32

	// 1. 提醒间隔
	label60(tr(i18n.KeyUiExtensions20Efc53e72), x+22, curY, 13, t.secondary, 500, 140)
	rightLabel60(fMins.text+tr(i18n.KeyWidgetUnitSpMinutes), x+w-102, curY, 80, 12, t.water, true)
	minOpts := []int{30, 45, 60, 90}
	minSel := -1
	for i, v := range minOpts {
		if fMins.text == strconv.Itoa(v) {
			minSel = i
		}
	}
	chipSelectRow60(t, "hyd20-min", []string{tr(i18n.KeyUiExtensions208f0ff351), tr(i18n.KeyUiExtensions20847a053d), tr(i18n.KeyUiExtensions2057f1e569), tr(i18n.KeyUiExtensions202a04089f)}, minSel, x+22, curY+24, w-44, 34, 8, func(i int) {
		fMins.text = strconv.Itoa(minOpts[i])
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "minutes": minOpts[i]})
	})
	curY += 74

	// 2. 每日目标
	label60(tr(i18n.KeyUiExtensions200f59031a), x+22, curY, 13, t.secondary, 500, 160)
	rightLabel60(fGoal.text+" mL", x+w-102, curY, 80, 12, t.water, true)
	goalOpts := []int{1500, 2000, 2500, 3000}
	goalSel := -1
	for i, v := range goalOpts {
		if fGoal.text == strconv.Itoa(v) {
			goalSel = i
		}
	}
	chipSelectRow60(t, "hyd20-goal", []string{"1500", "2000", "2500", "3000"}, goalSel, x+22, curY+24, w-44, 34, 8, func(i int) {
		fGoal.text = strconv.Itoa(goalOpts[i])
		if _, sv, ok := hydrationAmounts(fGoal.text, fServ.text); ok {
			a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": goalOpts[i], "servingMl": sv})
		}
	})
	curY += 74

	// 3. 单杯容量
	label60(tr(i18n.KeyUiExtensions2005a7bdca), x+22, curY, 13, t.secondary, 500, 140)
	rightLabel60(fServ.text+" mL", x+w-102, curY, 80, 12, t.water, true)
	servOpts := []int{200, 250, 330, 500}
	servSel := -1
	for i, v := range servOpts {
		if fServ.text == strconv.Itoa(v) {
			servSel = i
		}
	}
	chipSelectRow60(t, "hyd20-serv", []string{"200", "250", "330", "500"}, servSel, x+22, curY+24, w-44, 34, 8, func(i int) {
		fServ.text = strconv.Itoa(servOpts[i])
		if gl, _, ok := hydrationAmounts(fGoal.text, fServ.text); ok {
			a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": gl, "servingMl": servOpts[i]})
		}
	})
	curY += 74

	// 底部自定义保存条
	label60(tr(i18n.KeyUiExtensions20Eef4bec2), x+22, curY+8, 12, t.muted, 400, w-44).Style(s.Overflow(s.Clip))
	return y + cardH
}

func (a *App) healthSedentaryCard20(t *tokens60, x, y, w float32) float32 {
	const cardH float32 = 590
	card60(t, x, y, w, cardH, themes.RadiusCard60)

	val, supported := a.reminderPluginMap60("sedentary")
	available := a.Connected && supported
	on := val["enabled"] == true
	mins, hasMins := stateFloat(val, "minutes")
	if !hasMins || mins <= 0 {
		mins = 45
	}
	f := &a.reminderFields[0]
	ns := strconv.Itoa(int(mins))
	if !f.seeded || ns != f.lastNative {
		f.text, f.lastNative, f.seeded = ns, ns, true
	}

	// 卡片头部：起身徽章 + 标题 + 总开关
	// TODO(mygo 1.0): .Background(AlphaCol(t.focus, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(y+20), s.Width(40), s.Height(40), s.Radius(themes.RadiusInset60), s.Background(AlphaCol(t.focus, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("stand", 10, 10, 20, t.focus)
	})
	heading60(tr(i18n.KeyUiExtensions20Fa31cae2), x+72, y+19, 16, t.text, 160)
	label60(tr(i18n.KeyUiExtensions207a363d33), x+72, y+41, 12, t.secondary, 400, w-160).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-56, y+26, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "enabled": !on})
	}).Label(tr(i18n.KeyUiExtensions20376e7669))

	// 中部守护状态高亮槽
	heroY := y + 76
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(heroY), s.Width(w-40), s.Height(138), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	badgeColor := t.muted
	badgeText := tr(i18n.KeyUiExtensions20Db6ba1df)
	desc := fmt.Sprintf(tr(i18n.KeyUiExtensions202662685e), mins)
	if on {
		badgeColor = t.green
		badgeText = tr(i18n.KeyUiExtensions20D958a7fe)
		desc = fmt.Sprintf(tr(i18n.KeyUiExtensions200de0b7f0), mins)
	}
	chip60(t, badgeText, x+38, heroY+20, 112, 24, badgeColor, false)
	heading60(fmt.Sprintf(tr(i18n.KeyUiExtensions20F2c8717e), mins), x+38, heroY+54, 22, t.text, w-76)
	label60(desc, x+38, heroY+90, 12, t.secondary, 400, w-76).Style(s.Overflow(s.Clip))

	// 连续工作计时阈值（胶囊快选 + 自定义输入）
	curY := heroY + 156
	heading60(tr(i18n.KeyUiExtensions201a6996b1), x+22, curY, 14, t.text, 220)
	curY += 30
	opts := []int{30, 45, 60, 90}
	sel := -1
	for i, v := range opts {
		if f.text == strconv.Itoa(v) {
			sel = i
		}
	}
	chipSelectRow60(t, "sed20-min", []string{tr(i18n.KeyUiExtensions20F83df1e0), tr(i18n.KeyUiExtensions202dad3476), tr(i18n.KeyUiExtensions201966ba1b), tr(i18n.KeyUiExtensions2098344af9)}, sel, x+22, curY, w-44, 34, 8, func(i int) {
		f.text = strconv.Itoa(opts[i])
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": opts[i]})
	})
	curY += 46
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(curY), s.Width(130), s.Height(34), s.Radius(themes.RadiusControl60), s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t)).IgnoreInput(true)
	sedSig := ui.NewSignal(f.text)
	_ = ui.TextInputBase(sedSig).
		OnChange(func() {
			f.text = sedSig.Peek()
			a.requestRebuild()
		}).
		MaxLength(4).Style(s.Position(s.Absolute), s.Left(x+38), s.Top(curY+8), s.Width(98), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label(tr(i18n.KeyUiExtensions20Cdb4dda9))
	v, okMin := reminderMinutes(f.text)
	Button60(t, tr(i18n.KeyUiExtensions203ce315fb), x+162, curY, 96, 34, tr(i18n.KeyUiExtensions204a295241), "", 1, okMin && (available || !a.Connected), func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": v})
	})

	// 底部微习惯贴士列表
	curY += 54
	heading60(tr(i18n.KeyUiExtensions20Dc960814), x+22, curY, 14, t.text, 200)
	tips := [3]struct {
		title, body string
		tint        uint32
	}{
		{tr(i18n.KeyUiExtensions20440d21f4), tr(i18n.KeyUiExtensions20C9e7f300), t.blue},
		{tr(i18n.KeyUiExtensions20D3aaa40a), tr(i18n.KeyUiExtensions2044561129), t.green},
		{tr(i18n.KeyUiExtensions2021e5a0b1), tr(i18n.KeyUiExtensions20646e96a9), t.focus},
	}
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, tip := range tips {
		ty := curY + 30 + float32(i)*58
		// TODO(mygo 1.0): .Top(ty) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(ty), s.Width(w-40), s.Height(50), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
		// TODO(mygo 1.0): .Top(ty + 21) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(tip.tint)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+34), s.Top(ty+21), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(tip.tint))).IgnoreInput(true)
		label60(tip.title, x+50, ty+8, 13, t.text, 500, w-86)
		label60(tip.body, x+50, ty+27, 12, t.secondary, 400, w-86).Style(s.Overflow(s.Clip))
	}
	return y + cardH
}
