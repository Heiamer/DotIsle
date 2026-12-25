//go:build windows

package lyrics

import (
	"strings"
	"syscall"
	"unsafe"
)

var tbMap = syscall.NewLazyDLL("kernel32.dll").NewProc("LCMapStringEx")
var tbCRT = syscall.NewLazyDLL("msvcrt.dll")
var tbLowerProc = tbCRT.NewProc("towlower")
var tbSpaceProc = tbCRT.NewProc("iswspace")
var tbAlnumProc = tbCRT.NewProc("iswalnum")

func tbLower(s string) string {
	return strings.Map(func(r rune) rune { n, _, _ := tbLowerProc.Call(tbUnit(r)); return tbRune(n) }, s)
}

func tbSpace(r rune) bool { n, _, _ := tbSpaceProc.Call(tbUnit(r)); return n != 0 }

func tbAlnum(r rune) bool { n, _, _ := tbAlnumProc.Call(tbUnit(r)); return n != 0 }

func tbSimple(s string) string {
	if s == "" {
		return s
	}
	var in []uint16
	for _, r := range s {
		in = append(in, uint16(tbUnit(r)))
	}
	locale, _ := syscall.UTF16PtrFromString("zh-CN")
	n, _, _ := tbMap.Call(uintptr(unsafe.Pointer(locale)), 0x02000000, uintptr(unsafe.Pointer(&in[0])), uintptr(len(in)), 0, 0, 0, 0, 0)
	if n == 0 {
		return s
	}
	out := make([]uint16, n)
	got, _, _ := tbMap.Call(uintptr(unsafe.Pointer(locale)), 0x02000000, uintptr(unsafe.Pointer(&in[0])), uintptr(len(in)), uintptr(unsafe.Pointer(&out[0])), n, 0, 0, 0)
	if got != n {
		return s
	}
	var r []rune
	for _, v := range out {
		r = append(r, tbRune(uintptr(v)))
	}
	return string(r)
}
