package diagnostics

import (
	"strings"
	"unicode"
)

// UserError separates a plain Chinese user-facing message (with recovery
// guidance) from the raw technical error string preserved for diagnostic logs
// and expandable/copyable troubleshooting views.
type UserError struct {
	Summary string
	Raw     string
}

// MapUserError translates a Go error into a plain Chinese user-facing message
// while preserving the raw error string for diagnostics.
func MapUserError(action string, err error) UserError {
	if err == nil {
		return UserError{}
	}
	return MapBackendMessage(action, err.Error())
}

// MapBackendMessage translates a raw backend reply message or Go error string
// into a plain Chinese user-facing message with recovery guidance.
func MapBackendMessage(action, raw string) UserError {
	rawTrimmed := strings.TrimSpace(raw)
	if rawTrimmed == "" {
		return UserError{
			Summary: fallbackUserMessage(action),
			Raw:     "",
		}
	}

	lower := strings.ToLower(rawTrimmed)

	// 1. Known backend IPC / setting errors (including GitHub #17 & settings.cpp).
	switch {
	case strings.Contains(lower, "unknown setting") || strings.Contains(lower, "invalid setting"):
		return UserError{
			Summary: "当前灵动岛核心不支持此设置项，请更新或重启点屿后重试。",
			Raw:     rawTrimmed,
		}
	case strings.Contains(lower, "invalid request field") || strings.Contains(lower, "invalid request or storage failure"):
		return UserError{
			Summary: "请求参数无效或数据写入受阻，请重试或检查数据目录权限。",
			Raw:     rawTrimmed,
		}
	case strings.Contains(lower, "unknown command") || strings.Contains(lower, "unsupported command"):
		return UserError{
			Summary: "当前灵动岛版本不支持该操作，请更新或重启点屿后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 2. Named pipe / IPC transport / timeout errors.
	if containsAny(lower,
		"pipe", "timeout", "timed out", "deadline exceeded", "eof",
		"broken pipe", "connection refused", "connection reset",
		"all pipe instances are busy", "no process is on the other end",
		"the pipe has been ended", "pipe is being closed", "closed",
	) {
		return UserError{
			Summary: "与灵动岛核心服务的连接暂时中断或超时，请确认点屿正在运行后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 3. Permission / access / file lock errors.
	if containsAny(lower,
		"access is denied", "permission denied", "access denied",
		"operation not permitted", "read-only file system",
		"being used by another process", "sharing violation", "拒绝访问",
	) {
		return UserError{
			Summary: "系统权限不足或文件正被占用，请关闭占用程序或检查目录写入权限后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 4. Disk space errors.
	if containsAny(lower,
		"no space left", "disk full", "not enough space", "there is not enough space", "磁盘空间不足",
	) {
		return UserError{
			Summary: "磁盘空间不足，请清理空间后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 5. Missing file or directory errors.
	if containsAny(lower,
		"no such file", "cannot find the file", "cannot find the path",
		"file does not exist", "path does not exist", "系统找不到指定的文件", "系统找不到指定的路径",
	) {
		return UserError{
			Summary: "未找到所需的文件或目录，请检查路径是否存在后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 6. JSON / config / parse / decode errors.
	if containsAny(lower,
		"json:", "unmarshal", "unexpected end", "invalid character", "syntax error", "decode", "parse ",
	) {
		return UserError{
			Summary: "本地配置或数据格式异常，请稍后重试；若反复出现可导出诊断包排查。",
			Raw:     rawTrimmed,
		}
	}

	// 7. Authentication / mailbox / credential errors.
	if containsAny(lower,
		"authentication failed", "invalid credentials", "login failed",
		"unauthorized", "401", "403", "forbidden", "bad username", "invalid password",
		"imap", "sasl", "auth ",
	) {
		return UserError{
			Summary: "账号验证未通过，请核对邮箱地址、授权码或访问凭据后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 8. Network / TLS / DNS errors.
	if containsAny(lower,
		"tls:", "x509:", "certificate", "dial tcp", "no such host",
		"network is unreachable", "i/o timeout", "http:", "https:", "wsarecv", "wsasend",
	) {
		return UserError{
			Summary: "网络连接失败，请检查网络、代理设置或服务器地址后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 9. Action-specific friendly fallbacks for system utilities (clipboard, shell open).
	switch action {
	case "复制", "剪贴板":
		return UserError{
			Summary: "无法写入系统剪贴板，请稍后重试。",
			Raw:     rawTrimmed,
		}
	case "打开链接", "外部链接":
		return UserError{
			Summary: "无法调用系统浏览器打开链接，请稍后重试。",
			Raw:     rawTrimmed,
		}
	case "打开目录", "数据目录":
		return UserError{
			Summary: "无法打开或准备数据目录，请检查目录权限后重试。",
			Raw:     rawTrimmed,
		}
	}

	// 10. Preserve already-clean Chinese user messages (such as form validation
	// or domain-specific Chinese guidance) when they do not contain raw technical tokens.
	if isPlainChineseMessage(rawTrimmed) {
		return UserError{
			Summary: rawTrimmed,
			Raw:     rawTrimmed,
		}
	}

	// 11. Generic safe fallback for any remaining raw English / technical error.
	return UserError{
		Summary: fallbackUserMessage(action),
		Raw:     rawTrimmed,
	}
}

func fallbackUserMessage(action string) string {
	act := strings.TrimSpace(action)
	if act == "" {
		return "操作未能完成，请稍后重试；如需排查可在错误记录中查看技术详情。"
	}
	return act + "失败，请稍后重试；如需排查可在错误记录中查看技术详情。"
}

func containsAny(s string, patterns ...string) bool {
	for _, p := range patterns {
		if strings.Contains(s, p) {
			return true
		}
	}
	return false
}

// isPlainChineseMessage returns true when s contains Han characters and does
// not look like a raw Go, Win32, or system error string.
func isPlainChineseMessage(s string) bool {
	hasHan := false
	for _, r := range s {
		if unicode.Is(unicode.Han, r) {
			hasHan = true
			break
		}
	}
	if !hasHan {
		return false
	}
	lower := strings.ToLower(s)
	if containsAny(lower,
		"0x", "syscall", "windows:", "error:", "err:", "open ", "mkdir ", "rename ",
		"remove ", "stat ", "createfile", "hresult", "invalid ", "unknown ",
		"failed:", "panic", "nil pointer", "stack",
	) {
		return false
	}
	return true
}
