package ui

import (
	"errors"
	"strings"
	"testing"
)

func TestSidebarStatusClickOfflineVsOnlineRouting(t *testing.T) {
	// 1. 离线状态点击「等待连接」应弹出离线恢复面板，而非进入离线不可用的手势教程
	offlineApp := &App{Connected: false}
	offlineApp.handleSidebarStatusClick()
	if !offlineApp.showOfflineRecovery {
		t.Fatalf("expected offline click to open offline recovery panel")
	}
	if offlineApp.gestureTutorial != nil {
		t.Fatalf("offline click must not launch gesture tutorial")
	}

	// 2. 在线状态点击「灵动岛运行中」应进入手势教程，而非离线恢复面板
	onlineApp := &App{Connected: true}
	onlineApp.handleSidebarStatusClick()
	if onlineApp.showOfflineRecovery {
		t.Fatalf("online click must not open offline recovery panel")
	}
	if onlineApp.gestureTutorial == nil {
		t.Fatalf("expected online click to open gesture tutorial")
	}
}

func TestOfflineRecoveryActions(t *testing.T) {
	launchCount := 0
	reconnectCount := 0
	exportCount := 0

	app := &App{
		Connected:           false,
		showOfflineRecovery: true,
		OnLaunchCore: func() error {
			launchCount++
			return nil
		},
		OnReconnect: func() {
			reconnectCount++
		},
		OnExportDiagnostics: func() (string, error) {
			exportCount++
			return `/tmp/dotisle-diagnostics-test.zip`, nil
		},
	}

	// 启动灵动岛主程序（成功后同时触发重连并关闭浮层）
	app.launchIslandCoreAction()
	if launchCount != 1 || reconnectCount != 1 || app.showOfflineRecovery {
		t.Fatalf("launch action mismatch: launch=%d reconnect=%d open=%v", launchCount, reconnectCount, app.showOfflineRecovery)
	}

	// 立即重连
	app.showOfflineRecovery = true
	app.reconnectIslandAction()
	if reconnectCount != 2 || app.showOfflineRecovery {
		t.Fatalf("reconnect action mismatch: reconnect=%d open=%v", reconnectCount, app.showOfflineRecovery)
	}

	// 导出诊断包
	app.showOfflineRecovery = true
	app.exportDiagnosticsAction()
	if exportCount != 1 || app.showOfflineRecovery || !strings.Contains(app.toast, "dotisle-diagnostics-test.zip") {
		t.Fatalf("export action mismatch: export=%d open=%v toast=%q", exportCount, app.showOfflineRecovery, app.toast)
	}

	// 启动失败应保留浮层并给出错误提示
	app.showOfflineRecovery = true
	app.OnLaunchCore = func() error { return errors.New("missing exe") }
	app.launchIslandCoreAction()
	if !app.showOfflineRecovery || !strings.Contains(app.toast, "missing exe") {
		t.Fatalf("launch failure should keep panel open and toast error: open=%v toast=%q", app.showOfflineRecovery, app.toast)
	}
}

func TestOpenWindowsNotificationSettingsDispatchesInboxAction(t *testing.T) {
	var gotCmd string
	var gotAction string
	app := &App{
		Connected: true,
		onCommand: func(name string, value any) {
			gotCmd = name
			if m, ok := value.(map[string]any); ok {
				gotAction, _ = m["action"].(string)
			}
		},
	}
	app.openWindowsNotificationSettings()
	if gotCmd != "inboxAction" || gotAction != "openSettings" {
		t.Fatalf("expected inboxAction/openSettings, got cmd=%q action=%q", gotCmd, gotAction)
	}
}
