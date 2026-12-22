package ui

import (
	"fmt"
	"time"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

const filterBackupJSON = "DotIsle 配置备份 (*.json)\x00*.json\x00所有文件\x00*.*\x00\x00"

type backupPanelState struct {
	busy             bool
	confirmResetOpen bool
	statusText       string
	statusDetail     string
	statusError      bool
	lastRollbackPath string
}

// backupSettingsSection 在「系统设置 → 常规与窗口」末尾渲染 COUI 17 风格的配置备份、恢复与出厂重置卡片。
func (a *App) backupSettingsSection(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	canAct := (a.Connected || a.onCommand != nil) && !a.backup.busy

	cursor := couiCategory60(c, &t, "配置备份与恢复", x, y+8, w)

	cardH := float32(236)
	if a.backup.statusText != "" {
		cardH += 56
	}
	card60(c, &t, x, cursor, w, cardH, themes.RadiusCard60)

	// 1. 导出配置备份
	rowY := cursor + 14
	label60(c, "导出配置备份", x+20, rowY+2, 14, t.text, 600, w-170).Clip()
	label60(c, "自动脱敏移除全部密钥与私有凭据，附带 SHA-256 完整性校验和", x+20, rowY+24, 12, t.secondary, 400, w-170).Clip()
	c.Key("backup-export-btn")
	Button60(c, &t, "执行导出备份", x+w-132, rowY+8, 112, 34, "导出备份", "", 0, canAct, func() {
		a.chooseExportBackupPath()
	}).Label("执行导出备份").Radius(17)

	rowY += 64
	rule60(c, &t, x+20, rowY, w-40)
	rowY += 12

	// 2. 导入配置备份
	label60(c, "导入配置备份", x+20, rowY+2, 14, t.text, 600, w-170).Clip()
	label60(c, "严格校验版本与 SHA-256 后自动留存回滚点并实时热重载，校验失败原配置零损伤", x+20, rowY+24, 12, t.secondary, 400, w-170).Clip()
	c.Key("backup-import-btn")
	Button60(c, &t, "执行导入恢复", x+w-132, rowY+8, 112, 34, "导入恢复", "", 1, canAct, func() {
		a.chooseImportBackupPath()
	}).Label("执行导入恢复").Radius(17)

	rowY += 64
	rule60(c, &t, x+20, rowY, w-40)
	rowY += 12

	// 3. 恢复出厂设置
	label60(c, "恢复出厂设置", x+20, rowY+2, 14, t.text, 600, w-170).Clip()
	label60(c, "重置全部配置为默认值，需二次确认且重置前自动留存安全回滚点", x+20, rowY+24, 12, t.secondary, 400, w-170).Clip()
	c.Key("backup-reset-btn")
	Button60(c, &t, "执行恢复出厂", x+w-132, rowY+8, 112, 34, "恢复出厂", "", 1, canAct, func() {
		a.backup.confirmResetOpen = true
		a.Refresh()
	}).Label("执行恢复出厂").Radius(17)

	if a.backup.statusText != "" {
		rowY += 64
		rule60(c, &t, x+20, rowY, w-40)
		rowY += 10
		col := t.blue
		if a.backup.statusError {
			col = t.red
		}
		label60(c, a.backup.statusText, x+20, rowY, 12.5, col, 600, w-40).Clip()
		if a.backup.statusDetail != "" {
			label60(c, a.backup.statusDetail, x+20, rowY+20, 11.5, t.secondary, 400, w-40).Clip()
		}
	}

	return cursor + cardH + 16
}

// factoryResetDialog 渲染恢复出厂设置的二次确认弹窗（正文采用多行自动换行，不截断关键提示）。
func (a *App) factoryResetDialog(c *ui.Context, width, height float32) {
	p := &a.Palette
	s := &p.Scheme
	t := theme60(p)
	dw, dh := min(width-48, float32(480)), min(height-48, float32(256))
	open := true
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, .38))
		panel.Width(dw).Height(dh).Label("恢复出厂设置确认")
		setupDialogStyle(&panel, p)
		panel.Children(func() {
			heading60(c, "确认恢复出厂设置？", 24, 22, 17, t.text, dw-48)
			bodyBox := ui.Box(c).Absolute().Left(24).Top(56).Width(dw - 48).Height(112)
			bodyBox.Children(func() {
				ui.Text(c, "此操作会将灵动岛外观、通知规则、多显示器、插件卡片与扩展开关全部恢复为出厂默认值。确认前不会修改任何现有配置；确认后系统会自动在数据目录 backups/ 中留存一份安全回滚点，方便随时恢复。").
					Font(UIFont).FontSize(13).FixedLineHeight(20).TextColor(Col(s.OnSurfaceVariant))
			})

			c.Key("backup-reset-cancel")
			Button60(c, &t, "取消恢复出厂", dw-220, dh-56, 92, 36, "取消", "", 1, !a.backup.busy, func() {
				a.backup.confirmResetOpen = false
				a.Refresh()
			}).Label("取消恢复出厂").Radius(18)

			c.Key("backup-reset-confirm")
			Button60(c, &t, "确认恢复出厂", dw-118, dh-56, 94, 36, "确认重置", "", 0, !a.backup.busy, func() {
				a.confirmFactoryReset()
			}).Label("确认恢复出厂").Radius(18)
		})
	})
	if !open && !a.backup.busy {
		a.backup.confirmResetOpen = false
		a.Refresh()
	}
}

func (a *App) chooseExportBackupPath() {
	if a.backup.busy {
		return
	}
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	defaultName := fmt.Sprintf("dotisle-backup-%s.json", time.Now().Format("20060102-150405"))
	path := saveBackupFileDialog(owner, "导出 DotIsle 配置备份", filterBackupJSON, defaultName, "")
	if path == "" {
		return
	}
	a.exportBackupToPath(path)
}

func (a *App) chooseImportBackupPath() {
	if a.backup.busy {
		return
	}
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	path := openFileDialog(owner, "选择 DotIsle 配置备份文件", filterBackupJSON, "")
	if path == "" {
		return
	}
	a.importBackupFromPath(path)
}

// runBackupIPC 统一通过 C++ Named Pipe 单一真源异步执行备份/恢复/重置，杜绝 Go 侧裸写 settings.json 竞态。
func (a *App) runBackupIPC(cmd string, payload map[string]any, onDone func(reply map[string]any, err error)) {
	if a.onCommand != nil {
		a.onCommand(cmd, payload)
		return
	}
	if !a.Connected || (a.Win == nil && a.onAsyncRequest == nil) {
		a.backup.statusError = true
		a.backup.statusText = "当前未连接到点屿核心进程，无法执行备份操作"
		a.backup.statusDetail = ""
		a.pushToast(a.backup.statusText)
		a.Refresh()
		return
	}
	a.backup.busy = true
	a.Refresh()
	a.startAsync(func() {
		reply, err := a.requestIslandAsync(cmd, payload)
		a.applyAsync(func() {
			a.backup.busy = false
			onDone(reply, err)
			a.Refresh()
		})
	}, func(any) {
		a.backup.busy = false
		a.backup.statusError = true
		a.backup.statusText = "备份操作发生内部异常，请重试"
		a.backup.statusDetail = ""
		a.pushToast(a.backup.statusText)
	})
}

func (a *App) exportBackupToPath(destPath string) {
	a.runBackupIPC("exportConfigBackup", map[string]any{"path": destPath}, func(reply map[string]any, err error) {
		if err != nil || reply["success"] != true {
			msg := stateString(reply, "导出配置备份失败", "message")
			if err != nil {
				msg = "导出失败：" + err.Error()
			}
			a.backup.statusError = true
			a.backup.statusText = msg
			a.backup.statusDetail = destPath
			a.pushToast(msg)
			return
		}
		stripped := 0
		if f, ok := reply["strippedCount"].(float64); ok {
			stripped = int(f)
		}
		checksum := stateString(reply, "", "checksum")
		if len(checksum) > 12 {
			checksum = checksum[:12] + "…"
		}
		a.backup.statusError = false
		a.backup.statusText = fmt.Sprintf("配置备份导出成功（已自动脱敏 %d 项敏感信息）", stripped)
		a.backup.statusDetail = fmt.Sprintf("SHA-256: %s · %s", checksum, destPath)
		a.pushToast("配置备份已导出")
	})
}

func (a *App) importBackupFromPath(srcPath string) {
	a.runBackupIPC("importConfigBackup", map[string]any{"path": srcPath}, func(reply map[string]any, err error) {
		if err != nil || reply["success"] != true {
			msg := stateString(reply, "导入配置备份失败，原配置完整保留", "message")
			if err != nil {
				msg = "导入失败：" + err.Error()
			}
			a.backup.statusError = true
			a.backup.statusText = msg
			a.backup.statusDetail = srcPath
			a.pushToast(msg)
			return
		}
		rb := stateString(reply, "", "rollbackPath")
		a.backup.lastRollbackPath = rb
		a.backup.statusError = false
		a.backup.statusText = "配置备份已导入并实时热重载"
		if rb != "" {
			a.backup.statusDetail = "已留存安全回滚点：" + rb
		} else {
			a.backup.statusDetail = srcPath
		}
		a.pushToast("配置已恢复并生效")
	})
}

func (a *App) confirmFactoryReset() {
	a.backup.confirmResetOpen = false
	a.runBackupIPC("factoryResetConfig", map[string]any{"confirmed": true}, func(reply map[string]any, err error) {
		if err != nil || reply["success"] != true {
			msg := stateString(reply, "恢复出厂设置失败，原配置完整保留", "message")
			if err != nil {
				msg = "恢复出厂失败：" + err.Error()
			}
			a.backup.statusError = true
			a.backup.statusText = msg
			a.backup.statusDetail = ""
			a.pushToast(msg)
			return
		}
		rb := stateString(reply, "", "rollbackPath")
		a.backup.lastRollbackPath = rb
		a.backup.statusError = false
		a.backup.statusText = "已恢复出厂默认配置并实时热重载"
		if rb != "" {
			a.backup.statusDetail = "原配置已备份至回滚点：" + rb
		} else {
			a.backup.statusDetail = ""
		}
		a.pushToast("已恢复出厂默认设置")
	})
}
