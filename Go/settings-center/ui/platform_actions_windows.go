//go:build windows

package ui

import (
	"errors"
	"fmt"
	"runtime"
	"unicode/utf16"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	cfUnicodeText = 13
	gmemMoveable  = 0x0002
)

var (
	user32Clipboard   = windows.NewLazySystemDLL("user32.dll")
	procOpenClipboard = user32Clipboard.NewProc("OpenClipboard")
	procCloseClip     = user32Clipboard.NewProc("CloseClipboard")
	procEmptyClip     = user32Clipboard.NewProc("EmptyClipboard")
	procSetClipData   = user32Clipboard.NewProc("SetClipboardData")

	kernel32Mem       = windows.NewLazySystemDLL("kernel32.dll")
	procGlobalAlloc   = kernel32Mem.NewProc("GlobalAlloc")
	procGlobalFree    = kernel32Mem.NewProc("GlobalFree")
	procGlobalLock    = kernel32Mem.NewProc("GlobalLock")
	procGlobalUnlock  = kernel32Mem.NewProc("GlobalUnlock")
	procRtlMoveMemory = kernel32Mem.NewProc("RtlMoveMemory")
)

// Replaceable hooks for unit tests.
var (
	openExternalFn   = openExternalTarget
	revealExplorerFn = revealFileInExplorer
	copyClipboardFn  = copyTextToClipboard
)

func openExternalTarget(target string) error {
	if target == "" {
		return errors.New("目标路径或链接为空")
	}
	return quotaOpenLogin(target)
}

func revealFileInExplorer(path string) error {
	if path == "" {
		return errors.New("文件路径为空")
	}
	verb, err := windows.UTF16PtrFromString("open")
	if err != nil {
		return err
	}
	file, err := windows.UTF16PtrFromString("explorer.exe")
	if err != nil {
		return err
	}
	params, err := windows.UTF16PtrFromString(fmt.Sprintf(`/select,"%s"`, path))
	if err != nil {
		return err
	}
	if err := windows.ShellExecute(0, verb, file, params, nil, windows.SW_SHOWNORMAL); err != nil {
		return fmt.Errorf("无法在资源管理器中显示文件：%w", err)
	}
	return nil
}

func copyTextToClipboard(text string) error {
	encoded := utf16.Encode([]rune(text + "\x00"))
	byteLen := uintptr(len(encoded) * 2)

	r, _, err := procOpenClipboard.Call(0)
	if r == 0 {
		return fmt.Errorf("无法打开剪贴板：%v", err)
	}
	defer procCloseClip.Call()

	if r, _, err := procEmptyClip.Call(); r == 0 {
		return fmt.Errorf("无法清空剪贴板：%v", err)
	}
	hMem, _, err := procGlobalAlloc.Call(gmemMoveable, byteLen)
	if hMem == 0 {
		return fmt.Errorf("无法分配剪贴板内存：%v", err)
	}
	ptr, _, err := procGlobalLock.Call(hMem)
	if ptr == 0 {
		procGlobalFree.Call(hMem)
		return fmt.Errorf("无法锁定剪贴板内存：%v", err)
	}
	procRtlMoveMemory.Call(ptr, uintptr(unsafe.Pointer(&encoded[0])), byteLen)
	runtime.KeepAlive(encoded)
	procGlobalUnlock.Call(hMem)

	if r, _, err := procSetClipData.Call(cfUnicodeText, hMem); r == 0 {
		procGlobalFree.Call(hMem)
		return fmt.Errorf("无法写入剪贴板：%v", err)
	}
	return nil
}
