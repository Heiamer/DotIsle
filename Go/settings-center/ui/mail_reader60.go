package ui

import (
	"fmt"
	"path/filepath"
	"regexp"
	"slices"
	"strings"

	"dotisle/settings/mailbox"
	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	mailLetterScrollKey        = "mail-letter-body"
	mailComposeAttachScrollKey = "mail-compose-attachments"
	mailQuickReplyBarH60       = float32(60)
)

// targets are the messages a toolbar button acts on.
func (m *mailState) targets() []uint32 {
	var out []uint32
	for uid := range m.picked {
		out = append(out, uid)
	}
	slices.Sort(out)
	if len(out) == 0 && m.read != nil {
		out = []uint32{m.read.message.UID}
	}
	return out
}

func (a *App) mailReader60(t *tokens60, entry *mailAccountState, x, w, h float32, back bool) {
	m := &a.mail
	// 右侧沉浸画布底色，凸显居中信纸卡片的真实桌面邮件客户端层次
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(0), s.Width(w), s.Height(h), s.Background(Col(t.canvas))).IgnoreInput(true)

	if m.composing {
		a.mailCompose60(t, x, w, h)
		return
	}
	left := x + 16
	if back {
		shellIconButton60(t, "mail-back", "返回邮件列表", "arrow_back", left, 10, 32, func() {
			m.closeRead()
			a.Refresh()
		})
		left += 38
	}
	uids := m.targets()
	if len(uids) == 0 {
		mid := h/2 - 74
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(x+w/2-34), s.Top(mid), s.Width(68), s.Height(68), s.Radius(34),
			s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t),
		).IgnoreInput(true)
		icon60("mail", x+w/2-16, mid+18, 32, t.blue).IgnoreInput(true)
		centered60("选择一封邮件阅读", x, mid+84, w, 24, 15.5, t.text, 600)
		centered60("↑ ↓ 切换邮件 · Delete 删除 · Ctrl+N 写邮件", x, mid+112, w, 20, 12.5, t.secondary, 400)
		return
	}
	// 顶部统一卡片工具栏
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(0), s.Width(w), s.Height(mailToolbarH60), s.Background(Col(t.surface))).IgnoreInput(true)
	a.mailToolbar60(t, entry, uids, left, x+w-16)
	rule60(t, x, mailToolbarH60-1, w)
	if len(m.picked) > 0 {
		mid := h/2 - 50
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(x+w/2-28), s.Top(mid-18), s.Width(56), s.Height(56), s.Radius(28),
			s.Background(activeFill60(t)),
		).IgnoreInput(true)
		icon60("check", x+w/2-12, mid-2, 24, t.blue).IgnoreInput(true)
		centered60(fmt.Sprintf("已选择 %d 封邮件", len(uids)), x, mid+52, w, 26, 16, t.text, 600)
		centered60("使用上方工具栏进行批量已读、星标、移动或删除。", x, mid+82, w, 20, 12.5, t.secondary, 400)
		return
	}

	// 非草稿邮件在底部提供原生邮箱客户端标志性的「快速回复栏」
	showQuickReply := entry.role() != mailbox.RoleDrafts && m.read != nil && h > mailToolbarH60+mailQuickReplyBarH60+180
	letterH := h - mailToolbarH60
	if showQuickReply {
		letterH -= mailQuickReplyBarH60
	}
	a.mailLetter60(t, m.read, x, mailToolbarH60, w, letterH)
	if showQuickReply {
		a.mailQuickReplyBar60(t, m.read.message, x, h-mailQuickReplyBarH60, w, mailQuickReplyBarH60)
	}
}

func (a *App) mailQuickReplyBar60(t *tokens60, msg mailbox.Message, x, y, w, h float32) {
	m := &a.mail
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Background(Col(t.surface))).IgnoreInput(true)
	rule60(t, x, y, w)
	pad := float32(20)
	innerW := min(w-2*pad, 840)
	startX := x + (w-innerW)/2
	const fwdW float32 = 76
	replyW := max(140, innerW-fwdW-10)
	prompt := fmt.Sprintf("快速回复 %s…", mailFromShort(msg.From))
	trigger := ui.ButtonBase().Key("mail-quick-reply").Label("快速回复").Style(
		s.Position(s.Absolute), s.Left(startX), s.Top(y+12), s.Width(replyW), s.Height(36),
		s.Radius(18), s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t),
		s.Hover(s.BorderColor(Col(t.blue))), s.Cursor(s.CursorPointer),
	)
	trigger.OnClick(wrapClick(func() {
		m.openComposeReply(msg)
		a.Refresh()
	}))
	trigger.Children(func() {
		icon60("reply", 14, 10, 16, t.secondary).IgnoreInput(true)
		label60(prompt, 38, 9, 13, t.secondary, 400, replyW-52).IgnoreInput(true)
	})
	Button60(t, "mail-quick-forward", startX+replyW+10, y+14, fwdW, 32, "转发", "forward", ButtonKindSecondary, true, func() {
		m.forward(msg)
		a.Refresh()
	}).Label("快速转发")
}

func (a *App) mailToolbar60(t *tokens60, entry *mailAccountState, uids []uint32, left, right float32) {
	m := &a.mail
	unread, starred := false, true
	for _, msg := range entry.messages {
		if slices.Contains(uids, msg.UID) {
			unread = unread || msg.Unread
			starred = starred && msg.Flagged
		}
	}
	single := len(m.picked) == 0
	labels := right-left > 560
	placeEnabled := func(key, text, icon string, kind int, keepText, enabled bool, run func()) {
		shown := text
		if !labels && !keepText {
			shown = ""
		}
		width := float32(34)
		if shown != "" {
			width = buttonW60(shown, icon)
		}
		if left+width > right {
			return
		}
		Button60(t, "mail-act-"+key, left, 10, width, 32, shown, icon, kind, enabled, run).Label(text).Tooltip(text)
		left += width + 6
	}
	place := func(key, text, icon string, kind int, keepText bool, run func()) {
		placeEnabled(key, text, icon, kind, keepText, true, run)
	}
	if single && entry.role() == mailbox.RoleDrafts {
		ready := m.read.canEditDraft() && !m.sending
		btnText := "继续编辑"
		if m.read != nil && !m.read.loaded {
			btnText = "加载中…"
			if m.read.loadErr {
				btnText = "无法编辑"
			}
		}
		placeEnabled("edit", btnText, "edit", ButtonKindPrimary, true, ready, func() { a.editDraft(m.read) })
	} else if single {
		msg := m.read.message
		place("reply", "回复", "reply", ButtonKindPrimary, true, func() { m.openComposeReply(msg) })
		if strings.Contains(msg.To+msg.Cc, ",") || msg.Cc != "" {
			place("reply-all", "回复全部", "reply_all", ButtonKindSecondary, false, func() { m.reply(msg, true) })
		}
		place("forward", "转发", "forward", ButtonKindSecondary, false, func() { m.forward(msg) })
	}
	// 主操作与管理动作之间的视觉竖分隔线
	if single && left+14 < right {
		ui.Box().Style(s.Position(s.Absolute), s.Left(left+2), s.Top(16), s.Width(1), s.Height(20), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
		left += 12
	}
	purge := slices.Equal(m.purge, uids)
	trash := entry.folderFor(mailbox.RoleTrash)
	final := trash == "" || trash == entry.box()
	place("delete", boolText(final, "彻底删除", "删除"), "delete", boolKind(purge), purge, func() { a.trashMail(entry, uids) })
	labels = false
	if archive := entry.folderFor(mailbox.RoleArchive); archive != "" && archive != entry.box() {
		place("archive", "归档", "archive", ButtonKindSecondary, false, func() { a.moveMail(entry, uids, archive) })
	}
	place("seen", boolText(unread, "标为已读", "标为未读"), boolText(unread, "mail_open", "mail"), ButtonKindSecondary, false, func() { a.markMail(entry, uids, unread) })
	place("star", boolText(starred, "取消星标", "加星标"), "star", boolKind60(starred), false, func() { a.starMail(entry, uids, !starred) })
	if left+88 <= right && len(entry.folders) > 1 {
		a.popoverMenu60("mail-act-move", "移动到", "移动到", func(menu *ui.Menu) {
			a.mailMoveMenu60(menu, entry, uids)
		}).Style(s.Position(s.Absolute), s.Left(left), s.Top(10), s.Width(88), s.Height(32))
	}
}

func boolKind(primary bool) int {
	if primary {
		return ButtonKindPrimary
	}
	return ButtonKindSecondary
}

func boolKind60(on bool) int {
	if on {
		return ButtonKindChipOn
	}
	return ButtonKindSecondary
}

var mailLinkRe = regexp.MustCompile(`https?://[^\s<>"'，。；！？、（）【】《》]+`)

func mailLinks(text string) []string {
	var out []string
	for _, link := range mailLinkRe.FindAllString(text, -1) {
		if link = strings.TrimRight(link, ".,;:!?)]}"); !slices.Contains(out, link) {
			out = append(out, link)
		}
	}
	return out
}

// mailLetter60 在独立圆角信纸卡片内呈现邮件信头、发件人头像、验证码、附件与舒适正文。
func (a *App) mailLetter60(t *tokens60, read *mailRead, x, y, w, h float32) {
	const outerPad float32 = 18
	const cardPad float32 = 26
	msg := read.message
	cardW := min(w-2*outerPad, 840)
	inner := max(240, cardW-2*cardPad)
	text := a.mail.readText(msg.UID)
	scroll := a.namedScroll(mailLetterScrollKey)
	readKey := fmt.Sprintf("%s:%d", read.account.account.ID(), msg.UID)
	if a.mail.lastReadScrollKey != readKey {
		a.mail.lastReadScrollKey = readKey
		scroll.ScrollTo(0, 0)
	}
	view := ui.ScrollView().Key(mailLetterScrollKey).TrackScroll(scroll).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h))
	if a.Win != nil {
		attachSmoothWheel(&view, scroll, 2.2)
	}
	name := mailFromShort(msg.From)
	senderAddr := mailSenderAddress(msg)
	avCol := mailAvatarColor60(name + senderAddr)

	view.Children(func() {
		// 居中圆角信纸卡片，与外围画布拉出真正桌面邮件客户端层次
		sidePad := max(outerPad, (w-cardW)/2)
		ui.Box().Style(s.Width(w), s.Padding(outerPad, sidePad)).Children(func() {
			sheet := ui.Box().Style(
				s.Width(cardW), s.Padding(24, cardPad), s.Radius(themes.RadiusCard60),
				s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t),
			)
			if !t.highContrast && !t.dark {
				sheet.Style(s.Shadow(s.BoxShadow{Y: 2, Blur: 10, Color: AlphaCol(0x0F172A, 0.04)}))
			}
			sheet.Children(func() {
				// 1. 邮件主题行
				ui.Text(mailSubject(msg)).Style(s.Width(inner), s.Font(UIFont), s.FontSize(20), s.FixedLineHeight(28), s.FontWeight(600), s.TextColor(Col(t.text))).Selectable()

				// 2. 发件人信息区（彩色圆头像 + 姓名/地址 + 日期 + 收件人/抄送）
				headerH := float32(76)
				if msg.Cc != "" {
					headerH = 94
				}
				ui.Box().Style(s.Width(inner), s.Height(headerH)).Children(func() {
					ui.Box().Style(
						s.Position(s.Absolute), s.Left(0), s.Top(16), s.Width(42), s.Height(42), s.Radius(21),
						s.Background(AlphaCol(avCol, boolFloat(t.dark, 0.28, 0.14))),
					).IgnoreInput(true)
					centered60(mailAvatarInitial60(name), 0, 16, 42, 42, 16, avCol, 600).IgnoreInput(true)

					nameW := min(inner-56-160, textWidth60(name, 14.5)+8)
					label60(name, 54, 15, 14.5, t.text, 600, max(60, nameW)).Tooltip(msg.From)
					if senderAddr != "" && !strings.EqualFold(senderAddr, name) {
						addrX := 54 + max(60, nameW) + 6
						if addrW := inner - 156 - addrX; addrW > 60 {
							label60("<"+senderAddr+">", addrX, 17, 12, t.muted, 400, addrW).Style(s.Overflow(s.Clip)).Tooltip(msg.From)
						}
					}
					if !msg.Date.IsZero() {
						rightLabel60(msg.Date.Local().Format("2006-01-02 15:04"), inner-152, 16, 152, 12, t.muted, false)
					}
					toLine := boolText(msg.To == "", senderAddr, "收件人："+msg.To)
					label60(toLine, 54, 39, 12, t.secondary, 400, inner-54).Style(s.Overflow(s.Clip)).Tooltip(toLine)
					if msg.Cc != "" {
						label60("抄送："+msg.Cc, 54, 57, 12, t.muted, 400, inner-54).Style(s.Overflow(s.Clip)).Tooltip("抄送：" + msg.Cc)
					}
					rule60(t, 0, headerH-1, inner)
				})

				// 3. 验证码醒目高亮卡片
				if code := read.extractedCode; code != "" {
					ui.Box().Style(
						s.Width(inner), s.Height(52), s.Margin(14, 0, 6, 0), s.Radius(themes.RadiusInset60),
						s.Background(activeFill60(t)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.blue, 0.25)),
					).Children(func() {
						icon60("key_round", 14, 17, 18, t.blue).IgnoreInput(true)
						label60("验证码", 40, 17, 13, t.secondary, 500, 48)
						heading60(code, 92, 13, 19, t.blue, inner-180)
						Button60(t, "复制正文验证码", inner-76, 10, 64, 32, "复制", "", ButtonKindPrimary, true, func() {
							if copyTextToClipboard(code) {
								a.pushToast("已复制验证码")
							}
						}).Label("复制正文验证码")
					})
				}

				// 4. 附件列表
				a.mailAttachments60(t, read, inner)

				// 5. 邮件正文
				if read.status != "" {
					ui.Box().Style(s.Width(inner), s.Height(80)).Children(func() { label60(read.status, 0, 24, 13.5, t.secondary, 400, inner) })
					return
				}
				ui.Box().Style(s.Width(inner), s.Margin(16, 0, 8, 0)).Children(func() {
					ui.Text(text).Style(s.Width(inner), s.Font(UIFont), s.FontSize(14.5), s.FixedLineHeight(25), s.TextColor(Col(t.text))).Label("邮件正文").Selectable()
				})
				a.mailLinks60(t, mailLinks(text), inner)

				// 6. 网页版查看入口（当用户想看富文本图片时一键直达）
				if site := mailbox.WebmailURL(read.account.account.Address); site != "" {
					ui.Box().Style(s.Width(inner), s.Height(58)).Children(func() {
						rule60(t, 0, 14, inner)
						label60("当前为安全纯文本视图，查看内嵌图片或复杂排版可打开网页版。", 0, 30, 12, t.muted, 400, inner-116)
						Button60(t, "打开网页邮箱", inner-108, 22, 108, 32, "打开网页版", "", ButtonKindText, true, func() {
							if err := quotaOpenLogin(site); err != nil {
								a.pushToast(err.Error())
							}
						}).Label("打开网页邮箱")
					})
				}
			})
		})
	})
}

func (a *App) mailAttachments60(t *tokens60, read *mailRead, w float32) {
	if len(read.attachments) == 0 {
		return
	}
	ui.Box().Style(s.Width(w), s.Margin(12, 0, 0, 0)).Children(func() {
		for i, file := range read.attachments {
			file := file
			ui.Box().Style(
				s.Width(w), s.Height(46), s.Margin(0, 0, 8, 0), s.Radius(themes.RadiusInset60),
				s.Background(Col(t.inset)), s.BorderWidth(1), hairline60(t),
			).Children(func() {
				icon60("paperclip", 14, 15, 16, t.blue).IgnoreInput(true)
				label60(file.Name, 40, 14, 13, t.text, 500, w-40-190).Tooltip(file.Name)
				rightLabel60(formatBytesShort60(float64(file.Size)), w-186, 15, 90, 12, t.muted, false)
				Button60(t, fmt.Sprintf("mail-file-%d", i), w-80, 7, 68, 32, "保存", "", ButtonKindSecondary, true, func() { a.saveMailAttachment(read, file) }).Label("保存附件 " + file.Name)
			})
		}
	})
}

// mailLinks60 lists the links in full, so the address is seen before opening.
func (a *App) mailLinks60(t *tokens60, links []string, w float32) {
	if len(links) == 0 {
		return
	}
	ui.Box().Style(s.Width(w), s.Height(40)).Children(func() {
		label60("邮件中的链接（点击用浏览器打开）", 0, 16, 12, t.secondary, 600, w)
	})
	for i, link := range links[:min(len(links), 12)] {
		link := link
		ui.ButtonBase().Key(fmt.Sprintf("mail-link-%d", i)).Label("打开链接 "+link).Tooltip(link).Style(s.Width(w), s.Height(28), s.Radius(6), s.Hover(s.Background(hoverFill60(t))), s.Cursor(s.CursorPointer)).OnClick(func() {
			if err := quotaOpenLogin(link); err != nil {
				a.pushToast(err.Error())
			}
		}).Children(func() { label60(link, 6, 5, 12.5, t.blue, 400, w-12).IgnoreInput(true) })
	}
}

// ---------------------------------------------------------------------------
// Compose (居中专业信纸卡片写信区)

const (
	mailComposeFootH60      float32 = 56
	mailComposeAttachRowH60 float32 = 34
	mailComposeAttachMaxH60 float32 = 136
	mailComposeMinBodyH60   float32 = 120
	mailComposeBodyPadY60   float32 = 12
)

// mailComposeLayout60 计算写信面板中附件区、正文区与底部发送栏的严格不重叠几何布局。
func mailComposeLayout60(y, h float32, attachCount int) (attachTop, attachH, bodyTop, bodyH, footTop float32) {
	footTop = max(0, h-mailComposeFootH60)
	avail := max(0, footTop-y)
	attachTop = y
	if attachCount > 0 {
		contentH := float32(attachCount) * mailComposeAttachRowH60
		maxAttachH := min(mailComposeAttachMaxH60, max(0, avail-(mailComposeMinBodyH60+2*mailComposeBodyPadY60)))
		if maxAttachH == 0 && avail > 80 {
			maxAttachH = min(float32(68), avail*0.35)
		}
		attachH = min(contentH, maxAttachH)
	}
	bodyTop = attachTop + attachH + mailComposeBodyPadY60
	bodyH = max(0, footTop-bodyTop-mailComposeBodyPadY60)
	return attachTop, attachH, bodyTop, bodyH, footTop
}

func (a *App) mailCompose60(t *tokens60, x, w, h float32) {
	m := &a.mail
	entry := m.account(m.composeFrom)
	// 整块写信面板使用纯净信纸卡片底色，与三栏邮箱风格完全统一
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(0), s.Width(w), s.Height(h), s.Background(Col(t.surface))).IgnoreInput(true)

	title := "写邮件"
	if m.composeInReplyTo != "" {
		title = "回复邮件"
	}
	heading60(title, x+22, 15, 16, t.text, 92)
	if entry != nil {
		chip60(t, "发件人："+entry.account.Address, x+116, 15, min(w-180, textWidth60("发件人："+entry.account.Address, 11.5)+20), 22, t.secondary, false)
	}
	shellIconButton60(t, "mail-compose-hide", "收起，稍后继续写", "close", x+w-44, 10, 32, func() {
		if m.composing = false; !m.composeDirty() && !m.sending {
			m.closeCompose()
		}
		a.Refresh()
	})
	rule60(t, x, mailToolbarH60-1, w)

	y := mailToolbarH60
	field := func(label, hint string, value *string, trailing float32) {
		label60(label, x+22, y+12, 13, t.secondary, 500, 56)
		text := a.namedStringSignal("mail-"+label, *value)
		ui.Effect(func() { *value = text.Get() })
		ui.TextInputBase(text).Placeholder(hint).Disabled(m.sending).Style(s.Position(s.Absolute), s.Left(x+78), s.Top(y+9), s.Width(w-100-trailing), s.Height(24), s.FixedLineHeight(24),
			s.Font(UIFont), s.FontSize(13.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label(label)
		rule60(t, x+22, y+41, w-44)
		y += 42
	}
	more := float32(0)
	if !m.composeMore {
		more = 96
		Button60(t, "mail-cc", x+w-112, y+6, 92, 30, "抄送 / 密送", "", ButtonKindText, true, func() { m.composeMore = true })
	}
	field("收件人", "多个地址用逗号分隔", &m.composeTo, more)
	if m.composeMore {
		field("抄送", "", &m.composeCc, 0)
		field("密送", "其他收件人看不到", &m.composeBcc, 0)
	}
	field("主题", "输入邮件主题", &m.composeSubject, 0)
	attachTop, attachH, bodyTop, bodyH, footTop := mailComposeLayout60(y, h, len(m.composeFiles))
	if len(m.composeFiles) > 0 && attachH > 0 {
		attachScroll := a.namedScroll(mailComposeAttachScrollKey)
		attachView := ui.ScrollView().Key(mailComposeAttachScrollKey).TrackScroll(attachScroll).Style(
			s.Position(s.Absolute), s.Left(x), s.Top(attachTop), s.Width(w), s.Height(attachH),
		)
		if a.Win != nil {
			attachSmoothWheel(&attachView, attachScroll, 1.8)
		}
		attachView.Children(func() {
			contentH := float32(len(m.composeFiles)) * mailComposeAttachRowH60
			ui.Box().Style(s.Width(w), s.Height(contentH)).Children(func() {
				for i, path := range m.composeFiles {
					rowY := float32(i) * mailComposeAttachRowH60
					icon60("paperclip", 22, rowY+10, 15, t.blue).IgnoreInput(true)
					label60(filepath.Base(path), 46, rowY+8, 13, t.text, 400, w-124).Tooltip(path)
					idx := i
					Button60(t, fmt.Sprintf("mail-unattach-%d", idx), w-74, rowY+3, 52, 28, "移除", "", ButtonKindText, !m.sending, func() {
						if idx >= 0 && idx < len(m.composeFiles) {
							m.composeFiles = slices.Delete(m.composeFiles, idx, idx+1)
						}
					}).Label("移除附件 " + filepath.Base(path))
				}
			})
		})
		rule60(t, x+22, attachTop+attachH-1, w-44)
	}

	body := a.namedStringSignal("mail-body", m.composeBody)
	ui.Effect(func() { m.composeBody = body.Get() })
	ui.TextAreaBase(body).Placeholder("输入邮件正文…").Disabled(m.sending).Style(s.Position(s.Absolute), s.Left(x+22), s.Top(bodyTop), s.Width(w-44), s.Height(bodyH),
		s.Font(UIFont), s.FontSize(14), s.FixedLineHeight(24), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label("邮件正文")

	rule60(t, x, footTop, w)
	foot, left := footTop+12, x+22
	place := func(label, text, icon string, kind int, run func()) {
		width := buttonW60(text, icon)
		Button60(t, label, left, foot, width, 32, text, icon, kind, !m.sending, run).Label(label)
		left += width + 8
	}
	place("发送邮件", boolText(m.sending, "正在处理…", "发送"), "send", ButtonKindPrimary, a.sendComposedMail)
	place("添加附件", "附件", "paperclip", ButtonKindSecondary, a.attachMailFile)
	if entry != nil && entry.folderFor(mailbox.RoleDrafts) != "" {
		place("存为草稿", "存草稿", "file_pen", ButtonKindSecondary, a.saveMailDraft)
	}
	text := boolText(m.discarding, "确认丢弃", "丢弃")
	width := buttonW60(text, "")
	Button60(t, "丢弃邮件", x+w-22-width, foot, width, 32, text, "", boolKind(m.discarding), !m.sending, func() {
		if m.composeDirty() && !m.discarding {
			m.discarding = true
			return
		}
		m.closeCompose()
	}).Label("丢弃邮件")
}
