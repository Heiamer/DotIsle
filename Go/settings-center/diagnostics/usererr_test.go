package diagnostics

import (
	"errors"
	"strings"
	"testing"

	"dotisle/settings/i18n"
)

func setTestLocale(t *testing.T, lang string) {
	t.Helper()
	prev := i18n.Language()
	i18n.SetLanguage(lang)
	t.Cleanup(func() {
		i18n.SetLanguage(prev)
	})
}

func TestMapBackendMessageKnownPatterns(t *testing.T) {
	setTestLocale(t, i18n.LangZhCN)

	tests := []struct {
		name        string
		action      string
		raw         string
		wantContain string
		forbidRaw   bool
	}{
		{
			name:        "unknown setting from issue 17",
			action:      "保存设置",
			raw:         "unknown setting",
			wantContain: "不支持此设置项",
			forbidRaw:   true,
		},
		{
			name:        "invalid setting",
			action:      "保存设置",
			raw:         "invalid setting",
			wantContain: "不支持此设置项",
			forbidRaw:   true,
		},
		{
			name:        "invalid request field from settings.cpp",
			action:      "保存设置",
			raw:         "invalid request field",
			wantContain: "请求参数无效",
			forbidRaw:   true,
		},
		{
			name:        "pipe timeout",
			action:      "请求",
			raw:         "pipe timeout",
			wantContain: "连接暂时中断或超时",
			forbidRaw:   true,
		},
		{
			name:        "permission denied",
			action:      "偏好保存",
			raw:         "open C:\\ProgramData\\prefs.json: Access is denied.",
			wantContain: "权限不足",
			forbidRaw:   true,
		},
		{
			name:        "json unmarshal error",
			action:      "布局读取",
			raw:         "json: cannot unmarshal string into Go value of type int",
			wantContain: "格式异常",
			forbidRaw:   true,
		},
		{
			name:        "tls network error",
			action:      "邮箱连接",
			raw:         "dial tcp 1.2.3.4:993: i/o timeout",
			wantContain: "连接暂时中断或超时",
			forbidRaw:   true,
		},
		{
			name:        "clipboard failure",
			action:      "复制",
			raw:         "OpenClipboard failed with 5",
			wantContain: "剪贴板",
			forbidRaw:   true,
		},
		{
			name:        "preserves clean Chinese validation message",
			action:      "模块操作",
			raw:         "模块正在校验",
			wantContain: "模块正在校验",
			forbidRaw:   false,
		},
		{
			name:        "preserves clean Chinese wallpaper message",
			action:      "壁纸加载",
			raw:         "找不到图片，请重新选择",
			wantContain: "找不到图片，请重新选择",
			forbidRaw:   false,
		},
		{
			name:        "unknown English fallback hides raw text",
			action:      "布局保存",
			raw:         "unexpected internal state foo_bar_42",
			wantContain: "布局保存失败",
			forbidRaw:   true,
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			got := MapUserError(tc.action, errors.New(tc.raw))
			if !strings.Contains(got.Summary, tc.wantContain) {
				t.Fatalf("Summary=%q, want substring %q", got.Summary, tc.wantContain)
			}
			if got.Raw != tc.raw {
				t.Fatalf("Raw=%q, want %q", got.Raw, tc.raw)
			}
			if tc.forbidRaw && strings.Contains(got.Summary, tc.raw) {
				t.Fatalf("Summary %q must not expose raw error %q", got.Summary, tc.raw)
			}
		})
	}
}

func TestMapBackendMessageEnglishLocale(t *testing.T) {
	setTestLocale(t, i18n.LangEnUS)

	tests := []struct {
		name        string
		action      string
		raw         string
		wantContain string
	}{
		{"unknown setting", "Save", "unknown setting", "not supported"},
		{"invalid request", "Save", "invalid request field", "Invalid request"},
		{"unknown command", "Run", "unsupported command", "not supported"},
		{"pipe timeout", "Request", "pipe timeout", "interrupted or timed out"},
		{"permission denied", "Save", "Access is denied.", "Insufficient permissions"},
		{"disk full", "Save", "no space left on device", "Insufficient disk space"},
		{"file not found", "Load", "no such file or directory", "not found"},
		{"json error", "Load", "json: cannot unmarshal", "format is invalid"},
		{"auth error", "Login", "authentication failed", "authentication failed"},
		{"network error", "Connect", "tls: handshake failure", "Network connection failed"},
		{"clipboard", "Copy", "OpenClipboard failed", "clipboard"},
		{"open url", "Open link", "ShellExecute failed", "system browser"},
		{"open dir", "Open folder", "CreateDirectory failed", "data directory"},
		{"generic fallback", "", "unexpected_internal_42", "could not be completed"},
		{"action fallback", "Save layout", "unexpected_internal_42", "Save layout failed"},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			got := MapUserError(tc.action, errors.New(tc.raw))
			if !strings.Contains(strings.ToLower(got.Summary), strings.ToLower(tc.wantContain)) {
				t.Fatalf("en-US Summary=%q, want substring %q", got.Summary, tc.wantContain)
			}
			if got.Raw != tc.raw {
				t.Fatalf("Raw=%q, want %q", got.Raw, tc.raw)
			}
			if strings.Contains(got.Summary, "请") || strings.Contains(got.Summary, "失败") {
				t.Fatalf("en-US Summary must not contain hardcoded Chinese: %q", got.Summary)
			}
		})
	}
}

func TestKeyedErrorLocalizationAndCausePreservation(t *testing.T) {
	cause := errors.New("dial tcp 127.0.0.1:993: connectex: connection refused")
	err := WrapKeyError("err.mailbox.connect_failed", cause)
	if !errors.Is(err, cause) {
		t.Fatal("KeyedError did not unwrap underlying cause")
	}

	setTestLocale(t, i18n.LangZhCN)
	zh := MapUserError("邮箱连接", err)
	if !strings.Contains(zh.Summary, "未连接到邮箱服务器") {
		t.Fatalf("zh-CN KeyedError Summary=%q", zh.Summary)
	}
	if !strings.Contains(zh.Raw, cause.Error()) {
		t.Fatalf("KeyedError Raw=%q must preserve cause", zh.Raw)
	}

	i18n.SetLanguage(i18n.LangEnUS)
	en := MapUserError("Mail", err)
	if !strings.Contains(en.Summary, "Could not connect to the mail server") {
		t.Fatalf("en-US KeyedError Summary=%q", en.Summary)
	}
	if !strings.Contains(en.Raw, cause.Error()) {
		t.Fatalf("en-US KeyedError Raw=%q must preserve cause", en.Raw)
	}

	// Passing a KeyedError's localized Error() string through MapBackendMessage preserves it.
	fromStr := MapBackendMessage("Desktop", NewKeyError("err.desktop.abi_mismatch", 2).Error())
	if !strings.Contains(fromStr.Summary, "Incompatible desktop widget ABI version: 2") {
		t.Fatalf("MapBackendMessage did not preserve localized KeyedError string: %q", fromStr.Summary)
	}
}
