package ui

import (
	"context"
	"os"
	"regexp"
	"slices"
	"strings"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/mailbox"
	"github.com/egoist/mygo"
)

const mailPageSize = 5

// mailCodeRecord 保存本次运行期间从邮件提取到的验证码记录（仅存内存，退出即销毁，不落盘）。
type mailCodeRecord struct {
	Code       string
	Subject    string
	Account    string
	CapturedAt time.Time
}

var (
	mailOtpKeywordRe = regexp.MustCompile(`(?i)(验证码|校验码|动态码|安全码|口令|确认码|verification|verify|passcode|one-time|otp|security\s*code|auth\s*code|code)`)
	mailOtpDigitRe   = regexp.MustCompile(`\b([0-9]{4,8})\b`)
)

// extractMailOtpCode 从包含验证码语义的邮件主题或正文中提取 4-8 位数字验证码。
func extractMailOtpCode(subject, body string) string {
	combined := strings.TrimSpace(subject + "\n" + body)
	if combined == "" || !mailOtpKeywordRe.MatchString(combined) {
		return ""
	}
	if m := mailOtpDigitRe.FindStringSubmatch(subject); len(m) == 2 {
		return m[1]
	}
	if m := mailOtpDigitRe.FindStringSubmatch(body); len(m) == 2 {
		return m[1]
	}
	return ""
}

type mailState struct {
	ctx                                               context.Context
	cancel                                            context.CancelFunc
	accounts                                          []*mailAccountState
	codes                                             []mailCodeRecord
	activeID                                          string
	accountPage                                       int
	filterTab                                         int // 0=全部 1=未读 2=验证码 3=星标
	searchQuery                                       string
	inlineRead                                        bool
	composing, sending                                bool
	composeTo, composeSubject, composeBody            string
	composeInReplyTo                                  string
	deleteConfirmUID                                  uint32
	managing, adding, working, unreadable, confirming bool
	address, server, secret, status                   string
	read                                              *mailRead
}

func (m *mailState) recordCode(code, subject, account string, at time.Time) {
	if code == "" {
		return
	}
	// 避免同账户同验证码重复刷屏
	if len(m.codes) > 0 && m.codes[0].Code == code && m.codes[0].Account == account {
		return
	}
	rec := mailCodeRecord{Code: code, Subject: strings.TrimSpace(subject), Account: account, CapturedAt: at}
	m.codes = append([]mailCodeRecord{rec}, m.codes...)
	if len(m.codes) > 16 {
		m.codes = m.codes[:16]
	}
}

type mailAccountState struct {
	account     mailbox.Account
	ctx         context.Context
	cancel      context.CancelFunc
	refresh     chan struct{}
	status      string
	messages    []mailbox.Message
	unreadCount int
	validity    uint32
	page        int
	loaded      bool
}

type mailRead struct {
	account       *mailAccountState
	message       mailbox.Message
	validity      uint32
	cancel        context.CancelFunc
	status        string
	preview       *mailbox.SealedPreview
	extractedCode string
}

func isCodeLikeMessage(msg mailbox.Message) bool {
	return mailOtpKeywordRe.MatchString(msg.Subject)
}

func (m *mailState) totalUnread() int {
	total := 0
	for _, entry := range m.accounts {
		total += entry.unreadCount
	}
	return total
}

func (m *mailState) filteredMessages(entry *mailAccountState) []mailbox.Message {
	if entry == nil {
		return nil
	}
	q := strings.ToLower(strings.TrimSpace(m.searchQuery))
	if m.filterTab == 0 && q == "" {
		return entry.messages
	}
	out := make([]mailbox.Message, 0, len(entry.messages))
	for _, msg := range entry.messages {
		switch m.filterTab {
		case 1:
			if !msg.Unread {
				continue
			}
		case 2:
			if !isCodeLikeMessage(msg) {
				continue
			}
		case 3:
			if !msg.Flagged {
				continue
			}
		}
		if q != "" {
			if !strings.Contains(strings.ToLower(msg.Subject), q) &&
				!strings.Contains(strings.ToLower(msg.From), q) {
				continue
			}
		}
		out = append(out, msg)
	}
	return out
}

func (a *App) refreshAllMail() {
	for _, entry := range a.mail.accounts {
		select {
		case entry.refresh <- struct{}{}:
		default:
		}
	}
}

func (m *mailState) account(id string) *mailAccountState {
	for _, entry := range m.accounts {
		if entry.account.ID() == id {
			return entry
		}
	}
	return nil
}

func (m *mailState) active() *mailAccountState { return m.account(m.activeID) }

func (m *mailState) closeRead() {
	m.inlineRead = false
	m.deleteConfirmUID = 0
	if m.read != nil {
		if m.read.cancel != nil {
			m.read.cancel()
		}
		m.read = nil
	}
}

func (m *mailState) openComposeNew() {
	m.closeRead()
	m.composing = true
	m.sending = false
	m.composeTo = ""
	m.composeSubject = ""
	m.composeBody = ""
	m.composeInReplyTo = ""
}

func (m *mailState) openComposeReply(msg mailbox.Message) {
	m.composing = true
	m.sending = false
	to := strings.TrimSpace(msg.FromAddr)
	if to == "" {
		if _, after, ok := strings.Cut(msg.From, "<"); ok {
			to = strings.TrimSpace(strings.TrimSuffix(after, ">"))
		} else {
			to = strings.TrimSpace(msg.From)
		}
	}
	m.composeTo = to
	subj := mailSubject(msg)
	if !strings.HasPrefix(strings.ToLower(subj), "re:") {
		subj = "Re: " + subj
	}
	m.composeSubject = subj
	m.composeBody = ""
	m.composeInReplyTo = msg.MessageID
}

func (m *mailState) closeCompose() {
	m.composing = false
	m.sending = false
}

func (m *mailState) acceptsRead(read *mailRead) bool {
	return m.read == read && m.active() == read.account && read.account.validity == read.validity
}

func (m *mailState) selectAccount(id string) {
	if m.account(id) == nil {
		return
	}
	m.closeRead()
	m.activeID = id
	m.managing, m.confirming, m.adding = false, false, false
	m.status = ""
}

func (m *mailState) clearForm() { m.address, m.server, m.secret = "", "", "" }

func (a *App) shouldPollMail() bool {
	return shouldPollMail(a.mailUIVisible.Load(), a.mailOtpEnabled.Load(), a.mailNotifyMuted.Load())
}

func (a *App) wakeMailPollers() {
	for _, entry := range a.mail.accounts {
		if entry != nil && entry.refresh != nil {
			select {
			case entry.refresh <- struct{}{}:
			default:
			}
		}
	}
}

func (a *App) syncMailPollingState() {
	uiVisible := (a.centerVisible || a.ShowCenter == nil) && (a.mailOpen || a.Page == PageMail60)
	a.mailUIVisible.Store(uiVisible)
	active := shouldPollMail(uiVisible, a.mailOtpEnabled.Load(), a.mailNotifyMuted.Load())
	wasActive := a.mailPollActive.Swap(active)
	if !wasActive && active {
		a.wakeMailPollers()
	}
}

func (a *App) closeMailDialog() {
	a.mailOpen = false
	m := &a.mail
	m.closeRead()
	m.clearForm()
	m.managing, m.confirming, m.adding = false, false, false
	m.status = ""
	a.syncMailPollingState()
}

func (a *App) syncMailRuntime(connected bool) {
	if !a.extensionEnabled(PageMail60) {
		if a.mail.ctx != nil || a.mailOpen {
			a.StopMail()
		}
		return
	}
	if connected && a.mail.ctx == nil {
		a.startMail()
	}
}

func (a *App) startMail() {
	a.mail.ctx, a.mail.cancel = context.WithCancel(context.Background())
	accounts, err := mailbox.LoadAccounts(a.Data)
	if err != nil {
		a.mail.unreadable = !os.IsNotExist(err)
		return
	}
	for _, account := range accounts {
		a.watchMail(account, nil)
	}
	if len(a.mail.accounts) > 0 {
		a.mail.activeID = a.mail.accounts[0].account.ID()
	}
}

func (a *App) StopMail() {
	a.mailOtpEnabled.Store(false)
	a.mail.closeRead()
	if a.mail.cancel != nil {
		a.mail.cancel()
	}
	a.mailOpen = false
	a.mail = mailState{}
}

func (a *App) watchMail(account mailbox.Account, initial *mailbox.Inbox) {
	ctx, cancel := context.WithCancel(a.mail.ctx)
	entry := &mailAccountState{account: account, ctx: ctx, cancel: cancel, refresh: make(chan struct{}, 1), status: "正在检查收件箱…"}
	if initial != nil {
		entry.messages, entry.unreadCount, entry.validity, entry.loaded = initial.Messages, initial.UnreadCount, initial.Validity, true
	}
	a.mail.accounts = append(a.mail.accounts, entry)
	go func() {
		var cursor mailbox.InboxCursor
		if initial != nil {
			cursor.Observe(*initial)
		}
		pollOnce := func() (interval time.Duration, ok bool) {
			pollCtx, stopPoll := context.WithTimeout(ctx, 30*time.Second)
			defer stopPoll()
			session, err := mailbox.Open(pollCtx, account)
			var inbox mailbox.Inbox
			if err == nil {
				defer session.Close()
				inbox, err = session.Recent()
			}
			if ctx.Err() != nil {
				return 0, false
			}
			status := "已连接 · 只读收件箱"
			interval = 45 * time.Second
			if err != nil {
				status, interval = err.Error(), 90*time.Second
			}
			mygo.RunOnMain(func() {
				if ctx.Err() != nil || a.mail.account(account.ID()) != entry {
					return
				}
				entry.status = status
				if err == nil {
					if a.mail.read != nil && a.mail.read.account == entry && entry.validity != inbox.Validity {
						a.mail.closeRead()
					}
					entry.messages, entry.unreadCount, entry.validity, entry.loaded = inbox.Messages, inbox.UnreadCount, inbox.Validity, true
					entry.page = min(entry.page, max(0, (len(inbox.Messages)-1)/mailPageSize))
				}
				if a.mailOpen || a.Page == PageMail60 {
					a.Refresh()
				}
			})
			if err == nil {
				fresh := cursor.Observe(inbox)
				otpOn := a.mailOtpEnabled.Load()
				notifyNewOn := !a.mailNotifyMuted.Load()
				if otpOn || notifyNewOn {
					for _, msg := range fresh {
						// 新邮件到达时复用同一 TLS 会话抓取正文：既用于验证码提取，也用于上岛正文开头摘要预览
						text, _ := session.Body(inbox.Validity, msg.UID)
						if ctx.Err() != nil {
							break
						}
						code := ""
						if otpOn {
							code = extractMailOtpCode(msg.Subject, text)
							sealed, err := mailbox.SealCodeEnvelope(msg.Subject, text)
							if err == nil && ctx.Err() == nil {
								payload := map[string]any{"sealed": sealed}
								if code != "" {
									payload["code"] = code
									payload["from"] = mailFromShort(msg.From)
								}
								_, _ = island.Request("mailOtp", payload)
							}
							if code != "" && ctx.Err() == nil {
								subj, addr := mailSubject(msg), account.Address
								capturedAt := time.Now()
								a.applyAsync(func() {
									a.mail.recordCode(code, subj, addr, capturedAt)
									a.Refresh()
								})
							}
						}
						// 非验证码新邮件：推送「发件人 + 主题 + 正文开头摘要」到灵动岛，点击即可直达邮箱客户端阅读与回复
						if code == "" && notifyNewOn && ctx.Err() == nil {
							snippet := strings.Join(strings.Fields(text), " ")
							if runes := []rune(snippet); len(runes) > 84 {
								snippet = string(runes[:84]) + "…"
							}
							_, _ = island.Request("mailNotify", map[string]any{
								"from":    mailFromShort(msg.From),
								"subject": mailSubject(msg),
								"snippet": snippet,
								"account": account.Address,
							})
						}
					}
				}
			}
			return interval, ctx.Err() == nil
		}
		for ctx.Err() == nil {
			if !a.shouldPollMail() {
				select {
				case <-ctx.Done():
					return
				case <-entry.refresh:
					continue
				}
			}
			interval, keepGoing := pollOnce()
			if !keepGoing || ctx.Err() != nil {
				return
			}
			timer := time.NewTimer(interval)
			select {
			case <-ctx.Done():
			case <-entry.refresh:
			case <-timer.C:
			}
			timer.Stop()
		}
	}()
}

func (m *mailState) credentials(exclude *mailAccountState) []mailbox.Account {
	accounts := make([]mailbox.Account, 0, len(m.accounts)+1)
	for _, entry := range m.accounts {
		if entry != exclude {
			accounts = append(accounts, entry.account)
		}
	}
	return accounts
}

func (a *App) connectMail() {
	m := &a.mail
	if m.ctx == nil || m.working || m.unreadable || len(m.accounts) >= mailbox.MaxAccounts {
		return
	}
	account, err := mailbox.Validate(mailbox.Account{Address: m.address, Server: m.server, Secret: m.secret})
	if err != nil {
		m.status = err.Error()
		a.Refresh()
		return
	}
	if m.account(account.ID()) != nil {
		m.status = "该邮箱已添加，请直接切换到该账户。"
		a.Refresh()
		return
	}
	accounts := append(m.credentials(nil), account)
	m.working, m.status = true, "正在测试连接…"
	ctx, cancel := context.WithTimeout(m.ctx, 14*time.Second)
	mailSession := m.ctx
	a.startAsync(func() {
		defer cancel()
		inbox, err := mailbox.Recent(ctx, account)
		a.applyAsync(func() {
			if a.mail.ctx != mailSession {
				return
			}
			m.working = false
			if err != nil {
				m.status = err.Error()
				return
			}
			if err := mailbox.SaveAccounts(a.Data, accounts); err != nil {
				m.status = "无法在当前 Windows 用户下保存加密凭据"
				return
			}
			m.clearForm()
			a.watchMail(account, &inbox)
			m.selectAccount(account.ID())
		})
	}, func(any) {
		if a.mail.ctx != mailSession {
			return
		}
		m.working = false
		m.status = "连接邮箱时发生内部异常，请重试。"
	})
}

func (a *App) removeMail(entry *mailAccountState) {
	m := &a.mail
	if m.working || !m.confirming || (entry != nil && entry != m.active()) || (entry == nil && !m.unreadable) {
		return
	}
	if err := mailbox.SaveAccounts(a.Data, m.credentials(entry)); err != nil {
		m.status = "无法删除本机凭据，请重试。"
		return
	}
	m.confirming, m.unreadable = false, false
	m.status = ""
	if entry != nil {
		m.closeRead()
		entry.cancel()
		m.accounts = slices.DeleteFunc(m.accounts, func(x *mailAccountState) bool { return x == entry })
		m.activeID = ""
		if len(m.accounts) != 0 {
			m.selectAccount(m.accounts[0].account.ID())
		}
		m.accountPage = min(m.accountPage, max(0, (len(m.accounts)-1)/mailPageSize))
	}
}

func mailFromShort(from string) string {
	from = strings.TrimSpace(from)
	if from == "" {
		return "未知发件人"
	}
	if name, _, ok := strings.Cut(from, "<"); ok {
		if trimmed := strings.TrimSpace(strings.Trim(name, `"`)); trimmed != "" {
			return trimmed
		}
	}
	return from
}

func (a *App) readMailInline(entry *mailAccountState, message mailbox.Message) {
	a.mail.inlineRead = true
	a.readMail(entry, message)
}

func (a *App) readMail(entry *mailAccountState, message mailbox.Message) {
	m := &a.mail
	if entry != m.active() || entry.validity == 0 {
		return
	}
	keepInline := m.inlineRead
	m.closeRead()
	m.inlineRead = keepInline
	ctx, cancel := context.WithTimeout(entry.ctx, 14*time.Second)
	read := &mailRead{account: entry, message: message, validity: entry.validity, cancel: cancel, status: "正在加载邮件…"}
	m.read = read
	a.startAsync(func() {
		defer cancel()
		text, err := mailbox.Body(ctx, entry.account, read.validity, message.UID)
		var preview *mailbox.SealedPreview
		code := ""
		if err == nil && text != "" {
			code = extractMailOtpCode(message.Subject, text)
			preview, err = mailbox.SealPreview(text)
		}
		a.applyAsync(func() {
			if (!a.mailOpen && !m.inlineRead) || !m.acceptsRead(read) {
				return
			}
			switch {
			case err != nil:
				read.status = "暂时无法读取正文，请刷新收件箱后重试。"
			case preview == nil:
				read.status = "这封邮件没有可显示的纯文本。"
			default:
				read.preview, read.status, read.extractedCode = preview, "", code
				if code != "" {
					m.recordCode(code, mailSubject(message), entry.account.Address, time.Now())
				}
			}
		})
	}, func(any) {
		if (!a.mailOpen && !m.inlineRead) || !m.acceptsRead(read) {
			return
		}
		read.status = "读取邮件时发生内部异常，请刷新收件箱后重试。"
	})
}

func (a *App) toggleMailSeen(entry *mailAccountState, uid uint32, seen bool) {
	if entry == nil || entry.validity == 0 || entry.ctx == nil {
		return
	}
	validity := entry.validity
	// 乐观更新本地状态
	applyLocal := func(unread bool) {
		count := 0
		for i := range entry.messages {
			if entry.messages[i].UID == uid {
				entry.messages[i].Unread = unread
			}
			if entry.messages[i].Unread {
				count++
			}
		}
		entry.unreadCount = count
		if a.mail.read != nil && a.mail.read.account == entry && a.mail.read.message.UID == uid {
			a.mail.read.message.Unread = unread
		}
	}
	applyLocal(!seen)
	a.Refresh()
	ctx, cancel := context.WithTimeout(entry.ctx, 12*time.Second)
	a.startAsync(func() {
		defer cancel()
		err := mailbox.SetSeen(ctx, entry.account, validity, uid, seen)
		a.applyAsync(func() {
			if err != nil {
				applyLocal(seen)
				a.pushToast("更新已读状态失败：" + err.Error())
				return
			}
			if seen {
				a.pushToast("已标记为已读")
			} else {
				a.pushToast("已标记为未读")
			}
		})
	}, func(any) {
		applyLocal(seen)
		a.pushToast("更新已读状态时发生内部异常，已恢复原状态。")
	})
}

func (a *App) toggleMailFlagged(entry *mailAccountState, uid uint32, flagged bool) {
	if entry == nil || entry.validity == 0 || entry.ctx == nil {
		return
	}
	validity := entry.validity
	applyLocal := func(val bool) {
		for i := range entry.messages {
			if entry.messages[i].UID == uid {
				entry.messages[i].Flagged = val
			}
		}
		if a.mail.read != nil && a.mail.read.account == entry && a.mail.read.message.UID == uid {
			a.mail.read.message.Flagged = val
		}
	}
	applyLocal(flagged)
	a.Refresh()
	ctx, cancel := context.WithTimeout(entry.ctx, 12*time.Second)
	a.startAsync(func() {
		defer cancel()
		err := mailbox.SetFlagged(ctx, entry.account, validity, uid, flagged)
		a.applyAsync(func() {
			if err != nil {
				applyLocal(!flagged)
				a.pushToast("更新星标失败：" + err.Error())
				return
			}
			if flagged {
				a.pushToast("已添加星标")
			} else {
				a.pushToast("已取消星标")
			}
		})
	}, func(any) {
		applyLocal(!flagged)
		a.pushToast("更新星标状态时发生内部异常，已恢复原状态。")
	})
}

// deleteMail 彻底删除收件箱中的指定邮件，并同步刷新本地列表与未读计数。
func (a *App) deleteMail(entry *mailAccountState, uid uint32) {
	if entry == nil || entry.validity == 0 || entry.ctx == nil {
		return
	}
	validity := entry.validity
	a.mail.deleteConfirmUID = 0
	a.pushToast("正在删除邮件…")
	ctx, cancel := context.WithTimeout(entry.ctx, 14*time.Second)
	a.startAsync(func() {
		defer cancel()
		err := mailbox.Delete(ctx, entry.account, validity, uid)
		a.applyAsync(func() {
			if err != nil {
				a.pushToast("删除邮件失败：" + err.Error())
				return
			}
			entry.messages = slices.DeleteFunc(entry.messages, func(x mailbox.Message) bool { return x.UID == uid })
			unread := 0
			for _, x := range entry.messages {
				if x.Unread {
					unread++
				}
			}
			entry.unreadCount = unread
			if a.mail.read != nil && a.mail.read.account == entry && a.mail.read.message.UID == uid {
				a.mail.closeRead()
			}
			a.pushToast("已删除该邮件")
			a.Refresh()
		})
	}, func(any) {
		a.pushToast("删除邮件时发生内部异常，请刷新重试。")
	})
}

// sendComposedMail 通过 TLS SMTP 发送当前起草的新邮件或回复邮件。
func (a *App) sendComposedMail() {
	m := &a.mail
	entry := m.active()
	if entry == nil || entry.ctx == nil || m.sending {
		return
	}
	outgoing := mailbox.OutgoingMail{
		To:        strings.TrimSpace(m.composeTo),
		Subject:   strings.TrimSpace(m.composeSubject),
		Body:      m.composeBody,
		InReplyTo: m.composeInReplyTo,
	}
	if outgoing.To == "" {
		a.pushToast("请填写收件人邮箱地址")
		return
	}
	if strings.TrimSpace(outgoing.Body) == "" {
		a.pushToast("请填写邮件正文内容")
		return
	}
	m.sending = true
	a.pushToast("正在通过加密 SMTP 发送邮件…")
	a.Refresh()
	ctx, cancel := context.WithTimeout(entry.ctx, 18*time.Second)
	a.startAsync(func() {
		defer cancel()
		err := mailbox.SendMail(ctx, entry.account, outgoing)
		a.applyAsync(func() {
			m.sending = false
			if err != nil {
				a.pushToast("发信失败：" + err.Error())
				a.Refresh()
				return
			}
			m.closeCompose()
			a.pushToast("邮件已成功发送至 " + outgoing.To)
			a.Refresh()
		})
	}, func(any) {
		m.sending = false
		a.pushToast("发信时发生内部异常，请稍后重试。")
		a.Refresh()
	})
}
