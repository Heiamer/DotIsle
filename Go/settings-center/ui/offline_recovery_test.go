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

func TestCrashRecoveryBannerModelStatesAndEmptyPathGuard(t *testing.T) {
	// 1. 正常状态：高度为 0，不渲染横幅
	idle := buildCrashRecoveryBannerModel(false, "", "", 1024)
	if idle.Visible || idle.Height != 0 {
		t.Fatalf("normal state must have 0 height and invisible banner: %+v", idle)
	}

	// 2. 熔断态但诊断包路径为空：禁止伪造路径，禁用打开目录与复制按钮
	noPath := buildCrashRecoveryBannerModel(true, "   ", "连续异常退出已触发熔断", 1024)
	if !noPath.Visible || !noPath.CircuitOpen || noPath.Height <= 0 {
		t.Fatalf("expected visible circuit-open banner: %+v", noPath)
	}
	if noPath.BundlePath != "" || noPath.PathSummary != "" || noPath.CanOpenDir || noPath.CanCopyPath {
		t.Fatalf("empty bundle path must disable open/copy and never fabricate path: %+v", noPath)
	}

	// 3. 熔断态且存在真实路径：桌面宽屏与窄屏均正确生成摘要
	wide := buildCrashRecoveryBannerModel(true, `C:\Users\Alice\AppData\Local\DotIsle\Diagnostics\crash-2026.zip`, "触发熔断", 1080)
	if !wide.CanOpenDir || !wide.CanCopyPath || !strings.Contains(wide.PathSummary, "crash-2026.zip") {
		t.Fatalf("unexpected wide banner model: %+v", wide)
	}
	narrow := buildCrashRecoveryBannerModel(true, `C:\Users\Alice\AppData\Local\DotIsle\Diagnostics\crash-2026.zip`, "触发熔断", 680)
	if narrow.Height <= wide.Height || !strings.Contains(narrow.PathSummary, "crash-2026.zip") {
		t.Fatalf("expected taller compact banner on narrow viewport: wide=%+v narrow=%+v", wide, narrow)
	}
}

func TestCrashRecoveryBannerActionsAndReconnectClearsCircuit(t *testing.T) {
	var openedPath, copiedPath string
	resetCalls := 0

	app := &App{
		Connected:           false,
		CrashCircuitOpen:    true,
		CrashBundlePath:     `C:\Temp\diag.zip`,
		RecoveryNotice:      "主程序已触发崩溃熔断",
		showOfflineRecovery: true,
		OnOpenCrashBundleDir: func(path string) error {
			openedPath = path
			return nil
		},
		OnCopyCrashBundlePath: func(path string) bool {
			copiedPath = path
			return true
		},
		OnResetCrashCircuit: func() error {
			resetCalls++
			return errors.New("spawn denied")
		},
	}

	app.openCrashBundleDirAction()
	if openedPath != `C:\Temp\diag.zip` {
		t.Fatalf("expected openCrashBundleDirAction to pass real path, got %q", openedPath)
	}

	app.copyCrashBundlePathAction()
	if copiedPath != `C:\Temp\diag.zip` {
		t.Fatalf("expected copyCrashBundlePathAction to pass real path, got %q", copiedPath)
	}

	// 重置失败时必须保留熔断状态与弹窗，且提示真实错误
	app.resetCrashCircuitAction()
	if resetCalls != 1 || !app.CrashCircuitOpen || !app.showOfflineRecovery || !strings.Contains(app.toast, "spawn denied") {
		t.Fatalf("reset failure must preserve circuit state and dialog: calls=%d circuit=%v open=%v toast=%q",
			resetCalls, app.CrashCircuitOpen, app.showOfflineRecovery, app.toast)
	}

	// 重置成功关闭弹窗，等待真正重连后由 ApplyPacketWithError 清除 CrashCircuitOpen
	app.OnResetCrashCircuit = func() error {
		resetCalls++
		return nil
	}
	app.resetCrashCircuitAction()
	if resetCalls != 2 || app.showOfflineRecovery {
		t.Fatalf("reset success should close dialog: calls=%d open=%v", resetCalls, app.showOfflineRecovery)
	}

	// 重新连通后清除 CrashCircuitOpen 与 diagCircuitOpen
	app.ApplyCrashRecoveryState(true, `C:\Temp\diag.zip`, "触发熔断")
	app.ApplyPacketWithError(map[string]any{"version": "6.0.3"}, true, "", nil)
	if app.CrashCircuitOpen || app.diagCircuitOpen || app.RecoveryNotice != "" {
		t.Fatalf("reconnect must clear circuit breaker flags: circuit=%v diag=%v notice=%q",
			app.CrashCircuitOpen, app.diagCircuitOpen, app.RecoveryNotice)
	}
}
