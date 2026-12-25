//go:build windows

package ui

import (
	"unicode/utf16"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	clipUser32        = windows.NewLazySystemDLL("user32.dll")
	clipKernel32      = windows.NewLazySystemDLL("kernel32.dll")
	procOpenClip      = clipUser32.NewProc("OpenClipboard")
	procCloseClip     = clipUser32.NewProc("CloseClipboard")
	procEmptyClip     = clipUser32.NewProc("EmptyClipboard")
	procSetClipData   = clipUser32.NewProc("SetClipboardData")
	procGlobalAlloc   = clipKernel32.NewProc("GlobalAlloc")
	procGlobalLock    = clipKernel32.NewProc("GlobalLock")
	procGlobalUnlock  = clipKernel32.NewProc("GlobalUnlock")
	procGlobalFree    = clipKernel32.NewProc("GlobalFree")
	procRtlMoveMemory = clipKernel32.NewProc("RtlMoveMemory")
)

const (
	cfUnicodeText = 13
	gmemMoveable  = 0x0002
)

// copyTextToClipboard 将指定文本写入 Windows 系统剪贴板（UTF-16），用于验证码一键复制。
func copyTextToClipboard(text string) bool {
	if text == "" {
		return false
	}
	u16 := utf16.Encode([]rune(text + "\x00"))
	bytesLen := uintptr(len(u16) * 2)

	hMem, _, _ := procGlobalAlloc.Call(gmemMoveable, bytesLen)
	if hMem == 0 {
		return false
	}
	ptr, _, _ := procGlobalLock.Call(hMem)
	if ptr == 0 {
		_, _, _ = procGlobalFree.Call(hMem)
		return false
	}
	_, _, _ = procRtlMoveMemory.Call(ptr, uintptr(unsafe.Pointer(&u16[0])), bytesLen)
	_, _, _ = procGlobalUnlock.Call(hMem)

	if ok, _, _ := procOpenClip.Call(0); ok == 0 {
		_, _, _ = procGlobalFree.Call(hMem)
		return false
	}
	defer procCloseClip.Call()
	_, _, _ = procEmptyClip.Call()
	if r, _, _ := procSetClipData.Call(cfUnicodeText, hMem); r == 0 {
		_, _, _ = procGlobalFree.Call(hMem)
		return false
	}
	return true
}
