package ui

import (
	"fmt"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// Optional offscreen captures through the production control-center views.
func TestNotificationDialogCaptures(t *testing.T) {
	out := os.Getenv("DOTISLE_NOTIFICATION_DIALOG_CAPTURE")
	if out == "" {
		t.Skip("notification dialog captures requested explicitly")
	}
	RegisterFonts()
	if err := os.MkdirAll(out, 0755); err != nil {
		t.Fatal(err)
	}
	previous := leafEditOpen["NotificationAllowedApps"]
	previousBlocked := leafEditOpen["NotificationBlockedApps"]
	previousDialog := dialogUI
	defer func() {
		leafEditOpen["NotificationAllowedApps"] = previous
		leafEditOpen["NotificationBlockedApps"] = previousBlocked
		dialogUI = previousDialog
	}()
	for _, dark := range []bool{false, true} {
		for _, kind := range []string{"notification-list", "application-notification-settings", "allowed-apps-editor", "blocked-apps-editor", "wechat-warning", "app-folder-editor", "app-reminder-editor"} {
			t.Run(fmt.Sprintf("%s-dark-%t", kind, dark), func(t *testing.T) {
				a := newTestApp(t)
				a.Shell60, a.Connected, a.Prefs.Dark = true, true, dark
				a.settings()["SettingsTheme"] = map[bool]string{true: "Dark", false: "Light"}[dark]
				a.Page = PageNotifications
				a.State["notificationState"] = map[string]any{"access": "compatible", "message": "通知接收已连接，提醒各应用的新通知"}
				a.State["notificationHistory"] = []any{map[string]any{
					"kind": "notice", "id": "fixture", "appId": "Windows.Example", "appName": strings.Repeat("来源应用名称", 10),
					"title": strings.Repeat("通知消息标题长度检查", 8), "body": strings.Repeat("检查正文是否侵入右侧按钮区域。", 8),
					"date": "2026-12-06", "clock": "12:34",
				}}
				leafEditOpen["NotificationAllowedApps"] = kind == "allowed-apps-editor"
				leafEditOpen["NotificationBlockedApps"] = kind == "blocked-apps-editor"
				switch kind {
				case "application-notification-settings", "allowed-apps-editor", "blocked-apps-editor":
					a.openSettings(242)
				case "app-reminder-editor":
					a.showRuleDialog = true
				case "wechat-warning":
					a.wechatWarning = &wechatWarning{deadline: time.Now().Add(10 * time.Second)}
				case "app-folder-editor":
					a.widgetEditor = &widgetEditorState{
						id: "fixture", kind: "appFolder", title: "开发工具", field: "caption", label: "网格模式 · 输入 4（2×2）或 9（3×3）", value: "9", limit: 2,
						appFolder: appFolderEditor{items: strings.Repeat("资源管理器|C:/Windows/explorer.exe\n", 8) + "计算器|C:/Windows/System32/calc.exe"},
					}
				}
				tt := ui.NewTester(a.View, 900, 640)
				tt.Frame()
				tt.Frame()
				if kind == "allowed-apps-editor" {
					a.settingsPanel.scroll.Y = 412
					tt.Frame()
				} else if kind == "blocked-apps-editor" {
					a.settingsPanel.scroll.Y = 504
					tt.Frame()
				}
				if err := saveCapture60(out, t.Name()[len("TestNotificationDialogCaptures/"):], tt.Image(), tt.Texts()); err != nil {
					t.Fatal(err)
				}
			})
		}
	}
}

func TestNotificationDeniedPermissionBannerActions(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Page = PageNotifications
	a.State["pendingPage"] = ""
	a.State["notificationState"] = map[string]any{
		"access":  "denied",
		"message": "仅启用任务栏消息提醒（Windows 通知未授权）",
	}
	var openedTarget string
	var sentCommand string
	a.openExternal = func(target string) error {
		openedTarget = target
		return nil
	}
	a.onCommand = func(name string, value any) {
		sentCommand = name
	}
	tt := ui.NewTester(a.View, 1100, 760)
	tt.Frame()
	if !tt.HasText("需要开启 Windows 通知访问权限") {
		t.Fatal("denied notification permission banner missing")
	}
	if err := tt.Click("打开系统通知设置"); err != nil {
		t.Fatalf("click settings link: %v", err)
	}
	if openedTarget != "ms-settings:privacy-notifications" {
		t.Fatalf("opened target = %q, want ms-settings:privacy-notifications", openedTarget)
	}
	if err := tt.Click("重新检查通知权限"); err != nil {
		t.Fatalf("click recheck: %v", err)
	}
	if sentCommand != "notificationRecheck" {
		t.Fatalf("command = %q, want notificationRecheck", sentCommand)
	}
}
