// 6.0 扩展模块页面：邮箱验证码登录与管理、喝水提醒、久坐提醒。
// 全部交互严格复用原生后端指令（mail/connectMail/VerificationCodeEnabled、
// reminderPluginConfigure、hydrationRecord）与 6.0 视觉规范。
package ui

import (
	"fmt"
	"strconv"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// chipSelectRow60 绘制一行 COUI 17 风格的快捷筛选/时长胶囊选项，选中态采用主色浅底与胶囊高亮。
func chipSelectRow60(t *tokens60, prefix string, labels []string, selected int, x, y, w, h float32, gap float32, onPick func(int)) {
	if len(labels) == 0 {
		return
	}
	cw := (w - gap*float32(len(labels)-1)) / float32(len(labels))
	r := h / 2
	for i, lbl := range labels {
		i := i
		bx := x + float32(i)*(cw+gap)
		on := i == selected
		// TODO(mygo 1.0): .Left(bx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(cw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		btn := ui.ButtonBase().Key(prefix+"-"+strconv.Itoa(i)).Style(s.Position(s.Absolute), s.Left(bx), s.Top(y), s.Width(cw), s.Height(h), s.Radius(r), s.Cursor(s.CursorPointer)).Label(lbl)
		if on {
			btn.Style(s.Background(Col(t.rowActive)))
		} else {
			btn.Style(
				s.Background(Col(t.inset)),
				s.Hover(s.Background(Col(mix(t.inset, t.text, 0.05)))),
			)
		}
		if onPick != nil {
			btn.OnClick(func() {
				onPick(i)
			})
		}
		ink := t.secondary
		weight := 400
		if on {
			ink = t.blue
			weight = 600
		}
		btn.Children(func() {
			centered60(lbl, 0, 0, cw, h, 12, ink, weight).IgnoreInput(true)
		})
	}
}

func themesRadiusTagSafe() float32 { return 8 }

// ---------------------------------------------------------------------------
// 邮箱验证码登录与管理（PageMail60）

func (a *App) mailHeader60(t *tokens60, right float32) {
	label := "添加邮箱"
	if len(a.mail.accounts) > 0 {
		label = "管理账户"
	}
	Button60(t, "添加邮箱", right-112, 16, 112, 32, label, "plus", 0, true, func() {
		if len(a.mail.accounts) == 0 {
			a.mail.clearForm()
			a.mail.adding, a.mail.managing, a.mail.status = true, false, ""
		} else {
			a.mail.adding, a.mail.managing = false, true
		}
		a.mailOpen = true
		a.Refresh()
	})
}

func (a *App) mail60Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	m := &a.mail
	otpEnabled := a.settings()["VerificationCodeEnabled"] != false

	// 顶部总览与验证码开关卡
	topH := float32(96)
	card60(&t, x, y, w, topH, 16)
	// TODO(mygo 1.0): .Background(AlphaCol(t.blue, 0.12)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	iconWrap := ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(y+24), s.Width(48), s.Height(48), s.Radius(14), s.Background(AlphaCol(t.blue, 0.12))).IgnoreInput(true)
	iconWrap.Children(func() {
		icon60("mail", 14, 14, 20, t.blue)
	})

	statusSub := "未登录邮箱 · 登录后自动只读监测收件箱新验证码并弹窗复制到灵动岛"
	if len(m.accounts) > 0 {
		statusSub = fmt.Sprintf("已接入 %d 个邮箱 · 仅加密暂存不落盘，发现验证码即时推送到灵动岛", len(m.accounts))
	}
	heading60("邮箱验证码自动提取", x+84, y+22, 16, t.text, w-290)
	label60(statusSub, x+84, y+49, 12, t.secondary, 400, w-290)

	label60("提取开关", x+w-156, y+38, 13, t.secondary, 500, 72)
	toggle60(&t, x+w-70, y+36, otpEnabled, func() {
		a.pushNative("VerificationCodeEnabled", !otpEnabled)
	})
	curY := y + topH + 16

	// 服务商快捷登录入口或已连接账户
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(m.accounts) == 0 {
		guideH := float32(236)
		card60(&t, x, curY, w, guideH, 16)
		heading60("快速连接邮箱账号", x+22, curY+18, 15, t.text, 240)
		label60("点击常用邮箱服务商，使用 IMAP 专用授权码登录", x+22, curY+42, 12, t.secondary, 400, w-220)
		Button60(&t, "手动配置 IMAP", x+w-142, curY+18, 120, 32, "打开登录框", "", 1, true, func() {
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
			// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(py) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(pw) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			box := ui.ButtonBase().Style(
				s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pw), s.Height(136), s.Radius(12),
				s.Background(Col(t.inset)),
				s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
				s.Hover(s.Of(s.BorderWidth(1), s.BorderColor(Col(t.blue)), s.Background(AlphaCol(t.blue, 0.06)))),
				s.Cursor(s.CursorPointer),
			).Label("登录 " + pv.name)
			box.OnClick(func() {
				m.clearForm()
				m.server = pv.domain
				m.adding, m.managing, m.status = true, false, ""
				a.mailOpen = true
				a.Refresh()
			})
			box.Children(func() {
				ui.Box().Style(s.Position(s.Absolute), s.Left(16), s.Top(18), s.Width(10), s.Height(10), s.Radius(5), s.Background(Col(pv.dot))).IgnoreInput(true)
				heading60(pv.name, 16, 40, 14, t.text, pw-32).IgnoreInput(true)
				label60(pv.hint, 16, 66, 12, t.secondary, 400, pw-32).IgnoreInput(true)
				label60("点击登录 ›", 16, 102, 12, t.blue, 500, pw-32).IgnoreInput(true)
			})
		}
		curY += guideH + 16

		// 安全与授权说明卡
		noteH := float32(144)
		card60(&t, x, curY, w, noteH, 16)
		heading60("安全说明与配置步骤", x+22, curY+18, 15, t.text, 240)
		steps := []struct{ idx, title, desc string }{
			{"1", "开启 IMAP 服务", "登录网页版邮箱「设置 → 账户与安全」，开启 IMAP/SMTP 服务。"},
			{"2", "生成专用授权码", "申请并复制 16 位 IMAP 授权码，勿使用主邮箱登录密码。"},
			{"3", "Windows 级加密保存", "凭据经系统 DPAPI 仅当前用户隔离加密，只读检索不标已读。"},
		}
		sw := (w - 44 - 24) / 3
		for i, st := range steps {
			sx := x + 22 + float32(i)*(sw+12)
			ui.Box().Style(s.Position(s.Absolute), s.Left(sx), s.Top(curY+56), s.Width(20), s.Height(20), s.Radius(10), s.Background(AlphaCol(t.blue, 0.14))).IgnoreInput(true)
			centered60(st.idx, sx, curY+56, 20, 20, 12, t.blue, 600).IgnoreInput(true)
			heading60(st.title, sx+28, curY+56, 13, t.text, sw-32)
			label60(st.desc, sx, curY+84, 12, t.secondary, 400, sw-6)
		}
		return curY + noteH
	}

	// 已登录账户管理与最近收件列表
	accH := float32(82 + len(m.accounts)*58)
	card60(&t, x, curY, w, accH, 16)
	heading60("已连接邮箱账户", x+22, curY+18, 15, t.text, 240)
	Button60(&t, "再添一个邮箱", x+w-132, curY+14, 110, 32, "添加新邮箱", "plus", 1, len(m.accounts) < 5, func() {
		m.clearForm()
		m.adding, m.managing, m.status = true, false, ""
		a.mailOpen = true
		a.Refresh()
	})
	for i, entry := range m.accounts {
		entry := entry
		ry := curY + 60 + float32(i)*58
		active := entry == m.active()
		row := ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(ry), s.Width(w-40), s.Height(48), s.Radius(10))
		if active {
			row.Style(s.Background(AlphaCol(t.blue, 0.08))).Style(s.BorderWidth(1), s.BorderColor(AlphaCol(t.blue, 0.25)))
		} else {
			row.Style(s.Background(Col(t.inset)))
		}
		dot := t.green
		state := entry.status
		if state == "" {
			state = "IMAP 就绪 · 只读检测"
		}
		row.Children(func() {
			ui.Box().Style(s.Position(s.Absolute), s.Left(14), s.Top(19), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(dot))).IgnoreInput(true)
			heading60(entry.account.Address, 32, 13, 14, t.text, 300)
			label60(state, 340, 15, 12, t.secondary, 400, w-580)
		})
		Button60(&t, "打开收件箱 "+entry.account.Address, x+w-138, ry+8, 108, 32, "查看收件箱", "", 1, true, func() {
			m.selectAccount(entry.account.ID())
			m.managing, m.adding = false, false
			a.mailOpen = true
			a.Refresh()
		})
	}
	curY += accH + 16

	active := m.active()
	inboxH := float32(256)
	card60(&t, x, curY, w, inboxH, 16)
	heading60("近期邮件预览", x+22, curY+18, 15, t.text, 240)
	if active != nil {
		Button60(&t, "刷新当前邮箱", x+w-122, curY+14, 100, 32, "立即刷新", "", 2, true, func() {
			select {
			case active.refresh <- struct{}{}:
			default:
			}
		})
	}
	if active == nil || len(active.messages) == 0 {
		label60("暂无最近收件，点击「立即刷新」或进入收件箱查看历史消息。", x+22, curY+76, 13, t.secondary, 400, w-44)
	} else {
		maxShow := min(4, len(active.messages))
		for i := 0; i < maxShow; i++ {
			msg := active.messages[i]
			my := curY + 58 + float32(i)*46
			subject := mailSubject(msg)
			btn := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(x+16), s.Top(my), s.Width(w-32), s.Height(40), s.Radius(9), s.Hover(s.Background(Col(t.hover))), s.Cursor(s.CursorPointer)).Label("预览邮件 " + subject)
			btn.OnClick(func() {
				m.selectAccount(active.account.ID())
				a.readMail(active, msg)
				a.mailOpen = true
				a.Refresh()
			})
			btn.Children(func() {
				label60(subject, 12, 10, 13, t.text, 500, w-260).IgnoreInput(true)
				rightLabel60(msg.Date.Local().Format("01-02 15:04"), w-160, 11, 132, 12, t.muted, false).IgnoreInput(true)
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

func (a *App) hydrationHeader60(t *tokens60, right float32) {
	val, ok := a.reminderPluginMap60("hydration")
	serving, hasServ := stateFloat(val, "servingMl")
	if !hasServ || serving <= 0 {
		serving = 250
	}
	available := a.Connected && ok
	label := fmt.Sprintf("记录 +%dmL", int(serving))
	Button60(t, "顶部记录喝水", right-118, 16, 118, 32, label, "plus", 0, available, func() {
		a.command("hydrationRecord", nil)
	})
}

func (a *App) hydration60Page(x, y, w float32) float32 {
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
	card60(&t, x, y, w, topH, 16)
	frac := clampF64(drank/max(goal, 1), 0, 1)
	ring60(x+28, y+24, 120, 10, frac, t.blue, t.inset)
	pct := int(frac * 100)
	centeredWeight60(fmt.Sprintf("%d%%", pct), x+28, y+62, 120, 32, 24, t.text, 600)
	centered60(fmt.Sprintf("%.0fmL", drank), x+28, y+96, 120, 18, 12, t.secondary, 400)

	heading60("今日饮水进度", x+172, y+26, 17, t.text, 240)
	statusTxt := fmt.Sprintf("目标 %.0f mL · 间隔每 %.0f 分钟活跃提醒一次", goal, mins)
	if drank >= goal {
		statusTxt = fmt.Sprintf("今日 %.0f mL 目标已达成！可继续补充水分", goal)
	}
	label60(statusTxt, x+172, y+56, 13, t.secondary, 400, w-420)
	label60("累计电脑前活跃用机时间，锁屏/离开自动暂停计次。", x+172, y+82, 12, t.muted, 400, w-420)

	Button60(&t, "记录喝水一杯", x+172, y+110, 168, 36, fmt.Sprintf("记录喝水 +%.0f mL", serving), "plus", 0, available || !a.Connected, func() {
		a.command("hydrationRecord", nil)
	})
	label60("定时提醒", x+w-142, y+30, 13, t.text, 500, 72)
	toggle60(&t, x+w-62, y+28, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "enabled": !on})
	})

	// 下半卡：间隔 / 目标 / 单杯容量配置
	planY := y + topH + 16
	planH := float32(310)
	card60(&t, x, planY, w, planH, 16)
	heading60("提醒节奏与杯量计划", x+24, planY+20, 15, t.text, 260)

	// 行 1：间隔分钟
	r1 := planY + 62
	label60("提醒间隔（分钟）", x+24, r1+8, 13, t.text, 500, 130)
	minOpts := []int{30, 45, 60, 90}
	minSel := -1
	for i, v := range minOpts {
		if fMins.text == strconv.Itoa(v) {
			minSel = i
		}
	}
	chipSelectRow60(&t, "hyd-min", []string{"30 分", "45 分", "60 分", "90 分"}, minSel, x+166, r1+2, 290, 32, 8, func(i int) {
		valStr := strconv.Itoa(minOpts[i])
		fMins.text = valStr
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "minutes": minOpts[i]})
	})
	// TODO(mygo 1.0): .Top(r1 + 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Border(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+474), s.Top(r1+2), s.Width(100), s.Height(32), s.Radius(8), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).IgnoreInput(true)
	minsSig := ui.NewSignal(fMins.text)
	_ = ui.TextInputBase(minsSig).
		OnChange(func() {
			fMins.text = minsSig.Peek()
			a.requestRebuild()
		}).
		MaxLength(4).Style(s.Position(s.Absolute), s.Left(x+484), s.Top(r1+9), s.Width(80), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label("喝水间隔分钟")
	vMin, okMin := reminderMinutes(fMins.text)
	Button60(&t, "应用间隔", x+584, r1+2, 80, 32, "保存", "", 1, okMin && (available || !a.Connected), func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "minutes": vMin})
	})

	rule60(&t, x+24, r1+52, w-48)

	// 行 2：每日目标
	r2 := r1 + 70
	label60("每日目标（mL）", x+24, r2+8, 13, t.text, 500, 130)
	goalOpts := []int{1500, 2000, 2500, 3000}
	goalSel := -1
	for i, v := range goalOpts {
		if fGoal.text == strconv.Itoa(v) {
			goalSel = i
		}
	}
	chipSelectRow60(&t, "hyd-goal", []string{"1500", "2000", "2500", "3000"}, goalSel, x+166, r2+2, 290, 32, 8, func(i int) {
		fGoal.text = strconv.Itoa(goalOpts[i])
		if _, sv, ok := hydrationAmounts(fGoal.text, fServ.text); ok {
			a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": goalOpts[i], "servingMl": sv})
		}
		a.requestRebuild()
	})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+474), s.Top(r2+2), s.Width(100), s.Height(32), s.Radius(8), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).IgnoreInput(true)
	goalSig := ui.NewSignal(fGoal.text)
	_ = ui.TextInputBase(goalSig).
		OnChange(func() {
			fGoal.text = goalSig.Peek()
			a.requestRebuild()
		}).
		MaxLength(5).Style(s.Position(s.Absolute), s.Left(x+484), s.Top(r2+9), s.Width(80), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label("每日喝水目标")

	rule60(&t, x+24, r2+52, w-48)

	// 行 3：单杯容量
	r3 := r2 + 70
	label60("单杯容量（mL）", x+24, r3+8, 13, t.text, 500, 130)
	servOpts := []int{200, 250, 330, 500}
	servSel := -1
	for i, v := range servOpts {
		if fServ.text == strconv.Itoa(v) {
			servSel = i
		}
	}
	chipSelectRow60(&t, "hyd-serv", []string{"200", "250", "330", "500"}, servSel, x+166, r3+2, 290, 32, 8, func(i int) {
		fServ.text = strconv.Itoa(servOpts[i])
		if gl, _, ok := hydrationAmounts(fGoal.text, fServ.text); ok {
			a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "goalMl": gl, "servingMl": servOpts[i]})
		}
		a.requestRebuild()
	})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+474), s.Top(r3+2), s.Width(100), s.Height(32), s.Radius(8), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).IgnoreInput(true)
	servSig := ui.NewSignal(fServ.text)
	_ = ui.TextInputBase(servSig).
		OnChange(func() {
			fServ.text = servSig.Peek()
			a.requestRebuild()
		}).
		MaxLength(5).Style(s.Position(s.Absolute), s.Left(x+484), s.Top(r3+9), s.Width(80), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label("单杯容量")

	gVal, sVal, okAmount := hydrationAmounts(fGoal.text, fServ.text)
	Button60(&t, "保存目标杯量", x+w-156, planY+planH-56, 132, 36, "保存计划配置", "", 0, okAmount && (available || !a.Connected), func() {
		payload := map[string]any{"id": "hydration", "goalMl": gVal, "servingMl": sVal}
		if okMin {
			payload["minutes"] = vMin
		}
		a.command("reminderPluginConfigure", payload)
	})
	label60("支持直接点选常用阈值或输入 1–10000 mL 自定义量后保存。", x+24, planY+planH-46, 12, t.muted, 400, w-200)
	return planY + planH
}

// ---------------------------------------------------------------------------
// 久坐提醒（PageSedentary60）

func (a *App) sedentary60Page(x, y, w float32) float32 {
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
	card60(&t, x, y, w, topH, 16)
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+22), s.Top(y+30), s.Width(48), s.Height(48), s.Radius(14), s.Background(AlphaCol(t.focus, 0.14))).IgnoreInput(true).Children(func() {
		icon60("stand", 14, 14, 20, t.focus)
	})
	heading60("久坐起身提醒", x+84, y+26, 17, t.text, 240)
	stateText := fmt.Sprintf("未开启定时 · 当前设定连续工作 %.0f 分钟后提醒放松", mins)
	if on {
		stateText = fmt.Sprintf("守护运行中 · 每连续用机 %.0f 分钟温和弹出灵动岛提醒", mins)
	}
	label60(stateText, x+84, y+54, 13, t.secondary, 400, w-220)
	toggle60(&t, x+w-64, y+42, on, func() {
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "enabled": !on})
	})

	// 中部提醒节奏设定卡
	cfgY := y + topH + 16
	cfgH := float32(174)
	card60(&t, x, cfgY, w, cfgH, 16)
	heading60("连续工作计时阈值", x+24, cfgY+20, 15, t.text, 240)
	label60("建议每 45 分钟起身活动；当系统锁屏或检测到离席时将自动重新开始计时。", x+24, cfgY+46, 12, t.secondary, 400, w-48)

	opts := []int{30, 45, 60, 90}
	sel := -1
	for i, v := range opts {
		if f.text == strconv.Itoa(v) {
			sel = i
		}
	}
	chipSelectRow60(&t, "sed-min", []string{"30 分钟", "45 分钟", "60 分钟", "90 分钟"}, sel, x+24, cfgY+86, 360, 36, 10, func(i int) {
		f.text = strconv.Itoa(opts[i])
		a.command("reminderPluginConfigure", map[string]any{"id": "sedentary", "minutes": opts[i]})
		a.requestRebuild()
	})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+404), s.Top(cfgY+86), s.Width(116), s.Height(36), s.Radius(8), s.Background(Col(t.inset)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).IgnoreInput(true)
	sedSig := ui.NewSignal(f.text)
	_ = ui.TextInputBase(sedSig).
		OnChange(func() {
			f.text = sedSig.Peek()
			a.requestRebuild()
		}).
		MaxLength(4).Style(s.Position(s.Absolute), s.Left(x+416), s.Top(cfgY+95), s.Width(92), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).Label("久坐分钟")
	v, okMin := reminderMinutes(f.text)
	Button60(&t, "保存久坐间隔", x+534, cfgY+86, 104, 36, "保存设置", "", 0, okMin && (available || !a.Connected), func() {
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
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, tip := range tips {
		tx := x + float32(i)*(tw+gap)
		card60(&t, tx, tipsY, tw, tipsH, 16)
		// TODO(mygo 1.0): .Left(tx + 20) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(tipsY + 22) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(tip.tint)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(tx+20), s.Top(tipsY+22), s.Width(8), s.Height(8), s.Radius(4), s.Background(Col(tip.tint))).IgnoreInput(true)
		heading60(tip.title, tx+36, tipsY+18, 14, t.text, tw-54)
		label60(tip.body, tx+20, tipsY+52, 12, t.secondary, 400, tw-40)
	}
	return tipsY + tipsH
}
