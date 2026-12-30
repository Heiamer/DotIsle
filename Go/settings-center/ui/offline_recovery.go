package ui

import (
	"fmt"
	"path/filepath"
	"strings"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// handleSidebarStatusClick 处理侧边栏底部状态按钮点击：
// 离线（!Connected）时弹出离线恢复面板，在线时进入交互手势教程。
func (a *App) handleSidebarStatusClick() {
	if !a.Connected {
		a.showOfflineRecovery = true
		a.Refresh()
		return
	}
	a.startGestureTutorial()
	a.Refresh()
}

func (a *App) launchIslandCoreAction() {
	if a.OnLaunchCore == nil {
		a.pushToast("当前环境未配置主程序启动器，请手动启动 LyricIsland.exe")
		return
	}
	if err := a.OnLaunchCore(); err != nil {
		a.pushToast("启动灵动岛主程序失败：" + err.Error())
		return
	}
	if a.OnReconnect != nil {
		a.OnReconnect()
	}
	a.showOfflineRecovery = false
	a.pushToast("正在启动灵动岛主程序并重新连接…")
	a.Refresh()
}

func (a *App) reconnectIslandAction() {
	if a.OnReconnect != nil {
		a.OnReconnect()
	}
	a.showOfflineRecovery = false
	a.pushToast("正在尝试立即重新连接灵动岛…")
	a.Refresh()
}

func (a *App) exportDiagnosticsAction() {
	exportFn := a.OnExportDiagnostics
	if exportFn == nil {
		exportFn = func() (string, error) {
			return a.ExportOfflineDiagnostics("zip")
		}
	}
	outPath, err := exportFn()
	if err != nil {
		a.pushToast("导出诊断包失败：" + err.Error())
		return
	}
	name := filepath.Base(outPath)
	if name == "" || name == "." {
		name = outPath
	}
	a.showOfflineRecovery = false
	a.pushToast(fmt.Sprintf("诊断包已导出：%s", name))
	a.Refresh()
}

// offlineRecoveryDialogView 渲染离线等待连接与崩溃熔断一键恢复浮层。
func (a *App) offlineRecoveryDialogView(w, h float32) {
	p := &a.Palette
	t := theme60(p)
	crashModel := buildCrashRecoveryBannerModel(a.CrashCircuitOpen, a.CrashBundlePath, a.RecoveryNotice, w)
	dw := min(w-40, float32(480))
	dh := float32(316)
	if crashModel.CircuitOpen {
		dh = 382
		if crashModel.BundlePath != "" {
			dh = 472
		}
	} else if strings.TrimSpace(a.ConnErr) != "" {
		dh = 348
	}
	open := true

	dialogBaseCompat(&open, func() {
		a.showOfflineRecovery = false
		a.requestRebuild()
	}, func(backdrop, panel ui.Element) {
		backdrop.Style(s.Background(AlphaCol(0, 0.42)))
		panel.Style(
			s.Width(dw), s.Height(dh), s.Radius(16),
			s.Background(Col(t.surface)), s.BorderWidth(1), s.BorderColor(Col(t.border)),
		).Label("离线恢复面板")
		panel.Children(func() {
			title := "灵动岛等待连接"
			subtitle := "当前未检测到灵动岛主程序在线。您可以直接启动主程序、立即触发重连，或导出离线诊断包以排查原因。"
			if crashModel.CircuitOpen {
				title = crashModel.Title
				subtitle = crashModel.Notice
			}
			heading60(title, 24, 22, 18, boolColor(crashModel.CircuitOpen, t.red, t.text), dw-84)
			IconButton(p, "关闭离线恢复面板", dw-54, 14, 36, 36, "close", false, true, func() {
				open = false
				a.showOfflineRecovery = false
			})

			label60(subtitle, 24, 54, 12.5, t.secondary, 400, dw-48)

			btnTop := float32(106)
			if crashModel.CircuitOpen {
				btnTop = 114
				if crashModel.BundlePath != "" {
					ui.Box().Style(
						s.Position(s.Absolute), s.Left(24), s.Top(btnTop), s.Width(dw-48), s.Height(56),
						s.Radius(10), s.Background(AlphaCol(t.red, 0.08)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.red, 0.28)),
					).IgnoreInput(true).Children(func() {
						label60("崩溃诊断包路径", 12, 8, 11.5, t.red, 600, dw-72).IgnoreInput(true)
						label60(crashModel.BundlePath, 12, 28, 11.5, t.text, 400, dw-72).Style(s.Overflow(s.Clip)).IgnoreInput(true)
					})
					btnTop += 68
					halfW := (dw - 56) / 2
					Button60(&t, "offline-open-bundle-dir", 24, btnTop, halfW, 38, "打开诊断目录", "folder", ButtonKindSecondary, crashModel.CanOpenDir, func() {
						a.openCrashBundleDirAction()
					})
					Button60(&t, "offline-copy-bundle-path", 32+halfW, btnTop, halfW, 38, "复制路径", "copy", ButtonKindSecondary, crashModel.CanCopyPath, func() {
						a.copyCrashBundlePathAction()
					})
					btnTop += 50
				}
				actionW := dw - 48
				Button60(&t, "offline-reset-circuit", 24, btnTop, actionW, 42, "重置熔断并重启", "play_arrow", ButtonKindPrimary, true, func() {
					a.resetCrashCircuitAction()
					if !a.showOfflineRecovery {
						open = false
					}
				})
				Button60(&t, "offline-export-diag", 24, btnTop+54, actionW, 42, "导出诊断包", "download", ButtonKindSecondary, true, func() {
					open = false
					a.exportDiagnosticsAction()
				})
				Button60(&t, "offline-reconnect", 24, btnTop+108, actionW, 42, "立即重连", "refresh", ButtonKindSecondary, true, func() {
					open = false
					a.reconnectIslandAction()
				})
				return
			}

			if errMsg := strings.TrimSpace(a.ConnErr); errMsg != "" {
				ui.Box().Style(
					s.Position(s.Absolute), s.Left(24), s.Top(100), s.Width(dw-48), s.Height(34),
					s.Radius(8), s.Background(AlphaCol(t.orange, 0.12)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.orange, 0.32)),
				).IgnoreInput(true).Children(func() {
					label60("最近连接状态："+errMsg, 10, 8, 11.5, t.orange, 500, dw-68).Style(s.Overflow(s.Clip)).IgnoreInput(true)
				})
				btnTop = 146
			}

			actionW := dw - 48
			Button60(&t, "offline-launch-core", 24, btnTop, actionW, 42, "启动灵动岛主程序", "play_arrow", ButtonKindPrimary, true, func() {
				open = false
				a.launchIslandCoreAction()
			})
			Button60(&t, "offline-reconnect", 24, btnTop+54, actionW, 42, "立即重连", "refresh", ButtonKindSecondary, true, func() {
				open = false
				a.reconnectIslandAction()
			})
			Button60(&t, "offline-export-diag", 24, btnTop+108, actionW, 42, "导出诊断包", "download", ButtonKindSecondary, true, func() {
				open = false
				a.exportDiagnosticsAction()
			})
		})
	})
}
