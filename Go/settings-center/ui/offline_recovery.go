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

// offlineRecoveryDialogView 渲染离线等待连接一键恢复浮层（启动主程序 / 立即重连 / 导出诊断包）。
func (a *App) offlineRecoveryDialogView(w, h float32) {
	p := &a.Palette
	t := theme60(p)
	dw := min(w-40, float32(460))
	dh := float32(316)
	if strings.TrimSpace(a.ConnErr) != "" {
		dh = 348
	}
	open := true

	dialogBaseCompat(&open, func() {
		a.showOfflineRecovery = false
		a.requestRebuild()
	}, func(backdrop, panel ui.Element) {
		backdrop.Style(s.Background(AlphaCol(0, 0.42)))
		panel.Style(s.Width(dw), s.Height(dh)).Label("离线恢复面板")
		modalSurface60(&panel, &t)
		panel.Children(func() {
			iconTile60(&t, "bolt", 24, 18, 36, t.orange)
			heading60("灵动岛等待连接", 70, 17, 17, t.text, dw-126)
			label60("未检测到主程序在线，可一键恢复或导出诊断", 70, 40, 12, t.secondary, 400, dw-126)
			shellIconButton60(&t, "offline-close", "关闭离线恢复面板", "close", dw-48, 18, 32, func() {
				open = false
				a.showOfflineRecovery = false
			})
			rule60(&t, 0, 68, dw)

			btnTop := float32(84)
			if errMsg := strings.TrimSpace(a.ConnErr); errMsg != "" {
				ui.Box().Style(
					s.Position(s.Absolute), s.Left(24), s.Top(82), s.Width(dw-48), s.Height(36),
					s.Radius(10), s.Background(AlphaCol(t.orange, 0.12)), s.BorderWidth(1), s.BorderColor(AlphaCol(t.orange, 0.30)),
				).IgnoreInput(true).Children(func() {
					label60("最近连接状态："+errMsg, 12, 9, 12, t.orange, 500, dw-72).Style(s.Overflow(s.Clip)).IgnoreInput(true)
				})
				btnTop = 130
			}

			actionW := dw - 48
			Button60(&t, "offline-launch-core", 24, btnTop, actionW, 42, "启动灵动岛主程序", "play_arrow", ButtonKindPrimary, true, func() {
				open = false
				a.launchIslandCoreAction()
			})
			Button60(&t, "offline-reconnect", 24, btnTop+52, actionW, 42, "立即重连", "refresh", ButtonKindSecondary, true, func() {
				open = false
				a.reconnectIslandAction()
			})
			Button60(&t, "offline-export-diag", 24, btnTop+104, actionW, 42, "导出诊断包", "download", ButtonKindSecondary, true, func() {
				open = false
				a.exportDiagnosticsAction()
			})
		})
	})
}
