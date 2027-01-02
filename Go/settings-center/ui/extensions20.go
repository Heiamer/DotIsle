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
// 智能邮箱（PageMail60）尚未接入账户时的极简接入页；接入后由 mailClient60 占满页面。

func (a *App) mail20Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	cardW := min(float32(680), w)
	cx := x + (w-cardW)/2
	return a.mailAccountsCard20(&t, &a.mail, cx, y, cardW)
}

func (a *App) mailAccountsCard20(t *tokens60, m *mailState, x, y, w float32) float32 {
	const h float32 = 404
	card60(t, x, y, w, h, themes.RadiusCard60)

	heading60("快速接入邮箱", x+22, y+20, 16, t.text, 180)
	label60("自动配置 11 家主流邮箱，新邮件与验证码直达灵动岛", x+22, y+44, 12, t.secondary, 400, w-138).Style(s.Overflow(s.Clip))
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
		px, py := x+14, y+80+float32(i)*68
		if i != 0 {
			rule60(t, x+22, py-2, w-44)
		}
		box := ui.ButtonBase().Key("mail20-pv-"+strconv.Itoa(i)).Style(s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pw), s.Height(ph), s.Radius(themes.RadiusInset60), s.Hover(s.Background(Col(t.rowActive))), s.Cursor(s.CursorPointer)).Label("登录 " + pv.name)
		box.OnClick(func() {
			m.clearForm()
			m.server = pv.domain
			m.adding, m.managing, m.status = true, false, ""
			a.mailOpen = true
			a.Refresh()
		})
		box.Children(func() {
			ui.Box().Style(s.Position(s.Absolute), s.Left(8), s.Top(14), s.Width(36), s.Height(36), s.Radius(10), s.Background(AlphaCol(pv.dot, .12))).IgnoreInput(true)
			icon60("mail", 16, 22, 20, pv.dot).IgnoreInput(true)
			heading60(pv.name, 58, 10, 14, t.text, pw-98).IgnoreInput(true)
			label60(pv.hint, 58, 34, 12, t.secondary, 400, pw-98).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			icon60("chevron_right", pw-30, 24, 16, t.muted).IgnoreInput(true)
		})
	}
	rule60(t, x+22, y+h-44, w-44)
	label60("请使用邮箱授权码登录 · 凭据仅经 Windows DPAPI 本机隔离加密保存，支持完整文件夹与双向同步", x+22, y+h-30, 11.5, t.muted, 400, w-44).Style(s.Overflow(s.Clip))
	return y + h
}

// ---------------------------------------------------------------------------
// 健康提醒 2.0（合并喝水提醒 PageHydration60 与久坐提醒 PageSedentary60）
