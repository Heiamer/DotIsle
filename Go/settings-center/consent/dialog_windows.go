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

const consentSummaryZh = "欢迎使用点屿 DotIsle，开始前请了解以下要点：\r\n\r\n" +
	"• 本地优先：您的设置、待办、计时与通知历史均保存在本机，不会将消息正文或待办上传给开发者。\r\n\r\n" +
	"• 按需联网：仅天气查询、歌词与封面检索及检查更新会访问第三方或镜像服务，各项联网功能均可随时关闭。\r\n\r\n" +
	"• 免费开源、按现状提供：点屿仅供日常桌面辅助，重要事项请以权威信息为准，您可随时展开阅读完整法律声明。"

const consentSummaryEn = "Welcome to DotIsle. Before you begin, please review these key points:\r\n\r\n" +
	"• Local-first: Your settings, tasks, timers, and notification history stay on this device and are never uploaded to the developer.\r\n\r\n" +
	"• On-demand network: Only weather, lyrics/artwork lookup, and update checks access third-party or mirror services; each can be turned off anytime.\r\n\r\n" +
	"• Free & open-source, provided as-is: DotIsle is a desktop utility. You may expand the full legal disclaimer below at any time."

// A modal consent dialog with a concise summary, an always-enabled accept
// button, and an expandable full legal disclaimer view. Closing it never
// records acceptance.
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
	word(5)
	for _, v := range []uint16{0, 0, 450, 236, 0, 0} {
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
	expandText := consentText("consent.expand_terms", "Show Full Terms ▾", "展开完整条款 ▾")
	collapseText := consentText("consent.collapse_terms", "Hide Full Terms ▴", "收起完整条款 ▴")
	control(0x50a10844, 10, 10, 430, 174, 1001, 0x81, "")
	control(0x50000000, 10, 190, 430, 12, 1002, 0x82, consentText("consent.inline_prompt", "Click \"Agree & Continue\" to start right away, or expand the full terms.", "点击「同意并继续」即可立即使用，或展开阅读完整条款。"))
	control(0x50010000, 10, 208, 124, 18, 1003, 0x80, expandText)
	control(0x50010000, 210, 208, 110, 18, 7, 0x80, consentText("consent.decline", "Decline & Exit", "不同意并退出"))
	control(0x50010001, 330, 208, 110, 18, 6, 0x80, consentText("consent.agree", "Agree & Continue", "同意并继续"))
	user := windows.NewLazySystemDLL("user32.dll")
	end := user.NewProc("EndDialog")
	setText := user.NewProc("SetDlgItemTextW")
	summaryPtr, _ := windows.UTF16PtrFromString(consentText("consent.summary_body", consentSummaryEn, consentSummaryZh))
	fullPtr, _ := windows.UTF16PtrFromString(strings.ReplaceAll(strings.ReplaceAll(activeText(), "\r\n", "\n"), "\n", "\r\n"))
	expandLabel, _ := windows.UTF16PtrFromString(expandText)
	collapseLabel, _ := windows.UTF16PtrFromString(collapseText)
	expanded := false
	callback := windows.NewCallback(func(hwnd, msg, wp, lp uintptr) uintptr {
		switch msg {
		case 0x110: // WM_INITDIALOG
			setText.Call(hwnd, 1001, uintptr(unsafe.Pointer(summaryPtr)))
			button, _, _ := user.NewProc("GetDlgItem").Call(hwnd, 6)
			user.NewProc("SetFocus").Call(button)
			return 0
		case 0x111: // WM_COMMAND
			switch id := wp & 0xffff; id {
			case 1003:
				expanded = !expanded
				if expanded {
					setText.Call(hwnd, 1001, uintptr(unsafe.Pointer(fullPtr)))
					setText.Call(hwnd, 1003, uintptr(unsafe.Pointer(collapseLabel)))
				} else {
					setText.Call(hwnd, 1001, uintptr(unsafe.Pointer(summaryPtr)))
					setText.Call(hwnd, 1003, uintptr(unsafe.Pointer(expandLabel)))
				}
				return 1
			case 6, 7, 2:
				end.Call(hwnd, id)
				return 1
			}
		case 0x10: // WM_CLOSE
			end.Call(hwnd, 2)
			return 1
		}
		return 0
	})
	result, _, _ := user.NewProc("DialogBoxIndirectParamW").Call(0, uintptr(unsafe.Pointer(&template[0])), 0, callback, 0)
	runtime.KeepAlive(template)
	runtime.KeepAlive(summaryPtr)
	runtime.KeepAlive(fullPtr)
	runtime.KeepAlive(expandLabel)
	runtime.KeepAlive(collapseLabel)
	return result == 6
}
