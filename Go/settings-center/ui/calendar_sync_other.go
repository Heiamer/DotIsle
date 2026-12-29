//go:build !windows

package ui

import (
	"dotisle/settings/i18n"
	"errors"
)

func pickLocalIcsFile(owner uintptr) (string, bool) { return "", false }

func readClipboardText() string { return "" }

func saveCalendarCredentialDPAPI(dataDir, sourceID, username, secret string) (string, error) {
	return "", errors.New(tr(i18n.KeyUiCalendarSyncOther9fc9c59d))
}
