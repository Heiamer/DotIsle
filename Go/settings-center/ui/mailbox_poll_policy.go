package ui

// shouldPollMail reports whether background IMAP polling should run.
// Polling pauses when the mailbox UI is hidden AND both OTP capture and
// new-mail island notifications are muted, eliminating idle 45s network/TLS wakeups.
func shouldPollMail(uiVisible, otpEnabled, notifyMuted bool) bool {
	return uiVisible || otpEnabled || !notifyMuted
}
