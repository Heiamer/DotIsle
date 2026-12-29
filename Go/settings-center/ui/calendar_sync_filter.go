package ui

import (
	"dotisle/settings/i18n"
	"unicode/utf16"
)

var calendarIcsFileFilter = tr(i18n.KeyUiCalendarSyncFilter5b211b83)

// encodeWin32FileFilter 将包含嵌入式 '\x00' 分隔符的 Win32 OPENFILENAMEW 过滤器字符串
// 安全编码为 UTF-16 切片（避免 syscall.StringToUTF16 遇到 NUL 直接 panic），并保证以双 0x0000 结尾。
func encodeWin32FileFilter(filter string) []uint16 {
	buf := utf16.Encode([]rune(filter))
	switch {
	case len(buf) == 0:
		return []uint16{0, 0}
	case len(buf) >= 2 && buf[len(buf)-1] == 0 && buf[len(buf)-2] == 0:
		return buf
	case buf[len(buf)-1] == 0:
		return append(buf, 0)
	default:
		return append(buf, 0, 0)
	}
}
