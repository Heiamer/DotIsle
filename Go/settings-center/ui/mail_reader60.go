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
	if m.composing {
		a.mailCompose60(t, x, w, h)
		return
	}
	left := x + 12
	if back {
		shellIconButton60(t, "mail-back", "返回邮件列表", "arrow_back", left, 10, 32, func() {
			m.closeRead()
			a.Refresh()
		})
		left += 38
	}
	uids := m.targets()
	if len(uids) == 0 {
		mid := h/2 - 60
		icon60("mail", x+w/2-20, mid, 40, t.muted).IgnoreInput(true)
		centered60("选择一封邮件阅读", x, mid+54, w, 24, 15, t.text, 600)
		centered60("↑ ↓ 切换邮件，Delete 删除，Ctrl+N 写邮件", x, mid+84, w, 20, 12.5, t.secondary, 400)
		return
	}
	a.mailToolbar60(t, entry, uids, left, x+w-12)
	rule60(t, x, mailToolbarH60-1, w)
	if len(m.picked) > 0 {
		centered60(fmt.Sprintf("已选择 %d 封邮件", len(uids)), x, h/2-30, w, 26, 16, t.text, 600)
		centered60("用上方的按钮一起处理。", x, h/2+2, w, 20, 12.5, t.secondary, 400)
		return
	}
	a.mailLetter60(t, m.read, x, mailToolbarH60, w, h-mailToolbarH60)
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
	labels := right-left > 640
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
	if left+84 <= right && len(entry.folders) > 1 {
		ui.ButtonBase().Key("mail-act-move").Label("移动到").PopoverMenuButton(func(menu *ui.Menu) { a.mailMoveMenu60(menu, entry, uids) }).Style(
			s.Position(s.Absolute), s.Left(left), s.Top(10), s.Width(84), s.Height(32), s.Radius(themes.RadiusControl60), s.BorderWidth(1), hairline60(t),
			s.Background(Col(boolColor(t.dark, t.control, t.surface))), s.Hover(s.Background(hoverFill60(t))), s.Cursor(s.CursorPointer),
		).Children(func() {
			label60("移动到", 12, 6, 13, t.text, 500, 44).IgnoreInput(true)
			ui.Box().Style(s.Position(s.Absolute), s.Left(62), s.Top(9), s.Width(14), s.Height(14), s.Rotate(90)).IgnoreInput(true).Children(func() {
				icon60("chevron_right", 0, 0, 14, t.muted).IgnoreInput(true)
			})
		})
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

func (a *App) mailLetter60(t *tokens60, read *mailRead, x, y, w, h float32) {
	const pad float32 = 24
	msg, inner := read.message, min(w-2*pad, 820)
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
	view.Children(func() {
		ui.Box().Style(s.Width(w), s.Padding(20, pad)).Children(func() {
			ui.Text(mailSubject(msg)).Style(s.Width(inner), s.Font(UIFont), s.FontSize(19), s.FixedLineHeight(28), s.FontWeight(600), s.TextColor(Col(t.text))).Selectable()
			ui.Box().Style(s.Width(inner), s.Height(66)).Children(func() {
				name := mailFromShort(msg.From)
				ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(14), s.Width(38), s.Height(38), s.Radius(19), s.Background(activeFill60(t))).IgnoreInput(true)
				centered60(strings.ToUpper(string([]rune(name)[:1])), 0, 14, 38, 38, 15, t.blue, 600)
				label60(name, 50, 14, 14, t.text, 600, inner-50-150).Tooltip(msg.From)
				label60(boolText(msg.To == "", mailSenderAddress(msg), "收件人："+msg.To), 50, 35, 12, t.secondary, 400, inner-50).Tooltip("收件人：" + msg.To + "\n抄送：" + msg.Cc)
				if !msg.Date.IsZero() {
					rightLabel60(msg.Date.Local().Format("2006-01-02 15:04"), inner-150, 15, 150, 12, t.muted, false)
				}
			})
			if code := read.extractedCode; code != "" {
				ui.Box().Style(s.Width(inner), s.Height(48), s.Margin(0, 0, 14, 0), s.Radius(themes.RadiusInset60), s.Background(activeFill60(t))).Children(func() {
					label60("验证码", 14, 15, 13, t.secondary, 400, 48)
					heading60(code, 66, 12, 18, t.blue, inner-150)
					Button60(t, "复制正文验证码", inner-72, 8, 60, 32, "复制", "", ButtonKindPrimary, true, func() {
						if copyTextToClipboard(code) {
							a.pushToast("已复制验证码")
						}
					}).Label("复制正文验证码")
				})
			}
			a.mailAttachments60(t, read, inner)
			if read.status != "" {
				ui.Box().Style(s.Width(inner), s.Height(80)).Children(func() { label60(read.status, 0, 20, 13.5, t.secondary, 400, inner) })
				return
			}
			ui.Text(text).Style(s.Width(inner), s.Font(UIFont), s.FontSize(14), s.FixedLineHeight(24), s.TextColor(Col(t.text))).Label("邮件正文").Selectable()
			a.mailLinks60(t, mailLinks(text), inner)
			if site := mailbox.WebmailURL(read.account.account.Address); site != "" {
				ui.Box().Style(s.Width(inner), s.Height(64)).Children(func() {
					rule60(t, 0, 16, inner)
					label60("这里只显示文字，图片和排版请到网页版查看。", 0, 33, 12.5, t.secondary, 400, inner-116)
					Button60(t, "打开网页邮箱", inner-108, 26, 108, 32, "打开网页版", "", ButtonKindText, true, func() {
						if err := quotaOpenLogin(site); err != nil {
							a.pushToast(err.Error())
						}
					}).Label("打开网页邮箱")
				})
			}
		})
	})
}

func (a *App) mailAttachments60(t *tokens60, read *mailRead, w float32) {
	for i, file := range read.attachments {
		ui.Box().Style(s.Width(w), s.Height(46), s.Margin(0, 0, 8, 0), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).Children(func() {
			icon60("paperclip", 14, 15, 16, t.secondary).IgnoreInput(true)
			label60(file.Name, 40, 14, 13, t.text, 500, w-40-190).Tooltip(file.Name)
			rightLabel60(formatBytesShort60(float64(file.Size)), w-186, 15, 90, 12, t.muted, false)
			Button60(t, fmt.Sprintf("mail-file-%d", i), w-80, 7, 68, 32, "保存", "", ButtonKindSecondary, true, func() { a.saveMailAttachment(read, file) }).Label("保存附件 " + file.Name)
		})
	}
}

// mailLinks60 lists the links in full, so the address is seen before opening.
func (a *App) mailLinks60(t *tokens60, links []string, w float32) {
	if len(links) == 0 {
		return
	}
	ui.Box().Style(s.Width(w), s.Height(44)).Children(func() {
		label60("邮件中的链接（点击后用浏览器打开）", 0, 20, 12.5, t.secondary, 500, w)
	})
	for i, link := range links[:min(len(links), 12)] {
		ui.ButtonBase().Key(fmt.Sprintf("mail-link-%d", i)).Label("打开链接 "+link).Tooltip(link).Style(s.Width(w), s.Height(28), s.Cursor(s.CursorPointer)).OnClick(func() {
			if err := quotaOpenLogin(link); err != nil {
				a.pushToast(err.Error())
			}
		}).Children(func() { label60(link, 0, 5, 12.5, t.blue, 400, w).IgnoreInput(true) })
	}
}

// ---------------------------------------------------------------------------
// Compose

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
	title := "写邮件"
	if m.composeInReplyTo != "" {
		title = "回复邮件"
	}
	heading60(title, x+20, 15, 16, t.text, 90)
	if entry != nil {
		label60("发件人："+entry.account.Address, x+116, 18, 12, t.secondary, 400, w-116-60)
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
		label60(label, x+20, y+12, 13, t.secondary, 400, 56)
		text := a.namedStringSignal("mail-"+label, *value)
		ui.Effect(func() { *value = text.Get() })
		ui.TextInputBase(text).Placeholder(hint).Disabled(m.sending).Style(s.Position(s.Absolute), s.Left(x+76), s.Top(y+9), s.Width(w-96-trailing), s.Height(24), s.FixedLineHeight(24),
			s.Font(UIFont), s.FontSize(13.5), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label(label)
		rule60(t, x+20, y+41, w-40)
		y += 42
	}
	more := float32(0)
	if !m.composeMore {
		more = 96
		Button60(t, "mail-cc", x+w-110, y+6, 92, 30, "抄送 / 密送", "", ButtonKindText, true, func() { m.composeMore = true })
	}
	field("收件人", "多个地址用逗号分隔", &m.composeTo, more)
	if m.composeMore {
		field("抄送", "", &m.composeCc, 0)
		field("密送", "其他收件人看不到", &m.composeBcc, 0)
	}
	field("主题", "", &m.composeSubject, 0)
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
					icon60("paperclip", 20, rowY+10, 15, t.secondary).IgnoreInput(true)
					label60(filepath.Base(path), 44, rowY+8, 13, t.text, 400, w-120).Tooltip(path)
					idx := i
					Button60(t, fmt.Sprintf("mail-unattach-%d", idx), w-72, rowY+3, 52, 28, "移除", "", ButtonKindText, !m.sending, func() {
						if idx >= 0 && idx < len(m.composeFiles) {
							m.composeFiles = slices.Delete(m.composeFiles, idx, idx+1)
						}
					}).Label("移除附件 " + filepath.Base(path))
				}
			})
		})
		rule60(t, x+20, attachTop+attachH-1, w-40)
	}

	body := a.namedStringSignal("mail-body", m.composeBody)
	ui.Effect(func() { m.composeBody = body.Get() })
	ui.TextAreaBase(body).Placeholder("输入正文").Disabled(m.sending).Style(s.Position(s.Absolute), s.Left(x+20), s.Top(bodyTop), s.Width(w-40), s.Height(bodyH),
		s.Font(UIFont), s.FontSize(14), s.FixedLineHeight(24), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0)).Label("邮件正文")

	rule60(t, x, footTop, w)
	foot, left := footTop+12, x+20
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
	Button60(t, "丢弃邮件", x+w-20-width, foot, width, 32, text, "", boolKind(m.discarding), !m.sending, func() {
		if m.composeDirty() && !m.discarding {
			m.discarding = true
			return
		}
		m.closeCompose()
	}).Label("丢弃邮件")
}
