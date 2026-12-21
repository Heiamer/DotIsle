//go:build !windows

package ui

import "errors"

func saveCalendarCredentialDPAPI(dataDir, sourceID, username, secret string) error {
	if secret == "" {
		return nil
	}
	return errors.New("DPAPI 凭据加密仅在 Windows 平台可用")
}
