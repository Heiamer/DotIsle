// 6.0 扩展模块页面：邮箱验证码登录与管理、喝水提醒、久坐提醒。
// 全部交互严格复用原生后端指令（mail/connectMail/VerificationCodeEnabled、
// reminderPluginConfigure、hydrationRecord）与 6.0 视觉规范。
package ui

import (
	"fmt"
	"strconv"

	"github.com/egoist/mygo/ui"
)

// chipSelectRow60 绘制一行 ColorOS 17 全圆角胶囊选项，集成 CouiPressMotion。
func chipSelectRow60(c *ui.Context, t *tokens60, prefix string, labels []string, selected int, x, y, w, h float32, gap float32, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	hc := c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99
	cw := (w - gap*float32(len(labels)-1)) / float32(len(labels))
	for i, lbl := range labels {
		i := i
		bx := x + float32(i)*(cw+gap)
		on := i == selected
		btn := ui.ButtonBase(c.Key(prefix + "-" + strconv.Itoa(i))).Absolute().Left(bx).Top(y).Width(cw).Height(h).
			Radius(h / 2).Label(lbl).Cursor(ui.CursorPointer)
		if on {
			btn.Background(AlphaCol(t.blue, 0.14))
			if hc {
				btn.Border(1, Col(t.blue))
			}
		} else {
			btn.Background(Col(t.inset))
			if btn.Hovered() {
				btn.Background(Col(mix(t.inset, t.text, 0.05)))
			}
		}
		couiPressMotion(c, t.reducedMotion, &btn, true, true, cw*h)
		if btn.Clicked() && onPick != nil {
			onPick(i)
		}
		ink := t.secondary
		weight := 400
		if on {
			ink = t.blue
			weight = 600
		}
		btn.Children(func() {
			centered60(c, lbl, 0, 0, cw, h, 12, ink, weight).IgnoreInput(true)
		})
	}
}

// ---------------------------------------------------------------------------
// 邮箱验证码登录与管理（PageMail60）

func (a *App) mailHeader60(c *ui.Context, t *tokens60, right float32) {
	label, icon := "添加邮箱", "plus"
	switch {
	case a.mail.unreadable:
		label, icon = "恢复凭据", ""
	case len(a.mail.accounts) > 0:
		label = "管理账户"
	}
	Button60(c, t, "添加邮箱", right-112, 16, 112, 32, label, icon, 0, true, func() {
		switch {
		case a.mail.unreadable:
			a.mail.adding, a.mail.managing = false, false
		case len(a.mail.accounts) == 0:
			a.mail.clearForm()
			a.mail.adding, a.mail.managing, a.mail.status = true, false, ""
		default:
			a.mail.adding, a.mail.managing = false, true
		}
		a.mailOpen = true
		a.Refresh()
	})
}

func (a *App) mail60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
	m := &a.mail
	otpEnabled := a.settings()["VerificationCodeEnabled"] != false

	// 顶部总览与验证码开关卡
	topH := float32(96)
	card60(c, &t, x, y, w, topH, 16)
	iconWrap := ui.Box(c).Absolute().Left(x + 22).Top(y + 24).Width(48).Height(48).Radius(14).
		Background(AlphaCol(t.blue, 0.12)).IgnoreInput(true)
	iconWrap.Children(func() {
		icon60(c, "mail", 14, 14, 20, t.blue)
	})

	statusSub := "未登录邮箱 · 登录后自动只读监测收件箱新验证码并弹窗复制到灵动岛"
	statusInk := t.secondary
	if m.unreadable {
		statusSub = "本机加密邮箱凭据无法解密（原文件已保留）· 请先确认清除后再重新登录"
		statusInk = t.orange
	} else if len(m.accounts) > 0 {
		statusSub = fmt.Sprintf("已接入 %d 个邮箱 · 仅加密暂存不落盘，发现验证码即时推送到灵动岛", len(m.accounts))
	}
	heading60(c, "邮箱验证码自动提取", x+84, y+22, 16, t.text, w-290)
	label60(c, statusSub, x+84, y+49, 12, statusInk, 400, w-290)

	label60(c, "提取开关", x+w-156, y+38, 13, t.secondary, 500, 72)
	toggle60(c, &t, "邮箱验证码自动提取", x+w-70, y+36, otpEnabled, func() {
		a.pushNative("VerificationCodeEnabled", !otpEnabled)
	})
	curY := y + topH + 16

	// DPAPI 凭据不可读取时的恢复引导卡（不自动删除原凭据文件）
	if m.unreadable {
		accent := t.orange
		if m.confirming {
			accent = t.red
		}
		warnH := float32(196)
		warnCard := card60(c, &t, x, curY, w, warnH, 16)
		warnCard.Border(1, AlphaCol(accent, 0.45))
		ui.Box(c).Absolute().Left(x + 22).Top(curY + 22).Width(40).Height(40).Radius(12).
			Background(AlphaCol(accent, 0.14)).IgnoreInput(true).Children(func() {
			centered60(c, "!", 0, 0, 40, 40, 18, accent, 600).IgnoreInput(true)
		})
		heading60(c, "本机邮箱凭据不可读取", x+76, curY+20, 15, accent, w-100)
		label60(c, "Windows DPAPI 无法解密 mail-account.dpapi，原文件已保留未被自动删除。", x+76, curY+46, 12, t.text, 400, w-100)
		label60(c, "你可以先备份凭据文件，或确认清除不可读凭据后重新登录邮箱。", x+76, curY+68, 12, t.secondary, 400, w-100)
		if m.status != "" {
			label60(c, m.status, x+76, curY+98, 12, accent, 500, w-100)
		}
		if m.confirming {
			Button60(c, &t, "取消清除凭据", x+76, curY+136, 96, 34, "取消", "", 1, !m.working, func() {
				m.confirming, m.status = false, ""
				a.Refresh()
			})
			Button60(c, &t, "确认清除并重新登录", x+184, curY+136, 168, 34, "确认清除并重新登录", "", 0, !m.working, func() {
				a.removeMail(nil)
				if !m.unreadable {
					m.clearForm()
					m.adding, m.managing, m.status = true, false, ""
					a.mailOpen = true
				}
				a.Refresh()
			})
		} else {
			Button60(c, &t, "清除不可读凭据", x+76, curY+136, 148, 34, "清除不可读凭据", "", 0, !m.working, func() {
				m.confirming = true
				m.status = "确认后会删除无法读取的本机邮箱凭据，随后打开登录框重新连接。"
				a.Refresh()
			})
		}
		return curY + warnH
	}

	// 服务商快捷登录入口或已连接账户
	if len(m.accounts) == 0 {
		guideH := float32(236)
		card60(c, &t, x, curY, w, guideH, 16)
		heading60(c, "快速连接邮箱账号", x+22, curY+18, 15, t.text, 240)
		label60(c, "点击常用邮箱服务商，使用 IMAP 专用授权码登录", x+22, curY+42, 12, t.secondary, 400, w-220)
		Button60(c, &t, "手动配置 IMAP", x+w-142, curY+18, 120, 32, "打开登录框", "", 1, true, func() {
			m.clearForm()
			m.adding, m.status = true, ""
			a.mailOpen = true
			a.Refresh()
		})

		providers := []struct {
			name, domain, hint string
			dot                uint32
		}{
			{"QQ 邮箱", "imap.qq.com", "支持 QQ 邮箱自动匹配授权码", 0x1677FF},
			{"网易 163 / 126", "imap.163.com", "支持 163 / 126 开启 POP/IMAP", 0xD93025},
			{"Outlook / 微软", "outlook.office365.com", "支持微软个人/企业域邮箱", 0x0078D4},
			{"通用 IMAP 邮箱", "", "自定义主机域名（iCloud / Gmail / 企邮）", 0x6366F1},
		}
		gap := float32(12)
		pw := (w - 44 - gap*3) / 4
		for i, pv := range providers {
			pv := pv
			px := x + 22 + float32(i)*(pw+gap)
			py := curY + 76
			box := ui.ButtonBase(c).Absolute().Left(px).Top(py).Width(pw).Height(136).Radius(16).
				Background(Col(t.inset)).Cursor(ui.CursorPointer).Label("登录 " + pv.name)
			if box.Hovered() {
				box.Background(AlphaCol(t.blue, 0.08))
			}
			if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 {
				box.Border(1, Col(t.border))
			} else if t.dark {
				box.Border(1, AlphaCol(0xFFFFFF, 0.10))
			}
			couiPressMotion(c, t.reducedMotion, &box, true, false, pw*136)
			if box.Clicked() {
				m.clearForm()
				m.server = pv.domain
				m.adding, m.managing, m.status = true, false, ""
				a.mailOpen = true
				a.Refresh()
			}
			box.Children(func() {
				ui.Box(c).Absolute().Left(16).Top(18).Width(10).Height(10).Radius(5).Background(Col(pv.dot)).IgnoreInput(true)
				heading60(c, pv.name, 16, 40, 14, t.text, pw-32).IgnoreInput(true)
				label60(c, pv.hint, 16, 66, 12, t.secondary, 400, pw-32).IgnoreInput(true)
				label60(c, "点击登录 ›", 16, 102, 12, t.blue, 500, pw-32).IgnoreInput(true)
			})
		}
		curY += guideH + 16

		// 安全与授权说明卡
		noteH := float32(144)
		card60(c, &t, x, curY, w, noteH, 16)
		heading60(c, "安全说明与配置步骤", x+22, curY+18, 15, t.text, 240)
		steps := []struct{ idx, title, desc string }{
			{"1", "开启 IMAP 服务", "登录网页版邮箱「设置 → 账户与安全」，开启 IMAP/SMTP 服务。"},
			{"2", "生成专用授权码", "申请并复制 16 位 IMAP 授权码，勿使用主邮箱登录密码。"},
			{"3", "Windows 级加密保存", "凭据由当前 Windows 账户独立加密保存，仅只读检索验证码，不标记已读。"},
		}
		sw := (w - 44 - 24) / 3
		for i, st := range steps {
			sx := x + 22 + float32(i)*(sw+12)
			ui.Box(c).Absolute().Left(sx).Top(curY + 56).Width(20).Height(20).Radius(10).
				Background(AlphaCol(t.blue, 0.14)).IgnoreInput(true)
			centered60(c, st.idx, sx, curY+56, 20, 20, 12, t.blue, 600).IgnoreInput(true)
			heading60(c, st.title, sx+28, curY+56, 13, t.text, sw-32)
			label60(c, st.desc, sx, curY+84, 12, t.secondary, 400, sw-6)
		}
		return curY + noteH
	}

	// 已登录账户管理与最近收件列表
	accH := float32(82 + len(m.accounts)*58)
	card60(c, &t, x, curY, w, accH, 16)
	heading60(c, "已连接邮箱账户", x+22, curY+18, 15, t.text, 240)
	Button60(c, &t, "再添一个邮箱", x+w-132, curY+14, 110, 32, "添加新邮箱", "plus", 1, len(m.accounts) < 5, func() {
		m.clearForm()
		m.adding, m.managing, m.status = true, false, ""
		a.mailOpen = true
		a.Refresh()
	})
	for i, entry := range m.accounts {
		entry := entry
		ry := curY + 60 + float32(i)*58
		active := entry == m.active()
		row := ui.Box(c).Absolute().Left(x + 20).Top(ry).Width(w - 40).Height(48).Radius(14)
		if active {
			row.Background(AlphaCol(t.blue, 0.08)).Border(1, AlphaCol(t.blue, 0.25))
		} else {
			row.Background(Col(t.inset))
		}
		dot := t.green
		badgeText := "正常"
		stateInk := t.secondary
		switch {
		case entry.refreshing || entry.syncState == mailSyncing:
			dot = t.orange
			badgeText = "同步中"
		case entry.syncState == mailError:
			dot = t.red
			badgeText = "异常"
			stateInk = t.red
		}
		state := entry.status
		if state == "" {
			state = "IMAP 就绪 · 只读检测"
		}
		statusX := float32(344)
		statusW := max(float32(80), w-40-statusX-128)
		row.Children(func() {
			ui.Box(c).Absolute().Left(14).Top(19).Width(8).Height(8).Radius(4).Background(Col(dot)).IgnoreInput(true)
			heading60(c, entry.account.Address, 32, 13, 14, t.text, 236)
			chip60(c, &t, badgeText, 276, 13, 56, 22, dot, false)
			label60(c, state, statusX, 15, 12, stateInk, 400, statusW)
		})
		Button60(c, &t, "打开收件箱 "+entry.account.Address, x+w-138, ry+8, 108, 32, "查看收件箱", "", 1, true, func() {
			m.selectAccount(entry.account.ID())
			m.managing, m.adding = false, false
			a.mailOpen = true
			a.Refresh()
		})
	}
	curY += accH + 16

	active := m.active()
	inboxH := float32(256)
	card60(c, &t, x, curY, w, inboxH, 16)
	heading60(c, "近期邮件预览", x+22, curY+18, 15, t.text, 240)
	if active != nil {
		refreshText := "立即刷新"
		if active.refreshing {
			refreshText = "刷新中…"
		}
		Button60(c, &t, "刷新当前邮箱", x+w-122, curY+14, 100, 32, refreshText, "", 2, !active.refreshing, func() {
			a.triggerMailRefresh(active)
		})
	}
	if active == nil || len(active.messages) == 0 {
		if active != nil && active.refreshing {
			label60(c, "正在刷新收件箱，请稍候…", x+22, curY+76, 13, t.secondary, 400, w-44)
		} else {
			label60(c, "暂无最近收件，点击「立即刷新」或进入收件箱查看历史消息。", x+22, curY+76, 13, t.secondary, 400, w-44)
		}
	} else {
		maxShow := min(4, len(active.messages))
		for i := 0; i < maxShow; i++ {
			msg := active.messages[i]
			my := curY + 58 + float32(i)*46
			subject := mailSubject(msg)
			btn := ui.ButtonBase(c).Absolute().Left(x + 16).Top(my).Width(w - 32).Height(40).Radius(14).
				Label("预览邮件 " + subject).Cursor(ui.CursorPointer)
			if btn.Hovered() {
				btn.Background(Col(t.hover))
			}
			couiPressMotion(c, t.reducedMotion, &btn, true, false, (w-32)*40)
			if btn.Clicked() {
				m.selectAccount(active.account.ID())
				a.readMail(active, msg)
				a.mailOpen = true
				a.Refresh()
			}
			btn.Children(func() {
				label60(c, subject, 12, 10, 13, t.text, 500, w-260).IgnoreInput(true)
				rightLabel60(c, msg.Date.Local().Format("01-02 15:04"), w-160, 11, 132, 12, t.muted, false).IgnoreInput(true)
			})
		}
	}
	return curY + inboxH
}

// ---------------------------------------------------------------------------
// 喝水提醒（PageHydration60）

func (a *App) reminderPluginMap60(id string) (map[string]any, bool) {
	values, _ := a.State["reminderPlugins"].(map[string]any)
	val, ok := values[id].(map[string]any)
	return val, ok
}

func (a *App) hydrationHeader60(c *ui.Context, t *tokens60, right float32) {
	val, ok := a.reminderPluginMap60("hydration")
	serving, hasServ := stateFloat(val, "servingMl")
	if !hasServ || serving <= 0 {
		serving = 250
	}
	available := a.Connected && ok
	label := fmt.Sprintf("记录 +%dmL", int(serving))
	Button60(c, t, "顶部记录喝水", right-118, 16, 118, 32, label, "plus", 0, available, func() {
		a.command("hydrationRecord", nil)
	})
}

func (a *App) hydration60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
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

	// 同步三个文本草稿字段（index 1=间隔分钟, 2=每日目标, 3=单杯容量）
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

	// 上半卡：今日饮水进度环与快速打卡
	topH := float32(168)
	card60(c, &t, x, y, w, topH, 16)
	frac := clampF64(drank/max(goal, 1), 0, 1)
	ring60(c, x+28, y+24, 120, 10, frac, t.blue, t.inset)
	pct := int(frac * 100)
	centeredWeight60(c, fmt.Sprintf("%d%%", pct), x+28, y+62, 120, 32, 24, t.text, 600)
	centered60(c, fmt.Sprintf("%.0fmL", drank), x+28, y+96, 120, 18, 12, t.secondary, 400)

	hydTitleW := min(float32(240), max(float32(80), w-172-154))
	heading60(c, "今日饮水进度", x+172, y+26, 17, t.text, hydTitleW)
	statusTxt := fmt.Sprintf("目标 %.0f mL · 间隔每 %.0f 分钟活跃提醒一次", goal, mins)
	if drank >= goal {
		statusTxt = fmt.Sprintf("今日 %.0f mL 目标已达成！可继续补充水分", goal)
	}
	hydDescW := max(float32(120), w-172-24)
	label60(c, statusTxt, x+172, y+56, 13, t.secondary, 400, hydDescW)
	label60(c, "累计电脑前活跃用机时间，锁屏/离开自动暂停计次。", x+172, y+82, 12, t.muted, 400, hydDescW)

	hydBtnW := min(float32(168), max(float32(100), w-172-20))
	Button60(c, &t, "记录喝水一杯", x+172, y+110, hydBtnW, 36, fmt.Sprintf("记录喝水 +%.0f mL", serving), "plus", 0, available || !a.Connected, func() {
		a.command("hydrationRecord", nil)
	})
	label60(c, "定时提醒", x+w-142, y+30, 13, t.text, 500, 72)
	toggle60(c, &t, "喝水定时提醒", x+w-62, y+28, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "enabled": !on})
	})

	// 下半卡：间隔 / 目标 / 单杯容量配置
	stacked := w < 500
	planY := y + topH + 16
	planH := float32(310)
	if stacked {
		planH = 492
	}
	card60(c, &t, x, planY, w, planH, 16)
	heading60(c, "提醒节奏与杯量计划", x+24, planY+20, 15, t.text, max(float32(120), w-48))

	// 行 1-3 的窄视口自适应列宽：确保所有输入槽与“保存”按钮在窄视口及 800x600 视口内完整展示
	rowLblW := float32(130)
	rowChipsX := x + 166
	rowChipsW := float32(290)
	rowChipGap := float32(8)
	rowInputX := x + 474
	rowInputW := float32(100)
	rowSaveX := x + 584
	rowSaveW := float32(80)
	if stacked {
		rowLblW = max(float32(120), w-40)
		rowChipsX = x + 20
		rowChipsW = max(float32(160), w-40)
		rowChipGap = 6
		rowSaveW = 72
		rowSaveX = x + w - 20 - rowSaveW
		rowInputW = max(float32(72), rowSaveX-8-(x+20))
		rowInputX = x + 20
	} else if w < 688 {
		rowLblW = 112
		rowSaveW = 68
		rowSaveX = x + w - 24 - rowSaveW
		rowInputW = 72
		rowInputX = rowSaveX - 8 - rowInputW
		rowChipsX = x + 24 + rowLblW + 8
		rowChipsW = max(float32(160), rowInputX-8-rowChipsX)
		rowChipGap = 6
	}

	rowStep := float32(70)
	if stacked {
		rowStep = 122
	}
	lblX := x + 24
	if stacked {
		lblX = x + 20
	}
	chipsDY := float32(2)
	inputDY := float32(2)
	ruleDY := float32(52)
	if stacked {
		chipsDY = 26
		inputDY = 66
		ruleDY = 114
	}

	// 行 1：间隔分钟
	r1 := planY + 62
	label60(c, "提醒间隔（分钟）", lblX, r1+8, 13, t.text, 500, rowLblW)
	minOpts := []int{30, 45, 60, 90}
	minSel := -1
	for i, v := range minOpts {
		if fMins.text == strconv.Itoa(v) {
			minSel = i
		}
	}
	chipSelectRow60(c, &t, "hyd-min", []string{"30 分", "45 分", "60 分", "90 分"}, minSel, rowChipsX, r1+chipsDY, rowChipsW, 32, rowChipGap, func(i int) {
		valStr := strconv.Itoa(minOpts[i])
		fMins.text = valStr
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "minutes": minOpts[i]})
	})
	minsBox := ui.Box(c).Absolute().Left(rowInputX).Top(r1 + inputDY).Width(rowInputW).Height(32).Radius(16).
		Background(Col(t.inset)).IgnoreInput(true)
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
		minsBox.Border(1, Col(t.border))
	}
	_ = MinHitTarget(ui.TextInputBase(c, &fMins.text).Absolute().Left(rowInputX+12).Top(r1+inputDY).Width(rowInputW-24).Height(32).FixedLineHeight(18).
		Font(UIFont).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).MaxLength(4).Label("喝水间隔分钟"))
	vMin, okMin := reminderMinutes(fMins.text)
	Button60(c, &t, "应用间隔", rowSaveX, r1+inputDY, rowSaveW, 32, "保存", "", 1, okMin && (available || !a.Connected), func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "minutes": vMin})
	})

	rule60(c, &t, x+16, r1+ruleDY, w-32)

	// 行 2：每日目标
	r2 := r1 + rowStep
	label60(c, "每日目标（mL）", lblX, r2+8, 13, t.text, 500, rowLblW)
	goalOpts := []int{1500, 2000, 2500, 3000}
	goalSel := -1
	for i, v := range goalOpts {
		if fGoal.text == strconv.Itoa(v) {
			goalSel = i
		}
	}
	chipSelectRow60(c, &t, "hyd-goal", []string{"1500", "2000", "2500", "3000"}, goalSel, rowChipsX, r2+chipsDY, rowChipsW, 32, rowChipGap, func(i int) {
		fGoal.text = strconv.Itoa(goalOpts[i])
		if _, sv, ok := hydrationAmounts(fGoal.text, fServ.text); ok {
			a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": goalOpts[i], "servingMl": sv})
		}
	})
	goalBox := ui.Box(c).Absolute().Left(rowInputX).Top(r2 + inputDY).Width(rowInputW).Height(32).Radius(16).
		Background(Col(t.inset)).IgnoreInput(true)
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
		goalBox.Border(1, Col(t.border))
	}
	_ = MinHitTarget(ui.TextInputBase(c, &fGoal.text).Absolute().Left(rowInputX+12).Top(r2+inputDY).Width(rowInputW-24).Height(32).FixedLineHeight(18).
		Font(UIFont).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).MaxLength(5).Label("每日喝水目标"))

	rule60(c, &t, x+16, r2+ruleDY, w-32)

	// 行 3：单杯容量
	r3 := r2 + rowStep
	label60(c, "单杯容量（mL）", lblX, r3+8, 13, t.text, 500, rowLblW)
	servOpts := []int{200, 250, 330, 500}
	servSel := -1
	for i, v := range servOpts {
		if fServ.text == strconv.Itoa(v) {
			servSel = i
		}
	}
	chipSelectRow60(c, &t, "hyd-serv", []string{"200", "250", "330", "500"}, servSel, rowChipsX, r3+chipsDY, rowChipsW, 32, rowChipGap, func(i int) {
		fServ.text = strconv.Itoa(servOpts[i])
		if gl, _, ok := hydrationAmounts(fGoal.text, fServ.text); ok {
			a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": gl, "servingMl": servOpts[i]})
		}
	})
	servBox := ui.Box(c).Absolute().Left(rowInputX).Top(r3 + inputDY).Width(rowInputW).Height(32).Radius(16).
		Background(Col(t.inset)).IgnoreInput(true)
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
		servBox.Border(1, Col(t.border))
	}
	_ = MinHitTarget(ui.TextInputBase(c, &fServ.text).Absolute().Left(rowInputX+12).Top(r3+inputDY).Width(rowInputW-24).Height(32).FixedLineHeight(18).
		Font(UIFont).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).MaxLength(5).Label("单杯容量"))

	gVal, sVal, okAmount := hydrationAmounts(fGoal.text, fServ.text)
	Button60(c, &t, "保存目标杯量", x+w-156, planY+planH-56, 132, 36, "保存计划配置", "", 0, okAmount && (available || !a.Connected), func() {
		payload := map[string]any{"id": "hydration", "goalMl": gVal, "servingMl": sVal}
		if okMin {
			payload["minutes"] = vMin
		}
		a.command("reminderPluginConfigure", payload)
	})
	label60(c, "支持直接点选常用阈值或输入 1–10000 mL 自定义量后保存。", x+24, planY+planH-46, 12, t.muted, 400, max(float32(80), w-200))
	return planY + planH
}

// ---------------------------------------------------------------------------
// 久坐提醒（PageSedentary60）

func (a *App) sedentary60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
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

	// 顶部守护状态卡
	topH := float32(108)
	card60(c, &t, x, y, w, topH, 16)
	ui.Box(c).Absolute().Left(x + 22).Top(y + 30).Width(48).Height(48).Radius(14).
		Background(AlphaCol(t.focus, 0.14)).IgnoreInput(true).Children(func() {
		icon60(c, "stand", 14, 14, 20, t.focus)
	})
	heading60(c, "久坐起身提醒", x+84, y+26, 17, t.text, max(float32(100), w-160))
	stateText := fmt.Sprintf("未开启定时 · 当前设定连续工作 %.0f 分钟后提醒放松", mins)
	if on {
		stateText = fmt.Sprintf("守护运行中 · 每连续用机 %.0f 分钟温和弹出灵动岛提醒", mins)
	}
	label60(c, stateText, x+84, y+54, 13, t.secondary, 400, max(float32(100), w-160))
	toggle60(c, &t, "久坐起身提醒", x+w-64, y+42, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "enabled": !on})
	})

	// 中部提醒节奏设定卡
	sedStacked := w < 460
	cfgY := y + topH + 16
	cfgH := float32(174)
	if sedStacked {
		cfgH = 228
	}
	card60(c, &t, x, cfgY, w, cfgH, 16)
	heading60(c, "连续工作计时阈值", x+24, cfgY+20, 15, t.text, max(float32(120), w-48))
	label60(c, "建议每 45 分钟起身活动；当系统锁屏或检测到离席时将自动重新开始计时。", x+24, cfgY+46, 12, t.secondary, 400, w-48)

	opts := []int{30, 45, 60, 90}
	sel := -1
	for i, v := range opts {
		if f.text == strconv.Itoa(v) {
			sel = i
		}
	}
	sedChipsX := x + 24
	sedChipsW := float32(360)
	sedChipGap := float32(10)
	sedInputX := x + 404
	sedInputW := float32(116)
	sedSaveX := x + 534
	sedSaveW := float32(104)
	sedControlY := cfgY + 86
	if sedStacked {
		sedChipsX = x + 20
		sedChipsW = max(float32(160), w-40)
		sedChipGap = 6
		sedSaveW = 96
		sedSaveX = x + w - 20 - sedSaveW
		sedInputX = x + 20
		sedInputW = max(float32(84), sedSaveX-10-sedInputX)
		sedControlY = cfgY + 136
	} else if w < 662 {
		sedInner := max(float32(360), w-48)
		sedSaveW = 92
		sedInputW = 84
		sedChipGap = 8
		const colGap float32 = 10
		sedChipsW = max(float32(180), sedInner-sedInputW-sedSaveW-colGap*2)
		sedInputX = x + 24 + sedChipsW + colGap
		sedSaveX = sedInputX + sedInputW + colGap
	}
	chipSelectRow60(c, &t, "sed-min", []string{"30 分钟", "45 分钟", "60 分钟", "90 分钟"}, sel, sedChipsX, cfgY+86, sedChipsW, 36, sedChipGap, func(i int) {
		f.text = strconv.Itoa(opts[i])
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": opts[i]})
	})
	sedBox := ui.Box(c).Absolute().Left(sedInputX).Top(sedControlY).Width(sedInputW).Height(36).Radius(18).
		Background(Col(t.inset)).IgnoreInput(true)
	if c.Preferences().HighContrast || t.spec.BorderSurface.Alpha >= 0.99 || t.dark {
		sedBox.Border(1, Col(t.border))
	}
	_ = MinHitTarget(ui.TextInputBase(c, &f.text).Absolute().Left(sedInputX+14).Top(sedControlY).Width(sedInputW-28).Height(36).FixedLineHeight(18).
		Font(UIFont).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).MaxLength(4).Label("久坐分钟"))
	v, okMin := reminderMinutes(f.text)
	Button60(c, &t, "保存久坐间隔", sedSaveX, sedControlY, sedSaveW, 36, "保存设置", "", 0, okMin && (available || !a.Connected), func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": v})
	})

	// 底部健康贴士三栏
	tipsY := cfgY + cfgH + 16
	tipsH := float32(146)
	tips := []struct {
		title, body string
		tint        uint32
	}{
		{"起身走动 2 分钟", "离开座椅接一杯温水或站立拉伸腰背，恢复下肢血液循环。", t.blue},
		{"极目远眺 20 秒", "看 6 米外远处景物，让持续紧张聚焦的睫状肌完全放松。", t.green},
		{"肩颈缓慢绕环", "顺逆时针各绕肩 5 周并深呼吸，缓解久坐引起的肩颈僵硬。", t.focus},
	}
	gap := float32(16)
	tw := (w - gap*2) / 3
	for i, tip := range tips {
		tx := x + float32(i)*(tw+gap)
		card60(c, &t, tx, tipsY, tw, tipsH, 16)
		ui.Box(c).Absolute().Left(tx + 20).Top(tipsY + 22).Width(8).Height(8).Radius(4).Background(Col(tip.tint)).IgnoreInput(true)
		heading60(c, tip.title, tx+36, tipsY+18, 14, t.text, tw-54)
		label60(c, tip.body, tx+20, tipsY+52, 12, t.secondary, 400, tw-40)
	}
	return tipsY + tipsH
}
