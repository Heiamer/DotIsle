package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestShelfClipboardInboxSettingsTabWiring(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.State["fileShelf"] = map[string]any{"count": float64(2), "maxItems": float64(24)}
	a.State["clipboardHistory"] = map[string]any{"count": float64(3), "privacySkipped": float64(1)}
	a.State["notificationInbox"] = map[string]any{
		"count":       float64(2),
		"unreadCount": float64(1),
		"access":      "denied",
		"message":     "Windows 通知未授权",
	}

	var sent []string
	a.onCommand = func(name string, value any) {
		sent = append(sent, name)
	}

	a.openSettings(tabShelfClipboardInbox)
	tt := ui.NewTester(a.View, 960, 760)
	tt.Frame()

	if a.SettingsTab != tabShelfClipboardInbox {
		t.Fatalf("expected tab %d, got %d", tabShelfClipboardInbox, a.SettingsTab)
	}
	for _, expectedText := range []string{"文件暂存架（OLE 拖拽）", "剪贴板历史", "隐私与密码管理器保护", "通知收件箱"} {
		if !tt.HasText(expectedText) {
			t.Fatalf("expected text %q to be rendered on productivity settings tab", expectedText)
		}
	}

	if err := tt.Click("启用文件暂存架"); err != nil {
		t.Fatalf("click FileShelfEnabled toggle failed: %v", err)
	}
	tt.Frame()
	if err := tt.Click("刷新通知收件箱"); err != nil {
		t.Fatalf("click inboxRefresh failed: %v", err)
	}
	tt.Frame()

	foundRefresh := false
	for _, cmd := range sent {
		if cmd == "inboxRefresh" {
			foundRefresh = true
		}
	}
	if !foundRefresh {
		t.Fatalf("expected inboxRefresh command to be dispatched, got %v", sent)
	}
}
