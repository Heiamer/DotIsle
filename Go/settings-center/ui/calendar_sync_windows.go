//go:build windows

package ui

import (
	"dotisle/settings/i18n"
	"errors"
	"log"
	"os"
	"path/filepath"
	"strings"
	"unsafe"

	"dotisle/settings/windialog"
	"golang.org/x/sys/windows"
)

var (
	calUser32            = windows.NewLazySystemDLL("user32.dll")
	calKernel32          = windows.NewLazySystemDLL("kernel32.dll")
	procCalOpenClip      = calUser32.NewProc("OpenClipboard")
	procCalCloseClip     = calUser32.NewProc("CloseClipboard")
	procCalGetClipData   = calUser32.NewProc("GetClipboardData")
	procCalGlobalLock    = calKernel32.NewProc("GlobalLock")
	procCalGlobalUnlock  = calKernel32.NewProc("GlobalUnlock")
	procCalLstrlenW      = calKernel32.NewProc("lstrlenW")
	procCalRtlMoveMemory = calKernel32.NewProc("RtlMoveMemory")
)

// pickLocalIcsFile 通过现代 COM IFileOpenDialog 打开文件选择框供用户直接选择 .ics / .ical 日历文件。
func pickLocalIcsFile(owner uintptr) (string, bool) {
	path, cancelled, err := windialog.OpenFile(
		owner,
		tr(i18n.KeyUiCalendarSyncWindows68db86f3),
		windialog.ParseDoubleNulFilter(calendarIcsFileFilter),
		"",
	)
	if err != nil {
		log.Printf("[calendar] COM IFileOpenDialog select calendar file failed: %v", err)
		return "", false
	}
	if cancelled || path == "" {
		return "", false
	}
	return path, true
}

// readClipboardText 读取当前 Windows 剪贴板中的文本，便于一键粘贴日历订阅链接。
func readClipboardText() string {
	r, _, _ := procCalOpenClip.Call(0)
	if r == 0 {
		return ""
	}
	defer procCalCloseClip.Call()
	const cfUnicodeText = 13
	hMem, _, _ := procCalGetClipData.Call(cfUnicodeText)
	if hMem == 0 {
		return ""
	}
	ptr, _, _ := procCalGlobalLock.Call(hMem)
	if ptr == 0 {
		return ""
	}
	defer procCalGlobalUnlock.Call(hMem)
	wlen, _, _ := procCalLstrlenW.Call(ptr)
	if wlen == 0 || wlen > 8192 {
		return ""
	}
	buf := make([]uint16, wlen)
	procCalRtlMoveMemory.Call(uintptr(unsafe.Pointer(&buf[0])), ptr, wlen*2)
	return strings.TrimSpace(windows.UTF16ToString(buf))
}

// saveCalendarCredentialDPAPI 使用 Windows DPAPI 将日历凭据安全落盘（当前用户隔离，绝不明文保存）。
func saveCalendarCredentialDPAPI(dataDir, sourceID, username, secret string) (string, error) {
	if dataDir == "" || !validCalendarSourceID(sourceID) {
		return "", errors.New(tr(i18n.KeyUiCalendarSyncWindows30b2dfc9))
	}
	if strings.ContainsAny(username, "\r\n\x00") || strings.ContainsAny(secret, "\r\n\x00") {
		return "", errors.New(tr(i18n.KeyUiCalendarSyncWindows662b1348))
	}
	payload := []byte(username + "\n" + secret)
	defer clear(payload)

	var inBlob, outBlob windows.DataBlob
	inBlob.Size = uint32(len(payload))
	if len(payload) > 0 {
		inBlob.Data = &payload[0]
	}
	desc, err := windows.UTF16PtrFromString("DotIsle.Calendar")
	if err != nil {
		return "", errors.New(tr(i18n.KeyUiCalendarSyncWindows465f6212))
	}
	if err := windows.CryptProtectData(&inBlob, desc, nil, 0, nil, windows.CRYPTPROTECT_UI_FORBIDDEN, &outBlob); err != nil {
		return "", errors.New(tr(i18n.KeyUiCalendarSyncWindows7c43e687))
	}
	defer windows.LocalFree(windows.Handle(unsafe.Pointer(outBlob.Data)))

	cipher := make([]byte, outBlob.Size)
	if outBlob.Size > 0 {
		copy(cipher, unsafe.Slice(outBlob.Data, outBlob.Size))
	}

	dir := filepath.Join(dataDir, "calendar")
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return "", errors.New(tr(i18n.KeyUiCalendarSyncWindowsDa0717a5))
	}
	target := filepath.Join(dir, sourceID+".dpapi")
	tmp := target + ".tmp"
	if err := os.WriteFile(tmp, cipher, 0o600); err != nil {
		_ = os.Remove(tmp)
		return "", errors.New(tr(i18n.KeyUiCalendarSyncWindows943463c8))
	}
	if err := os.Rename(tmp, target); err != nil {
		_ = os.Remove(target)
		if err2 := os.Rename(tmp, target); err2 != nil {
			_ = os.Remove(tmp)
			return "", errors.New(tr(i18n.KeyUiCalendarSyncWindows29e3ad76))
		}
	}
	return target, nil
}
