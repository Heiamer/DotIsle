//go:build windows

package ui

import (
	"dotisle/settings/i18n"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	calComdlg32          = windows.NewLazySystemDLL("comdlg32.dll")
	procGetOpenFileNameW = calComdlg32.NewProc("GetOpenFileNameW")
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

type openFileNameW struct {
	lStructSize       uint32
	hwndOwner         uintptr
	hInstance         uintptr
	lpstrFilter       *uint16
	lpstrCustomFilter *uint16
	nMaxCustFilter    uint32
	nFilterIndex      uint32
	lpstrFile         *uint16
	nMaxFile          uint32
	lpstrFileTitle    *uint16
	nMaxFileTitle     uint32
	lpstrInitialDir   *uint16
	lpstrTitle        *uint16
	flags             uint32
	nFileOffset       uint16
	nFileExtension    uint16
	lpstrDefExt       *uint16
	lCustData         uintptr
	lpfnHook          uintptr
	lpTemplateName    *uint16
	pvReserved        unsafe.Pointer
	dwReserved        uint32
	flagsEx           uint32
}

// pickLocalIcsFile 打开 Windows 原生文件选择框供用户直接选择 .ics / .ical 日历文件。
func pickLocalIcsFile() (string, bool) {
	filter := encodeWin32FileFilter(calendarIcsFileFilter)
	title, err := windows.UTF16PtrFromString(tr(i18n.KeyUiCalendarSyncWindows68db86f3))
	if err != nil {
		title = nil
	}
	buf := make([]uint16, 4096)
	ofn := openFileNameW{
		lStructSize: uint32(unsafe.Sizeof(openFileNameW{})),
		lpstrFilter: &filter[0],
		lpstrFile:   &buf[0],
		nMaxFile:    uint32(len(buf)),
		lpstrTitle:  title,
		flags:       0x00001000 | 0x00000800 | 0x00000008, // OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR
	}
	r, _, _ := procGetOpenFileNameW.Call(uintptr(unsafe.Pointer(&ofn)))
	if r == 0 {
		return "", false
	}
	return windows.UTF16ToString(buf), true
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
