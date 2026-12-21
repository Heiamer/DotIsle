//go:build windows

package ui

import (
	"errors"
	"os"
	"path/filepath"
	"unsafe"

	"golang.org/x/sys/windows"
)

// saveCalendarCredentialDPAPI 使用 Windows DPAPI 仅当前用户隔离加密保存日历凭据，
// 格式与 C++ calendar_sync.cpp 的 loadCalendarCredentialDpapi 严格对齐（username + "\n" + secret）。
func saveCalendarCredentialDPAPI(dataDir, sourceID, username, secret string) error {
	if dataDir == "" || !isValidCalendarSourceID(sourceID) {
		return errors.New("日历凭据存储目录或来源 ID 无效")
	}
	if secret == "" {
		return nil
	}
	raw := []byte(username + "\n" + secret)
	defer clear(raw)

	in := windows.DataBlob{Data: &raw[0], Size: uint32(len(raw))}
	var enc windows.DataBlob
	// CRYPTPROTECT_UI_FORBIDDEN = 1
	if err := windows.CryptProtectData(&in, nil, nil, 0, nil, 1, &enc); err != nil {
		return err
	}
	defer windows.LocalFree(windows.Handle(uintptr(unsafe.Pointer(enc.Data))))

	dir := filepath.Join(dataDir, "calendar")
	if err := os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	f, err := os.CreateTemp(dir, "cal-*.tmp")
	if err != nil {
		return err
	}
	tmpPath := f.Name()
	defer os.Remove(tmpPath)

	_, wrErr := f.Write(unsafe.Slice(enc.Data, int(enc.Size)))
	closeErr := f.Close()
	if err := errors.Join(wrErr, closeErr); err != nil {
		return err
	}
	return os.Rename(tmpPath, filepath.Join(dir, sourceID+".dpapi"))
}
