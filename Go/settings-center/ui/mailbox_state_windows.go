package ui

import (
	"context"
	"fmt"
	"os"
	"slices"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/mailbox"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

const mailPageSize = 5

type mailSyncState int

const (
	mailSyncing mailSyncState = iota
	mailHealthy
	mailError
)

type mailState struct {
	ctx                                               context.Context
	cancel                                            context.CancelFunc
	accounts                                          []*mailAccountState
	activeID                                          string
	accountPage                                       int
	managing, adding, working, unreadable, confirming bool
	address, server, secret, status                   string
	read                                              *mailRead
}

type mailAccountState struct {
	account    mailbox.Account
	ctx        context.Context
	cancel     context.CancelFunc
	refresh    chan struct{}
	status     string
	syncState  mailSyncState
	refreshing bool
	lastSync   time.Time
	messages   []mailbox.Message
	validity   uint32
	page       int
	loaded     bool
}

type mailRead struct {
	account  *mailAccountState
	message  mailbox.Message
	validity uint32
	cancel   context.CancelFunc
	status   string
	preview  *mailbox.SealedPreview
	scroll   ui.ScrollState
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
	m.activeID = id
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

func (a *App) triggerMailRefresh(entry *mailAccountState) {
	if entry == nil || entry.refreshing {
		return
	}
	entry.refreshing = true
	entry.syncState = mailSyncing
	entry.status = "正在刷新收件箱…"
	select {
	case entry.refresh <- struct{}{}:
	default:
	}
	a.Refresh()
}

func (a *App) watchMail(account mailbox.Account, initial *mailbox.Inbox) {
	ctx, cancel := context.WithCancel(a.mail.ctx)
	entry := &mailAccountState{
		account:   account,
		ctx:       ctx,
		cancel:    cancel,
		refresh:   make(chan struct{}, 1),
		status:    "正在检查收件箱…",
		syncState: mailSyncing,
	}
	if initial != nil {
		entry.messages, entry.validity, entry.loaded = initial.Messages, initial.Validity, true
	}
	a.mail.accounts = append(a.mail.accounts, entry)
	go func() {
		defer mygo.RunOnMain(func() {
			if entry.refreshing {
				entry.refreshing = false
				if a.mailOpen || a.centerPage() == PageMail60 {
					a.Refresh()
				}
			}
		})
		var cursor mailbox.InboxCursor
		if initial != nil {
			cursor.Observe(*initial)
		}
		for ctx.Err() == nil {
			mygo.RunOnMain(func() {
				if ctx.Err() != nil || a.mail.account(account.ID()) != entry {
					return
				}
				entry.syncState = mailSyncing
				if entry.refreshing {
					entry.status = "正在刷新收件箱…"
				} else if !entry.loaded {
					entry.status = "正在检查收件箱…"
				}
				if a.mailOpen || a.centerPage() == PageMail60 {
					a.Refresh()
				}
			})
			request, stop := context.WithTimeout(ctx, 20*time.Second)
			var fresh []mailbox.Message
			inbox, bodies, err := mailbox.RecentWithBodies(request, account, func(inbox mailbox.Inbox) []uint32 {
				fresh = cursor.Observe(inbox)
				if !a.mailOtpEnabled.Load() || len(fresh) == 0 {
					return nil
				}
				uids := make([]uint32, len(fresh))
				for i, msg := range fresh {
					uids[i] = msg.UID
				}
				return uids
			})
			stop()
			if ctx.Err() != nil {
				return
			}
			now := time.Now()
			status, interval := fmt.Sprintf("已同步 · %s · 只读收件箱", now.Format("15:04")), 45*time.Second
			state := mailHealthy
			if err != nil {
				ue := mapUIError("邮箱同步", err)
				logMappedError("邮箱验证", ue)
				status, interval = ue.Summary, 90*time.Second
				state = mailError
			}
			mygo.RunOnMain(func() {
				if ctx.Err() != nil || a.mail.account(account.ID()) != entry {
					entry.refreshing = false
					return
				}
				entry.refreshing = false
				entry.syncState = state
				entry.status = status
				if err == nil {
					entry.lastSync = now
					if a.mail.read != nil && a.mail.read.account == entry && entry.validity != inbox.Validity {
						a.mail.closeRead()
					}
					entry.messages, entry.validity, entry.loaded = inbox.Messages, inbox.Validity, true
					entry.page = min(entry.page, max(0, (len(inbox.Messages)-1)/mailPageSize))
				}
				if a.mailOpen || a.centerPage() == PageMail60 {
					a.Refresh()
				}
			})
			if err == nil && a.mailOtpEnabled.Load() {
				for _, msg := range fresh {
					if ctx.Err() != nil || !a.mailOtpEnabled.Load() {
						break
					}
					sealed, err := mailbox.SealCodeEnvelope(msg.Subject, bodies[msg.UID])
					if err == nil && ctx.Err() == nil {
						_, _ = island.Request("mailOtp", map[string]any{"sealed": sealed})
					}
				}
			}
			if ctx.Err() != nil {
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
		m.status = a.inlineMappedError("邮箱验证", "验证邮箱配置", err)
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
				m.status = a.inlineMappedError("邮箱验证", "连接邮箱", err)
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

func (a *App) readMail(entry *mailAccountState, message mailbox.Message) {
	m := &a.mail
	if entry != m.active() || entry.validity == 0 {
		return
	}
	m.closeRead()
	ctx, cancel := context.WithTimeout(entry.ctx, 14*time.Second)
	read := &mailRead{account: entry, message: message, validity: entry.validity, cancel: cancel, status: "正在加载邮件…"}
	m.read = read
	a.startAsync(func() {
		defer cancel()
		text, err := mailbox.Body(ctx, entry.account, read.validity, message.UID)
		var preview *mailbox.SealedPreview
		if err == nil && text != "" {
			preview, err = mailbox.SealPreview(text)
		}
		a.applyAsync(func() {
			if !a.mailOpen || !m.acceptsRead(read) {
				return
			}
			switch {
			case err != nil:
				read.status = "暂时无法读取正文，请返回收件箱后重试。"
			case preview == nil:
				read.status = "这封邮件没有可显示的纯文本。"
			default:
				read.preview, read.status = preview, ""
			}
		})
	})
}
