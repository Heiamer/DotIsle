package ui

import "testing"

func TestShouldPollMailPolicy(t *testing.T) {
	// 隐藏且静音且关闭验证码捕获：必须暂停 45s IMAP 轮询
	if shouldPollMail(false, false, true) {
		t.Fatal("hidden + muted + otp-off must pause IMAP polling")
	}
	// 任一消费者活跃（页面/弹窗可见、开启验证码或取消新邮件静音）：必须立即恢复轮询
	if !shouldPollMail(true, false, true) {
		t.Fatal("visible mailbox UI must poll even when muted")
	}
	if !shouldPollMail(false, true, true) {
		t.Fatal("enabled OTP capture must poll even when UI hidden and muted")
	}
	if !shouldPollMail(false, false, false) {
		t.Fatal("unmuted new-mail notifications must poll even when UI hidden")
	}
}

func TestSyncMailPollingStateWakesPollersOnResume(t *testing.T) {
	a := &App{
		ShowCenter:    func() {},
		centerVisible: false,
		Page:          PageOverview60,
	}
	a.mailOtpEnabled.Store(false)
	a.mailNotifyMuted.Store(true)
	refreshCh := make(chan struct{}, 1)
	a.mail.accounts = []*mailAccountState{{refresh: refreshCh}}

	// 初始隐藏且静音：暂停态，不唤醒
	a.syncMailPollingState()
	if a.shouldPollMail() {
		t.Fatal("expected polling paused when hidden and muted")
	}
	select {
	case <-refreshCh:
		t.Fatal("paused state must not wake poller")
	default:
	}

	// 取消静音：立即从暂停态恢复并触发 refresh 唤醒
	a.mailNotifyMuted.Store(false)
	a.syncMailPollingState()
	if !a.shouldPollMail() {
		t.Fatal("expected polling active after unmuting")
	}
	select {
	case <-refreshCh:
	default:
		t.Fatal("unmuting from paused state did not wake mail poller")
	}

	// 再次静音且保持隐藏 -> 回到暂停态；打开邮箱页面并可见 -> 立即唤醒
	a.mailNotifyMuted.Store(true)
	a.syncMailPollingState()
	if a.shouldPollMail() {
		t.Fatal("expected polling paused again when hidden and muted")
	}
	a.centerVisible = true
	a.Page = PageMail60
	a.syncMailPollingState()
	if !a.shouldPollMail() {
		t.Fatal("expected polling active when mailbox page becomes visible")
	}
	select {
	case <-refreshCh:
	default:
		t.Fatal("becoming visible from paused state did not wake mail poller")
	}
}
