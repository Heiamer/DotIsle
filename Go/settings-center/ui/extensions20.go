// DotIsle 2.0 × COUI 17 扩展功能页重做：
// 1. 邮箱验证（mail20Page）：桌面双栏，左侧一键服务商/已连账户，右侧近期邮件与只读安全说明，告别反人类配置。
// 2. 健康提醒（health20Page）：将「喝水提醒」与「久坐提醒」彻底合并为桌面 50%/50% 黄金双栏大卡，一屏全览。
package ui

import (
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

	// 1. 顶部总控与未读/验证码统计条
	const topH float32 = 84
	card60(&t, x, cursor, w, topH, themes.RadiusCard60)
	// TODO(mygo 1.0): .Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(cursor+18), s.Width(48), s.Height(48), s.Radius(16), s.Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("mail", 14, 14, 20, t.blue)
	})
	heading60("智能邮箱助手", x+82, cursor+18, 16, t.text, 180)
	sub := fmt.Sprintf("已接入 %d 个邮箱 · %d 封未读 · 本次已提取 %d 条验证码", len(m.accounts), m.totalUnread(), len(m.codes))
	if len(m.accounts) == 0 {
		sub = "支持未读收件箱速览、一键已读与星标、新邮件到达与验证码自动上岛"
	}
	label60(sub, x+82, cursor+44, 12, t.secondary, 400, max(160, w-410)).Style(s.Overflow(s.Clip))

	// 双独立开关：新邮件上岛 + 验证码上岛
	if w >= 680 {
		label60("新邮件上岛", x+w-306, cursor+32, 13, t.text, 500, 76)
		toggle60(&t, x+w-226, cursor+30, notifyNewOn, func() {
			a.mailNotifyMuted.Store(notifyNewOn)
			if notifyNewOn {
				a.pushToast("已关闭普通新邮件上岛提醒")
			} else {
				a.pushToast("已开启新邮件到达上岛提醒")
			}
			a.Refresh()
		})
	}
	label60("验证码上岛", x+w-154, cursor+32, 13, t.text, 500, 76)
	toggle60(&t, x+w-68, cursor+30, otpEnabled, func() {
		a.pushNative("VerificationCodeEnabled", !otpEnabled)
	})
	cursor += topH + gap

	// 2. 已接入邮箱时，展示多邮箱快速切换条 + 网页直达 + 全部刷新
	if len(m.accounts) > 0 {
		cursor = a.mailAccountBar20(&t, m, x, cursor, w) + gap
	}

	// 3. 主工作台桌面双栏
	if len(m.accounts) == 0 {
		if w >= 780 {
			colW := (w - gap) / 2
			hL := a.mailCodesCard20(&t, m, x, cursor, colW, 348)
			hR := a.mailAccountsCard20(&t, m, x+colW+gap, cursor, colW)
			cursor = max(hL, hR) + gap
		} else {
			cursor = a.mailCodesCard20(&t, m, x, cursor, w, 348) + gap
			cursor = a.mailAccountsCard20(&t, m, x, cursor, w) + gap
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
	card60(t, x, y, w, h, 18)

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
		kind := 1
		if active {
			kind = 0
		}
		id := entry.account.ID()
		Button60(t, "切换邮箱 "+entry.account.Address, cx, y+11, bw, 32, title, "", kind, true, func() {
			m.selectAccount(id)
			a.Refresh()
		})
		cx += bw + 8
	}

	// 右侧快捷操作组
	rx := x + w - 14
	Button60(t, "管理邮箱账户", rx-78, y+11, 78, 32, "管理账户", "", 1, true, func() {
		m.managing, m.adding, m.confirming = true, false, false
		a.mailOpen = true
		a.Refresh()
	})
	rx -= 86
	if active := m.active(); active != nil {
		if webURL := mailbox.WebmailURL(active.account.Address); webURL != "" {
			Button60(t, "打开网页邮箱", rx-78, y+11, 78, 32, "网页邮箱", "", 1, true, func() {
				if err := quotaOpenLogin(webURL); err != nil {
					a.pushToast(err.Error())
				}
			})
			rx -= 86
		}
	}
	Button60(t, "刷新全部邮箱", rx-68, y+11, 68, 32, "刷新", "", 1, true, func() {
		a.refreshAllMail()
		a.pushToast("正在同步最新邮件…")
	})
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

	heading60("收件箱", x+22, y+18, 16, t.text, 90)
	statusText := "已连接"
	if active != nil && active.status != "" {
		statusText = active.status
	}
	rightLabel60(statusText, x+112, y+22, w-134, 12, t.secondary, false)

	// 4 维分段筛选：全部 / 未读 / 验证码 / 星标
	filters := []string{"全部", "未读", "验证码", "星标"}
	segmented60(t, filters, x+20, y+52, w-40, 32, m.filterTab, func(i int) {
		m.filterTab = i
		if active != nil {
			active.page = 0
		}
	})

	msgs := m.filteredMessages(active)
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(msgs) == 0 {
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(y+98), s.Width(w-40), s.Height(h-122), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
		emptyTitle := "当前筛选下暂无邮件"
		if active != nil && !active.loaded {
			emptyTitle = "正在拉取最新邮件…"
		} else if m.filterTab == 1 {
			emptyTitle = "全部邮件均已读"
		} else if m.filterTab == 2 {
			emptyTitle = "近期没有验证码类邮件"
		} else if m.filterTab == 3 {
			emptyTitle = "暂无星标邮件"
		}
		centered60(emptyTitle, x+24, y+220, w-48, 24, 14, t.secondary, 500)
		return y + h
	}

	totalPages := max(1, (len(msgs)+mailPageSize-1)/mailPageSize)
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
	start := page * mailPageSize
	end := min(len(msgs), start+mailPageSize)
	const rowH float32 = 62
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for idx, msg := range msgs[start:end] {
		msg := msg
		ry := y + 96 + float32(idx)*rowH
		selected := m.read != nil && m.read.account == active && m.read.message.UID == msg.UID

		// TODO(mygo 1.0): .Top(ry) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		rowBtn := ui.ButtonBase().Key("mail-row-"+strconv.FormatUint(uint64(msg.UID), 10)).
			Style(s.Position(s.Absolute), s.Left(x+14), s.Top(ry), s.Width(w-28), s.Height(rowH-4), s.Radius(14), s.Cursor(s.CursorPointer)).Label("查看邮件 " + mailSubject(msg))
		if selected {
			rowBtn.Style(s.Background(Col(t.rowActive)))
		} else {
			rowBtn.Style(s.Background(s.Transparent), s.Hover(s.Background(Col(t.inset))))
		}
		rowBtn.OnClick(func() {
			a.readMailInline(active, msg)
			a.Refresh()
		})
		rowBtn.Children(func() {
			// 未读蓝点
			if msg.Unread {
				// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top(16), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.blue))).IgnoreInput(true)
			}
			// 星标橙点
			if msg.Flagged {
				// TODO(mygo 1.0): .Background(Col(t.orange)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top(34), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.orange))).IgnoreInput(true)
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
			label60(mailFromShort(msg.From), 26, 9, 13, t.text, weight, max(60, innerW-120)).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			rightLabel60(timeStr, innerW-92, 10, 82, 11, t.muted, false).IgnoreInput(true)

			subjMaxW := max(80, innerW-38)
			if isCodeLikeMessage(msg) {
				subjMaxW = max(60, innerW-92)
				chip60(t, "验证码", innerW-62, 31, 52, 20, t.blue, false)
			}
			label60(mailSubject(msg), 26, 32, 12, t.secondary, 400, subjMaxW).Style(s.Overflow(s.Clip)).IgnoreInput(true)
		})
	}

	// 底部分页栏
	footY := y + h - 42
	label60(fmt.Sprintf("第 %d / %d 页 · 共 %d 封", page+1, totalPages, len(msgs)), x+22, footY+6, 12, t.muted, 400, 180)
	if totalPages > 1 {
		Button60(t, "上一页邮件", x+w-146, footY, 60, 28, "上一页", "", 1, page > 0, func() {
			if active != nil && active.page > 0 {
				active.page--
			}
		})
		Button60(t, "下一页邮件", x+w-80, footY, 60, 28, "下一页", "", 1, page+1 < totalPages, func() {
			if active != nil && active.page+1 < totalPages {
				active.page++
			}
		})
	}
	return y + h
}

// mailDetailOrCodesCard20 渲染右栏：选中邮件时呈现安全正文速览 + 一键已读/星标/复制码；未选中时展示验证码记录中心。
func (a *App) mailDetailOrCodesCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	if m.read == nil {
		return a.mailCodesCard20(t, m, x, y, w, h)
	}
	read := m.read
	msg := read.message
	card60(t, x, y, w, h, themes.RadiusCard60)

	// 顶部操作栏：已读/未读 + 星标 + 返回验证码
	seenLabel := "标为已读"
	nextSeen := true
	if !msg.Unread {
		seenLabel = "标为未读"
		nextSeen = false
	}
	flagLabel := "加星标"
	nextFlag := true
	if msg.Flagged {
		flagLabel = "取消星标"
		nextFlag = false
	}
	Button60(t, seenLabel, x+20, y+16, 78, 30, seenLabel, "", 0, true, func() {
		a.toggleMailSeen(read.account, msg.UID, nextSeen)
	})
	Button60(t, flagLabel, x+106, y+16, 76, 30, flagLabel, "", 1, true, func() {
		a.toggleMailFlagged(read.account, msg.UID, nextFlag)
	})
	Button60(t, "返回验证码记录", x+w-102, y+16, 82, 30, "验证码库", "", 1, true, func() {
		m.closeRead()
		a.Refresh()
	})

	rule60(t, x+20, y+56, w-40)

	// 邮件头信息
	heading60(mailSubject(msg), x+22, y+68, 15, t.text, w-44).Style(s.Overflow(s.Clip))
	metaLine := mailFromShort(msg.From)
	if !msg.Date.IsZero() {
		metaLine += " · " + msg.Date.Local().Format("2006-01-02 15:04")
	}
	label60(metaLine, x+22, y+94, 12, t.secondary, 400, w-44).Style(s.Overflow(s.Clip))

	bodyTop := y + 122
	// 若从正文识别到了验证码，置顶高亮一键复制条
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if read.extractedCode != "" {
		codeVal := read.extractedCode
		// TODO(mygo 1.0): .Background(Col(t.rowActive)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(bodyTop), s.Width(w-40), s.Height(44), s.Radius(14), s.Background(Col(t.rowActive))).IgnoreInput(true)
		label60("识别到验证码：", x+34, bodyTop+13, 12, t.secondary, 500, 96)
		heading60(codeVal, x+126, bodyTop+10, 17, t.blue, 120)
		Button60(t, "复制正文验证码", x+w-102, bodyTop+7, 74, 30, "复制", "", 0, true, func() {
			if copyTextToClipboard(codeVal) {
				a.pushToast("已复制验证码：" + codeVal)
			}
		})
		bodyTop += 54
	}

	// 正文纯文本速览框
	bodyH := max(float32(120), y+h-20-bodyTop)
	// TODO(mygo 1.0): .Height(bodyH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(bodyTop), s.Width(w-40), s.Height(bodyH), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	if read.status != "" {
		centered60(read.status, x+28, bodyTop+bodyH/2-12, w-56, 24, 13, t.secondary, 500)
	} else if read.preview != nil {
		if !read.preview.Read(func(raw []byte) {
			runes := []rune(string(raw))
			defer clear(runes)
			charsPerLine := max(16, int((w-64)/12.5))
			maxY := bodyTop + bodyH - 22
			for i, ly := 0, bodyTop+14; i < len(runes) && ly <= maxY; ly += 21 {
				n := min(i+charsPerLine, len(runes))
				line := strings.TrimSpace(string(runes[i:n]))
				if line != "" {
					label60(line, x+32, ly, 12.5, t.text, 400, w-64).Style(s.Overflow(s.Clip))
				}
				i = n
			}
		}) {
			centered60("暂时无法解密预览，请刷新收件箱后重试。", x+28, bodyTop+bodyH/2-12, w-56, 24, 13, t.secondary, 500)
		}
	}
	return y + h
}

// mailCodesCard20 渲染「已提取的验证码记录」核心大卡：大号蓝字验证码 + 来源主题 + 捕获时间 + 一键复制剪贴板。
func (a *App) mailCodesCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60(fmt.Sprintf("已提取的验证码（%d）", len(m.codes)), x+22, y+20, 16, t.text, 220)
	label60("错过灵动岛弹窗时，直接在这里一键复制", x+22, y+44, 12, t.secondary, 400, w-150).Style(s.Overflow(s.Clip))

	if len(m.codes) > 0 {
		Button60(t, "清空验证码记录", x+w-96, y+18, 74, 30, "清空", "", 1, true, func() {
			m.codes = nil
			a.pushToast("已清空本次验证码记录")
		})
	}

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(m.codes) == 0 {
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(y+78), s.Width(w-40), s.Height(h-100), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
		// TODO(mygo 1.0): .Background(Col(t.rowActive)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+(w-48)/2), s.Top(y+126), s.Width(48), s.Height(48), s.Radius(24), s.Background(Col(t.rowActive))).IgnoreInput(true).Children(func() {
			icon60("mail", 14, 14, 20, t.blue)
		})
		title := "暂无提取到的验证码"
		hint := "接入邮箱后，新验证码会保留在这里并同步上岛"
		if len(m.accounts) > 0 {
			title = "静默监听中 · 等待新验证码到达"
			hint = "点击左侧任意邮件可速览正文并一键标为已读或星标"
		}
		centered60(title, x+24, y+188, w-48, 24, 14, t.text, 600)
		centered60(hint, x+24, y+216, w-48, 22, 12, t.secondary, 400)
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
			subj = "验证码邮件"
		}
		metaX := x + 20 + codeW + 14
		metaW := max(80, w-20-codeW-14-96)
		label60(subj, metaX, ry+13, 13, t.text, 500, metaW).Style(s.Overflow(s.Clip))
		label60(rec.CapturedAt.Local().Format("15:04:05")+" · "+rec.Account, metaX, ry+34, 12, t.secondary, 400, metaW).Style(s.Overflow(s.Clip))

		codeVal := rec.Code
		Button60(t, "复制验证码 "+codeVal, x+w-88, ry+16, 68, 32, "复制", "", 0, true, func() {
			if copyTextToClipboard(codeVal) {
				a.pushToast("已复制验证码：" + codeVal)
			} else {
				a.pushToast("复制失败，请手动查看：" + codeVal)
			}
		})
	}
	return y + h
}

func (a *App) mailAccountsCard20(t *tokens60, m *mailState, x, y, w float32) float32 {
	const h float32 = 348
	card60(t, x, y, w, h, themes.RadiusCard60)

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(m.accounts) == 0 {
		heading60("快速接入邮箱", x+22, y+20, 16, t.text, 180)
		label60("自动填充服务器，仅需输入授权码", x+22, y+44, 12, t.secondary, 400, w-140).Style(s.Overflow(s.Clip))
		Button60(t, "手动配置 IMAP", x+w-116, y+18, 94, 30, "手动配置", "", 1, true, func() {
			m.clearForm()
			m.adding, m.managing, m.status = true, false, ""
			a.mailOpen = true
			a.Refresh()
		})

		providers := [4]struct {
			name, domain, hint string
			dot                uint32
		}{
			{"QQ 邮箱", "imap.qq.com", "支持 16 位 IMAP 授权码", 0x0080FF},
			{"网易 163 / 126", "imap.163.com", "支持开启 IMAP 授权密码", 0xDB382C},
			{"Outlook / 微软", "outlook.office365.com", "支持微软个人与企业邮箱", 0x00A1FF},
			{"通用 IMAP 邮箱", "", "iCloud / Gmail / 企业邮", 0x5A47FF},
		}
		const gap float32 = 12
		pw := (w - 44 - gap) / 2
		const ph float32 = 120
		for i, pv := range providers {
			pv := pv
			col, row := i%2, i/2
			px := x + 22 + float32(col)*(pw+gap)
			py := y + 76 + float32(row)*(ph+gap)
			// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(py) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(pw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			box := ui.ButtonBase().Key("mail20-pv-"+strconv.Itoa(i)).Style(s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pw), s.Height(ph), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)), s.Hover(s.Background(Col(t.rowActive))), s.Cursor(s.CursorPointer)).Label("登录 " + pv.name)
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
				ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(16), s.Width(10), s.Height(10), s.Radius(5), s.Background(Col(pv.dot))).IgnoreInput(true)
				heading60(pv.name, 30, 12, 14, t.text, pw-42).IgnoreInput(true)
				label60(pv.hint, 14, 42, 12, t.secondary, 400, pw-28).IgnoreInput(true)
				label60("点击接入 ›", 14, ph-30, 12, t.blue, 600, pw-28).IgnoreInput(true)
			})
		}
		return y + h
	}

	heading60(fmt.Sprintf("已连接邮箱（%d）", len(m.accounts)), x+22, y+20, 16, t.text, 200)
	if active := m.active(); active != nil {
		Button60(t, "立即刷新邮箱", x+w-108, y+18, 86, 30, "立即刷新", "", 1, true, func() {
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
			state = "IMAP 在线 · 只读监听"
		}
		// TODO(mygo 1.0): .Top(ry + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.green)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(ry+24), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(t.green))).IgnoreInput(true)
		label60(entry.account.Address, x+38, ry+12, 14, t.text, 500, w-152).Style(s.Overflow(s.Clip))
		label60(state, x+38, ry+34, 12, t.secondary, 400, w-152).Style(s.Overflow(s.Clip))
		Button60(t, "查看收件箱 "+entry.account.Address, x+w-104, ry+16, 82, 32, "收件箱", "", 1, true, func() {
			m.selectAccount(entry.account.ID())
			m.managing, m.adding = false, false
			a.mailOpen = true
			a.Refresh()
		})
	}
	return y + h
}

func (a *App) mailGuideFooter20(t *tokens60, x, y, w float32) float32 {
	const h float32 = 96
	card60(t, x, y, w, h, themes.RadiusCard60)
	steps := [3]struct{ num, title, desc string }{
		{"1", "开启 IMAP 授权码", "网页版邮箱开启 IMAP，勿用主密码"},
		{"2", "系统 DPAPI 加密", "凭据仅本机当前用户隔离保存"},
		{"3", "默认只读安全监听", "手动点击已读或星标才写回服务器"},
	}
	const gap float32 = 16
	sw := (w - 44 - gap*2) / 3
	for i, st := range steps {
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
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(y+20), s.Width(40), s.Height(40), s.Radius(14), s.Background(AlphaCol(t.water, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("water", 10, 10, 20, t.water)
	})
	heading60("喝水提醒", x+72, y+19, 16, t.text, 160)
	label60("累计活跃用机时间，定时补水", x+72, y+41, 12, t.secondary, 400, w-160).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-62, y+26, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "enabled": !on})
	}).Label("喝水定时提醒")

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
	heading60("今日饮水进度", infoX, heroY+20, 15, t.text, infoW)
	goalSub := fmt.Sprintf("目标 %.0f mL · 每 %.0f 分钟提醒", goal, mins)
	if drank >= goal {
		goalSub = fmt.Sprintf("今日 %.0f mL 目标已达成！", goal)
	}
	label60(goalSub, infoX, heroY+44, 12, t.secondary, 400, infoW).Style(s.Overflow(s.Clip))
	Button60(t, "记录喝水一杯", infoX, heroY+78, min(float32(180), infoW), 38, fmt.Sprintf("打卡 +%.0f mL", serving), "plus", 0, available || !a.Connected, func() {
		a.command("hydrationRecord", nil)
	})

	// 下部：3 组清爽 COUI 17 胶囊配置（间隔 / 每日目标 / 单杯容量）
	curY := heroY + 156
	heading60("提醒节奏与杯量计划", x+22, curY, 14, t.text, 220)
	curY += 32

	// 1. 提醒间隔
	label60("提醒间隔（分钟）", x+22, curY, 13, t.secondary, 500, 140)
	rightLabel60(fMins.text+" 分钟", x+w-102, curY, 80, 12, t.water, true)
	minOpts := []int{30, 45, 60, 90}
	minSel := -1
	for i, v := range minOpts {
		if fMins.text == strconv.Itoa(v) {
			minSel = i
		}
	}
	chipSelectRow60(t, "hyd20-min", []string{"30 分", "45 分", "60 分", "90 分"}, minSel, x+22, curY+24, w-44, 34, 8, func(i int) {
		fMins.text = strconv.Itoa(minOpts[i])
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "minutes": minOpts[i]})
	})
	curY += 74

	// 2. 每日目标
	label60("每日饮水目标（mL）", x+22, curY, 13, t.secondary, 500, 160)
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
	label60("单杯容量（mL）", x+22, curY, 13, t.secondary, 500, 140)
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
	label60("锁屏或离开电脑时自动暂停计时，不产生无效催促。", x+22, curY+8, 12, t.muted, 400, w-44).Style(s.Overflow(s.Clip))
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
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(y+20), s.Width(40), s.Height(40), s.Radius(14), s.Background(AlphaCol(t.focus, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("stand", 10, 10, 20, t.focus)
	})
	heading60("久坐起身提醒", x+72, y+19, 16, t.text, 160)
	label60("连续用机定时提醒活动，离席自动重计", x+72, y+41, 12, t.secondary, 400, w-160).Style(s.Overflow(s.Clip))
	toggle60(t, x+w-62, y+26, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "enabled": !on})
	}).Label("久坐定时提醒")

	// 中部守护状态高亮槽
	heroY := y + 76
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(heroY), s.Width(w-40), s.Height(138), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
	badgeColor := t.muted
	badgeText := "守护未开启"
	desc := fmt.Sprintf("当前设定连续工作 %.0f 分钟后在灵动岛温和提醒起身放松。", mins)
	if on {
		badgeColor = t.green
		badgeText = "久坐守护运行中"
		desc = fmt.Sprintf("每连续用机 %.0f 分钟温和弹出灵动岛提醒，离席或锁屏自动重计。", mins)
	}
	chip60(t, badgeText, x+38, heroY+20, 112, 24, badgeColor, false)
	heading60(fmt.Sprintf("每 %.0f 分钟提醒一次", mins), x+38, heroY+54, 22, t.text, w-76)
	label60(desc, x+38, heroY+90, 12, t.secondary, 400, w-76).Style(s.Overflow(s.Clip))

	// 连续工作计时阈值（胶囊快选 + 自定义输入）
	curY := heroY + 156
	heading60("连续工作计时阈值", x+22, curY, 14, t.text, 220)
	curY += 30
	opts := []int{30, 45, 60, 90}
	sel := -1
	for i, v := range opts {
		if f.text == strconv.Itoa(v) {
			sel = i
		}
	}
	chipSelectRow60(t, "sed20-min", []string{"30 分钟", "45 分钟", "60 分钟", "90 分钟"}, sel, x+22, curY, w-44, 34, 8, func(i int) {
		f.text = strconv.Itoa(opts[i])
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": opts[i]})
	})
	curY += 46
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(curY), s.Width(130), s.Height(34), s.Radius(17), s.Background(Col(t.inset))).IgnoreInput(true)
	sedSig := ui.NewSignal(f.text)
	_ = ui.TextInputBase(sedSig).
		OnChange(func() {
			f.text = sedSig.Peek()
			a.requestRebuild()
		}).
		MaxLength(4).Style(s.Position(s.Absolute), s.Left(x+38), s.Top(curY+8), s.Width(98), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label("久坐分钟")
	v, okMin := reminderMinutes(f.text)
	Button60(t, "保存久坐间隔", x+162, curY, 96, 34, "保存分钟", "", 1, okMin && (available || !a.Connected), func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": v})
	})

	// 底部微习惯贴士列表
	curY += 54
	heading60("起身 2 分钟微习惯", x+22, curY, 14, t.text, 200)
	tips := [3]struct {
		title, body string
		tint        uint32
	}{
		{"起身走动与接水", "站立拉伸腰背并顺手补一杯温水，恢复下肢血液循环", t.blue},
		{"极目远眺 20 秒", "看 6 米外远处景物，让持续聚焦的睫状肌充分放松", t.green},
		{"肩颈缓慢绕环", "顺逆时针绕肩 5 周配合深呼吸，缓解久坐肩颈僵硬", t.focus},
	}
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, tip := range tips {
		ty := curY + 30 + float32(i)*58
		// TODO(mygo 1.0): .Top(ty) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(ty), s.Width(w-40), s.Height(50), s.Radius(14), s.Background(Col(t.inset))).IgnoreInput(true)
		// TODO(mygo 1.0): .Top(ty + 21) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(tip.tint)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(x+34), s.Top(ty+21), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(tip.tint))).IgnoreInput(true)
		label60(tip.title, x+50, ty+8, 13, t.text, 500, w-86)
		label60(tip.body, x+50, ty+27, 12, t.secondary, 400, w-86).Style(s.Overflow(s.Clip))
	}
	return y + cardH
}
