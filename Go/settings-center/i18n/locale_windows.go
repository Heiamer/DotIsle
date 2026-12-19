//go:build windows

package i18n

import (
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	kernel32DLL              = windows.NewLazySystemDLL("kernel32.dll")
	procGetUserDefaultUILang = kernel32DLL.NewProc("GetUserDefaultUILanguage")
	procGetUserDefaultLocale = kernel32DLL.NewProc("GetUserDefaultLocaleName")
)

const (
	langChinese         = 0x04
	sublangChineseSimp  = 0x02
	sublangChineseSinga = 0x04
	localeNameMaxLength = 85
)

func detectSystemLocaleOS() string {
	r, _, _ := procGetUserDefaultUILang.Call()
	langID := uint16(r)
	primary := langID & 0x03ff
	sub := langID >> 10
	if primary == langChinese && (sub == sublangChineseSimp || sub == sublangChineseSinga) {
		return LangZhCN
	}
	if primary == langChinese {
		var buf [localeNameMaxLength]uint16
		n, _, _ := procGetUserDefaultLocale.Call(uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)))
		if n > 0 {
			return NormalizeLocaleTag(windows.UTF16ToString(buf[:]))
		}
	}
	return LangEnUS
}
