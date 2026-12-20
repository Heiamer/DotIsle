package diagnostics

import (
	"errors"
	"fmt"
	"strings"
	"unicode"

	"dotisle/settings/i18n"
)

// KeyedError represents a localizable user-facing error identified by an i18n
// catalog key, optional safe format arguments, and an optional raw cause kept
// for diagnostic logs.
type KeyedError struct {
	Key   string
	Args  []any
	Cause error
}

// NewKeyError constructs a localizable error backed by an i18n catalog key.
func NewKeyError(key string, args ...any) *KeyedError {
	return &KeyedError{Key: key, Args: args}
}

// WrapKeyError constructs a localizable error backed by an i18n catalog key
// while preserving the underlying technical cause for logs and errors.Is/As.
func WrapKeyError(key string, cause error, args ...any) *KeyedError {
	return &KeyedError{Key: key, Args: args, Cause: cause}
}

// Localized renders the user-facing error message in the active locale.
func (e *KeyedError) Localized() string {
	if e == nil {
		return ""
	}
	if len(e.Args) > 0 {
		return i18n.Tf(e.Key, e.Args...)
	}
	return i18n.T(e.Key)
}

// Error implements the error interface using the localized user-facing message.
func (e *KeyedError) Error() string {
	return e.Localized()
}

// Raw returns the technical error detail suitable for diagnostic logs.
func (e *KeyedError) Raw() string {
	if e == nil {
		return ""
	}
	if e.Cause != nil {
		return fmt.Sprintf("%s: %v", e.Key, e.Cause)
	}
	return e.Key
}

// Unwrap returns the underlying technical cause.
func (e *KeyedError) Unwrap() error {
	if e == nil {
		return nil
	}
	return e.Cause
}

// UserError separates a plain localized user-facing message (with recovery
// guidance) from the raw technical error string preserved for diagnostic logs
// and expandable/copyable troubleshooting views.
type UserError struct {
	Summary string
	Raw     string
}

// MapUserError translates a Go error into a localized user-facing message
// while preserving the raw error string for diagnostics.
func MapUserError(action string, err error) UserError {
	if err == nil {
		return UserError{}
	}
	var ke *KeyedError
	if errors.As(err, &ke) {
		return UserError{
			Summary: ke.Localized(),
			Raw:     ke.Raw(),
		}
	}
	return MapBackendMessage(action, err.Error())
}

// MapBackendMessage translates a raw backend reply message or Go error string
// into a localized user-facing message with recovery guidance.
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
			Summary: i18n.T("err.backend.unknown_setting"),
			Raw:     rawTrimmed,
		}
	case strings.Contains(lower, "invalid request field") || strings.Contains(lower, "invalid request or storage failure"):
		return UserError{
			Summary: i18n.T("err.backend.invalid_request"),
			Raw:     rawTrimmed,
		}
	case strings.Contains(lower, "unknown command") || strings.Contains(lower, "unsupported command"):
		return UserError{
			Summary: i18n.T("err.backend.unknown_command"),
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
			Summary: i18n.T("err.backend.pipe_disconnected"),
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
			Summary: i18n.T("err.backend.permission_denied"),
			Raw:     rawTrimmed,
		}
	}

	// 4. Disk space errors.
	if containsAny(lower,
		"no space left", "disk full", "not enough space", "there is not enough space", "磁盘空间不足",
	) {
		return UserError{
			Summary: i18n.T("err.backend.disk_full"),
			Raw:     rawTrimmed,
		}
	}

	// 5. Missing file or directory errors.
	if containsAny(lower,
		"no such file", "cannot find the file", "cannot find the path",
		"file does not exist", "path does not exist", "系统找不到指定的文件", "系统找不到指定的路径",
	) {
		return UserError{
			Summary: i18n.T("err.backend.file_not_found"),
			Raw:     rawTrimmed,
		}
	}

	// 6. JSON / config / parse / decode errors.
	if containsAny(lower,
		"json:", "unmarshal", "unexpected end", "invalid character", "syntax error", "decode", "parse ",
	) {
		return UserError{
			Summary: i18n.T("err.backend.invalid_format"),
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
			Summary: i18n.T("err.backend.auth_failed"),
			Raw:     rawTrimmed,
		}
	}

	// 8. Network / TLS / DNS errors.
	if containsAny(lower,
		"tls:", "x509:", "certificate", "dial tcp", "no such host",
		"network is unreachable", "i/o timeout", "http:", "https:", "wsarecv", "wsasend",
	) {
		return UserError{
			Summary: i18n.T("err.backend.network_failed"),
			Raw:     rawTrimmed,
		}
	}

	// 9. Action-specific friendly fallbacks for system utilities (clipboard, shell open).
	switch action {
	case "复制", "剪贴板", "Copy", "Clipboard":
		return UserError{
			Summary: i18n.T("err.backend.clipboard_failed"),
			Raw:     rawTrimmed,
		}
	case "打开链接", "外部链接", "Open link", "External link":
		return UserError{
			Summary: i18n.T("err.backend.open_url_failed"),
			Raw:     rawTrimmed,
		}
	case "打开目录", "数据目录", "Open folder", "Data directory":
		return UserError{
			Summary: i18n.T("err.backend.open_dir_failed"),
			Raw:     rawTrimmed,
		}
	}

	// 10. Preserve already-localized catalog error messages (e.g. from KeyedError.Error()).
	if i18n.MatchesCatalogPrefix("err.", rawTrimmed) {
		return UserError{
			Summary: rawTrimmed,
			Raw:     rawTrimmed,
		}
	}

	// 11. Preserve already-clean Chinese user messages (such as legacy external
	// C++ or Rust replies) when they do not contain raw technical tokens,
	// applying i18n.Tr fallback when an English translation exists.
	if isPlainChineseMessage(rawTrimmed) {
		return UserError{
			Summary: i18n.Tr(rawTrimmed),
			Raw:     rawTrimmed,
		}
	}

	// 12. Generic safe fallback for any remaining raw English / technical error.
	return UserError{
		Summary: fallbackUserMessage(action),
		Raw:     rawTrimmed,
	}
}

func fallbackUserMessage(action string) string {
	act := strings.TrimSpace(action)
	if act == "" {
		return i18n.T("err.backend.generic")
	}
	return i18n.Tf("err.backend.action_failed", i18n.Tr(act))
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
