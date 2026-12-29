//go:build !windows

package ui

import "errors"

func pickLocalIcsFile(owner uintptr) (string, bool) { return "", false }

func readClipboardText() string { return "" }

func saveCalendarCredentialDPAPI(dataDir, sourceID, username, secret string) (string, error) {
	return "", errors.New("DPAPI 仅在 Windows 平台可用")
}
