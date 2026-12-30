package ui

import "strings"

// ShouldShowInboxPermissionBanner reports whether the workbench notification inbox
// should display a one-click Windows notification permission recovery banner.
func ShouldShowInboxPermissionBanner(access string) bool {
	return strings.EqualFold(strings.TrimSpace(access), "denied")
}

// CanMuteNotificationEntry reports whether a notification/history item has a real
// app identifier or app name that can be muted into NotificationBlockedApps.
func CanMuteNotificationEntry(appID, appName string) bool {
	return strings.TrimSpace(appID) != "" || strings.TrimSpace(appName) != ""
}

// NormalizeVerificationCode returns raw if and only if it is a real 4-8 digit ASCII
// verification code; otherwise returns "" (never fabricates codes).
func NormalizeVerificationCode(raw string) string {
	trimmed := strings.TrimSpace(raw)
	if len(trimmed) < 4 || len(trimmed) > 8 {
		return ""
	}
	for i := 0; i < len(trimmed); i++ {
		if trimmed[i] < '0' || trimmed[i] > '9' {
			return ""
		}
	}
	return trimmed
}
