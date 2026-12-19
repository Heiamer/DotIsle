//go:build windows

package consent

import (
	"encoding/binary"
	"runtime"
	"strings"
	"unsafe"

	"dotisle/settings/i18n"
	"golang.org/x/sys/windows"
)

func consentText(key, enFallback, zhFallback string) string {
	if v := i18n.T(key); v != key && v != "" {
		return v
	}
	if i18n.IsEnglish() {
		return enFallback
	}
	return zhFallback
}

// A fixed-size modal dialog keeps the full document scrollable on small screens.
// Its default decision is rejection; closing it never records acceptance.
func documentDialog() bool {
	var template []byte
	word := func(v uint16) { template = binary.LittleEndian.AppendUint16(template, v) }
	dword := func(v uint32) { template = binary.LittleEndian.AppendUint32(template, v) }
	wide := func(s string) {
		v, _ := windows.UTF16FromString(s)
		for _, c := range v {
			word(c)
		}
	}
	dword(0x80c808c0) // WS_POPUP | CAPTION | SYSMENU | DS_CENTER | DS_SETFONT
	dword(0)
	word(4)
	for _, v := range []uint16{0, 0, 450, 280, 0, 0} {
		word(v)
	}
	wide(consentText("consent.title", "DotIsle · Terms of Use & Disclaimer", "点屿 · 使用声明与免责条款"))
	word(10)
	wide(i18n.FontFamily())
	control := func(style uint32, x, y, w, h, id, class uint16, title string) {
		for len(template)%4 != 0 {
			template = append(template, 0)
		}
		dword(style)
		dword(0)
		for _, v := range []uint16{x, y, w, h, id, 0xffff, class} {
			word(v)
		}
		wide(title)
		word(0)
	}
	control(0x50000000, 10, 8, 430, 24, 1002, 0x82, consentText("consent.summary", "Summary: DotIsle is free and open-source. Settings and records are stored locally; weather, lyrics, and updates connect on demand. Scroll below to read the full terms.", "摘要：点屿免费开源，设置与记录仅保存在本机；天气、歌词与更新按需联网。下方可随时滚动查阅完整条款。"))
	control(0x50a10844, 10, 36, 430, 206, 1001, 0x81, "")
	control(0x50010000, 190, 252, 120, 18, 6, 0x80, consentText("consent.agree", "Agree & Continue", "同意并继续"))
	control(0x50010001, 320, 252, 120, 18, 7, 0x80, consentText("consent.decline", "Decline & Exit", "不同意并退出"))
	user := windows.NewLazySystemDLL("user32.dll")
	end := user.NewProc("EndDialog")
	callback := windows.NewCallback(func(hwnd, msg, wp, lp uintptr) uintptr {
		switch msg {
		case 0x110: // WM_INITDIALOG
			user.NewProc("SetDlgItemTextW").Call(hwnd, 1001, lp)
			button, _, _ := user.NewProc("GetDlgItem").Call(hwnd, 7)
			user.NewProc("SetFocus").Call(button)
			return 0
		case 0x111: // WM_COMMAND
			if id := wp & 0xffff; id == 6 || id == 7 || id == 2 {
				end.Call(hwnd, id)
				return 1
			}
		case 0x10: // WM_CLOSE
			end.Call(hwnd, 2)
			return 1
		}
		return 0
	})
	text, _ := windows.UTF16PtrFromString(strings.ReplaceAll(strings.ReplaceAll(activeText(), "\r\n", "\n"), "\n", "\r\n"))
	result, _, _ := user.NewProc("DialogBoxIndirectParamW").Call(0, uintptr(unsafe.Pointer(&template[0])), 0, callback, uintptr(unsafe.Pointer(text)))
	runtime.KeepAlive(template)
	runtime.KeepAlive(text)
	return result == 6
}
