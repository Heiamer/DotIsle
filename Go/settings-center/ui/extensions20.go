// DotIsle 2.0 × COUI 17 扩展功能页重做：
// 1. 邮箱接入页（mail20Page）：左侧选择服务商，右侧说明用途。
package ui

import (
	"strconv"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// ---------------------------------------------------------------------------
// 智能邮箱（PageMail60）尚未接入账户时的接入页；接入后由 mailClient60 占满页面。

func (a *App) mail20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	const gap, introH float32 = 16, 388
	cursor := y
	if w >= 780 {
		leftW := (w - gap) * .48
		left := a.mailAccountsCard20(&t, &a.mail, x, cursor, leftW)
		cursor = max(left, a.mailShowcaseCard20(&t, &a.mail, x+leftW+gap, cursor, w-gap-leftW, introH)) + gap
	} else {
		cursor = a.mailAccountsCard20(&t, &a.mail, x, cursor, w) + gap
		cursor = a.mailShowcaseCard20(&t, &a.mail, x, cursor, w, introH) + gap
	}
	return a.mailGuideFooter20(&t, x, cursor, w)
}

// mailShowcaseCard20 说明接入后能做什么。
func (a *App) mailShowcaseCard20(t *tokens60, m *mailState, x, y, w, h float32) float32 {
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60("在点屿里收发邮件", x+22, y+20, 16, t.text, 180)
	chip60(t, "IMAP + TLS SMTP", x+w-134, y+20, 112, 22, t.blue, false)
	label60("和常用的邮件软件一样使用，新邮件还会显示在灵动岛", x+22, y+44, 12, t.secondary, 400, w-44).Style(s.Overflow(s.Clip))
	rule60(t, x+20, y+74, w-40)

	features := [4]struct {
		icon, title, desc string
		tone              uint32
	}{
		{"inbox", "完整的文件夹", "收件箱、草稿箱、已发送、垃圾邮件和自建文件夹", t.blue},
		{"search", "查找全部邮件", "由邮箱服务器查找发件人、主题和正文", t.green},
		{"edit", "写信、回复、转发", "支持抄送、密送、附件和草稿", t.orange},
		{"bolt", "新邮件与验证码上岛", "点击通知直接阅读，验证码一键复制", t.focus},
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
	label60("需要邮箱的授权码，不是登录密码", x+22, footY+8, 12, t.muted, 400, w-156).Style(s.Overflow(s.Clip))
	Button60(t, "立即接入邮箱", x+w-124, footY, 104, 32, "立即接入", "plus", ButtonKindPrimary, true, func() {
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

	heading60("快速接入邮箱", x+22, y+20, 16, t.text, 180)
	label60("自动推导 11 家主流邮箱的 IMAP 与 SMTP 收发参数", x+22, y+44, 12, t.secondary, 400, w-138).Style(s.Overflow(s.Clip))
	Button60(t, "手动配置 IMAP", x+w-116, y+18, 94, 30, "手动配置", "", 1, true, func() {
		m.clearForm()
		m.adding, m.managing, m.status = true, false, ""
		a.mailOpen = true
		a.Refresh()
	}).Label("手动配置 IMAP")

	providers := [4]struct {
		name, domain, hint string
		dot                uint32
	}{
		{"QQ 邮箱", "imap.qq.com", "QQ / Foxmail · 16 位授权码即开即收发", 0x0080FF},
		{"网易 163 / 126 / Yeah", "imap.163.com", "自动配置安全 IMAP 与 465 TLS 发信", 0xDB382C},
		{"Outlook / 微软", "outlook.office365.com", "支持个人与企业邮箱 · STARTTLS 发信", 0x00A1FF},
		{"更多主流与企业邮箱", "", "Gmail / iCloud / 阿里云 / 新浪 / 139 / 189", 0x5A47FF},
	}
	pw := w - 28
	const ph float32 = 64
	for i, pv := range providers {
		pv := pv
		px, py := x+14, y+82+float32(i)*68
		if i != 0 {
			rule60(t, x+22, py-2, w-44)
		}
		box := ui.ButtonBase().Key("mail20-pv-"+strconv.Itoa(i)).Style(s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pw), s.Height(ph), s.Radius(themes.RadiusInset60), s.Hover(s.Background(Col(t.rowActive))), s.Cursor(s.CursorPointer)).Label("登录 " + pv.name)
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

func (a *App) mailGuideFooter20(t *tokens60, x, y, w float32) float32 {
	h := float32(96)
	if w < 740 {
		h = 224
	}
	card60(t, x, y, w, h, themes.RadiusCard60)
	steps := [3]struct{ num, title, desc string }{
		{"1", "开启 IMAP / SMTP 授权码", "在网页版邮箱开启服务，使用授权码更安全"},
		{"2", "本机 DPAPI 隔离加密", "凭据仅当前 Windows 用户隔离保存，无云端中转"},
		{"3", "双向同步与原生 TLS 发信", "已读、星标、移动和删除都会同步到邮箱服务器"},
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
