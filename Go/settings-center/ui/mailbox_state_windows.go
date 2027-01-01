package ui

import (
	"context"
	"fmt"
	"os"
	"regexp"
	"slices"
	"strings"
	"sync/atomic"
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
	showCodes, composeMore, discarding                bool
	composeFrom, composeTo, composeCc, composeBcc     string
	composeSubject, composeBody                       string
	composeInReplyTo, composeStart                    string
	composeFiles                                      []string
	composeTempDir                                    string
	composeDraft                                      mailDraftRef
	composeSendSeq                                    uint64
	lastReadScrollKey                                 string
	picked                                            map[uint32]bool
	purge                                             []uint32 // 已点过一次「彻底删除」的邮件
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

	folders       []mailbox.Folder
	folder, text  string
	filter        int
	more, loading bool
	request       int
	listError     string
	edits         atomic.Int64 // 本地改动次数，让改动前发出的轮询结果作废
}

type mailRead struct {
	account       *mailAccountState
	message       mailbox.Message
	validity      uint32
	cancel        context.CancelFunc
	status        string
	preview       *mailbox.SealedPreview
	extractedCode string
	attachments   []mailbox.Attachment
	loaded        bool
	loadErr       bool
}

func (r *mailRead) canEditDraft() bool {
	return r != nil && r.loaded && !r.loadErr
}

func isCodeLikeMessage(msg mailbox.Message) bool {
	return mailOtpKeywordRe.MatchString(msg.Subject)
}

func (m *mailState) filteredMessages(entry *mailAccountState) []mailbox.Message {
	if entry == nil {
		return nil
	}
	if m.filterTab == 0 {
		return entry.messages
	}
	out := make([]mailbox.Message, 0, len(entry.messages))
	for _, msg := range entry.messages {
		if m.filterTab == 1 && msg.Unread || m.filterTab == 2 && isCodeLikeMessage(msg) || m.filterTab == 3 && msg.Flagged {
			out = append(out, msg)
		}
	}
	return out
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
	m.purge = nil
	if m.read != nil {
		if m.read.cancel != nil {
			m.read.cancel()
		}
		m.read = nil
	}
}

func (m *mailState) acceptsRead(read *mailRead) bool {
	return m.read == read && m.active() == read.account && read.account.validity == read.validity
}

func (m *mailState) selectAccount(id string) {
	if m.account(id) == nil {
		return
	}
	m.closeRead()
	m.activeID, m.picked, m.showCodes = id, nil, false
	if !m.composeDirty() {
		m.closeCompose()
	}
	m.managing, m.confirming, m.adding = false, false, false
	m.status = ""
}

func (m *mailState) clearForm() { m.address, m.server, m.secret = "", "", "" }

func (a *App) closeMailDialog() {
	a.mailOpen = false
	m := &a.mail
	m.closeRead()
	m.clearForm()
	m.managing, m.confirming, m.adding = false, false, false
	m.status = ""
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
	a.syncMailNotifyPref()
	ctx, cancel := context.WithCancel(context.Background())
	a.mail.ctx, a.mail.cancel = ctx, cancel
	a.mailCancelMu.Lock()
	a.mailCancel = cancel
	a.mailCancelMu.Unlock()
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

// CancelMailWorkers 可在任意线程（如 WM_ENDSESSION 监听线程）安全取消后台 IMAP 轮询协程，
// 不触碰仅归属 UI 主线程的 a.mail 与 a.mailOpen 状态。
func (a *App) CancelMailWorkers() {
	if a == nil {
		return
	}
	a.mailOtpEnabled.Store(false)
	a.mailCancelMu.Lock()
	cancel := a.mailCancel
	a.mailCancel = nil
	a.mailCancelMu.Unlock()
	if cancel != nil {
		cancel()
	}
}

func (a *App) StopMail() {
	a.CancelMailWorkers()
	a.mail.closeRead()
	a.mail.closeCompose()
	a.namedScroll(mailLetterScrollKey).ScrollTo(0, 0)
	if a.mail.cancel != nil {
		a.mail.cancel()
	}
	a.mailOpen = false
	// 保留操作序号，防止重启邮箱后旧回调与新任务序号碰撞。
	a.mail = mailState{composeSendSeq: a.mail.composeSendSeq}
}

func (a *App) watchMail(account mailbox.Account, initial *mailbox.Inbox) {
	ctx, cancel := context.WithCancel(a.mail.ctx)
	entry := &mailAccountState{account: account, ctx: ctx, cancel: cancel, refresh: make(chan struct{}, 1), status: "正在检查收件箱…"}
	if initial != nil {
		entry.unreadCount = initial.UnreadCount
		entry.mergeRecent(*initial)
	}
	a.mail.accounts = append(a.mail.accounts, entry)
	go func() {
		defer func() {
			if r := recover(); r != nil {
				errMsg := fmt.Sprintf("邮箱同步异常已自动降级: %v", r)
				mygo.RunOnMain(func() {
					if ctx.Err() != nil || a.mail.account(account.ID()) != entry {
						return
					}
					entry.status = errMsg
					if a.mailOpen || a.Page == PageMail60 {
						a.Refresh()
					}
				})
			}
		}()
		var cursor mailbox.InboxCursor
		if initial != nil {
			cursor.Observe(*initial)
		}
		pollOnce := func() (interval time.Duration, ok bool) {
			pollCtx, stopPoll := context.WithTimeout(ctx, 30*time.Second)
			defer stopPoll()
			edits := entry.edits.Load()
			session, err := mailbox.Open(pollCtx, account)
			var inbox mailbox.Inbox
			var folders []mailbox.Folder
			if err == nil {
				defer session.Close()
				if inbox, err = session.Recent(); err == nil {
					folders, _ = session.Folders()
				}
			}
			if ctx.Err() != nil {
				return 0, false
			}
			status := "已连接"
			interval = 45 * time.Second
			if err != nil {
				status, interval = err.Error(), 90*time.Second
			}
			mygo.RunOnMain(func() {
				if ctx.Err() != nil || a.mail.account(account.ID()) != entry {
					return
				}
				entry.status = status
				if err == nil && entry.edits.Load() == edits {
					if a.mail.read != nil && a.mail.read.account == entry && entry.showsRecent() && entry.validity != inbox.Validity {
						a.mail.closeRead()
					}
					entry.unreadCount = inbox.UnreadCount
					for _, folder := range folders {
						if folder.Role == mailbox.RoleInbox {
							entry.unreadCount = folder.Unread
						}
					}
					if len(folders) > 0 {
						entry.folders = folders
					}
					entry.mergeRecent(inbox)
				} else if err != nil && !entry.loaded {
					entry.listError = status
				}
				typing := a.mail.composing && a.Page == PageMail60 && !a.mailOpen
				if typing {
					return // A rebuild would interrupt text being composed by an input method.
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
			// 托盘隐藏态暂停无效的 IMAP 后台轮询，唤醒显示时立即恢复
			if !a.mailPollGate.WaitUntilVisible(ctx) {
				return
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
			a.mailOpen = a.mailOpen && a.Page != PageMail60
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
		removedID := entry.account.ID()
		m.closeRead()
		if m.composeFrom == removedID {
			wasSending := m.sending
			wasComposing := m.composing || m.composeDirty()
			m.closeCompose()
			if wasSending {
				a.pushToast("已移除发件账户，当前发送/存草稿已取消。")
			} else if wasComposing {
				a.pushToast("已移除发件账户，写信窗口已重置。")
			}
		}
		entry.cancel()
		m.accounts = slices.DeleteFunc(m.accounts, func(x *mailAccountState) bool { return x == entry })
		m.activeID = ""
		if len(m.accounts) != 0 {
			m.selectAccount(m.accounts[0].account.ID())
			a.mailOpen = a.mailOpen && a.Page != PageMail60
		} else if a.Page == PageMail60 {
			a.mailOpen = false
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
	ctx, cancel := context.WithTimeout(entry.ctx, 20*time.Second)
	folder := entry.box()
	read := &mailRead{account: entry, message: message, validity: entry.validity, cancel: cancel, status: "正在加载邮件…"}
	m.read = read
	m.lastReadScrollKey = fmt.Sprintf("%s:%d", entry.account.ID(), message.UID)
	a.namedScroll(mailLetterScrollKey).ScrollTo(0, 0)
	a.startAsync(func() {
		defer cancel()
		letter, err := mailbox.Read(ctx, entry.account, folder, read.validity, message.UID)
		text := letter.Text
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
			read.attachments = letter.Attachments
			switch {
			case err != nil:
				read.loaded, read.loadErr = false, true
				read.status = "暂时无法读取正文，请刷新收件箱后重试。"
			case preview == nil:
				read.loaded, read.loadErr = true, false
				read.status = "这封邮件没有文字内容。"
			default:
				read.loaded, read.loadErr = true, false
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
		read.loaded, read.loadErr = false, true
		read.status = "读取邮件时发生内部异常，请刷新收件箱后重试。"
	})
}
