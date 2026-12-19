package diagnostics

import (
	"errors"
	"strings"
	"testing"
)

func TestMapBackendMessageKnownPatterns(t *testing.T) {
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
