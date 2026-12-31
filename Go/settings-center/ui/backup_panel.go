package ui

import (
	"fmt"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/diagnostics"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const filterBackupJSON = "DotIsle 配置备份 (*.json)\x00*.json\x00所有文件\x00*.*\x00\x00"

type backupPanelState struct {
	busy                 bool
	confirmResetOpen     bool
	includeClipboard     bool
	confirmImportOpen    bool
	pendingImportPath    string
	pendingImportPreview prefs.BackupPreview
	statusText           string
	statusDetail         string
	statusError          bool
	lastRollbackPath     string
	reenterCredentials   []prefs.CredentialHint
	recoveryChecked      bool
	saveDialogFn         func(owner uintptr, title, filter, defaultName, initialDir string) string
	openDialogFn         func(owner uintptr, title, filter, initialDir string) string
}

func (a *App) applyBackupRecoveryResult(rec prefs.MigrationRecoveryResult, err error) {
	if err != nil {
		a.backup.statusError = true
		if rec.MessageZh != "" {
			a.backup.statusText = rec.MessageZh
		} else {
			a.backup.statusText = "检测到未完成迁移事务但恢复失败：" + err.Error()
		}
		a.backup.statusDetail = "已保留原有备份与事务现场，请检查数据目录后重试"
		return
	}
	if rec.HadPendingTransaction && rec.Recovered {
		a.backup.statusError = false
		a.backup.statusText = rec.MessageZh
		if len(rec.RestoredFiles) > 0 {
			a.backup.statusDetail = "已恢复原有文件：" + strings.Join(rec.RestoredFiles, "、")
		} else {
			a.backup.statusDetail = "已清理未完成的临时迁移事务文件"
		}
	}
}

// checkPendingBackupRecovery 在控制中心备份面板首次初始化时展示启动恢复结果（透传自 main.go 的 prefs.LoadWithRecovery）
// 或在尚未检查时主动检测未完成的迁移事务。
func (a *App) checkPendingBackupRecovery() {
	if a.backup.recoveryChecked {
		return
	}
	a.backup.recoveryChecked = true
	if a.StartupRecovery.HadPendingTransaction || a.StartupRecoveryErr != nil {
		a.applyBackupRecoveryResult(a.StartupRecovery, a.StartupRecoveryErr)
		return
	}
	if strings.TrimSpace(a.Data) == "" {
		return
	}
	rec, err := prefs.RecoverPendingBackupTransaction(a.Data)
	a.applyBackupRecoveryResult(rec, err)
}

// backupSettingsSection 在「系统设置 → 常规与窗口」末尾渲染配置备份、一键迁机恢复与出厂重置卡片。
func (a *App) backupSettingsSection(p *Palette, x, y, w float32) float32 {
	a.checkPendingBackupRecovery()
	t := theme60(p)
	canAct := (a.Connected || a.onCommand != nil) && !a.backup.busy

	cursor := couiCategory60(&t, "配置备份与恢复", x, y+8, w)

	cardH := float32(304)
	if a.backup.confirmImportOpen {
		cardH += 108
	}
	if a.backup.statusText != "" {
		cardH += 56
	}
	if len(a.backup.reenterCredentials) > 0 {
		cardH += 44 + float32(len(a.backup.reenterCredentials))*42
	}
	card60(&t, x, cursor, w, cardH, themes.RadiusCard60)

	// 0. 导出开关：包含剪贴板历史及图片
	rowY := cursor + 14
	label60("包含剪贴板历史及图片", x+20, rowY+2, 14, t.text, 600, w-120).Style(style.Overflow(style.Clip))
	label60("开启后导出包将安全打包剪贴板文本与关联图片（自动校验格式、体积并拦截路径穿越）", x+20, rowY+24, 12, t.secondary, 400, w-120).Style(style.Overflow(style.Clip))
	Switch(p, "切换包含剪贴板历史及图片", x+w-64, rowY+12, a.backup.includeClipboard, func() {
		a.backup.includeClipboard = !a.backup.includeClipboard
		a.Refresh()
	})

	rowY += 64
	rule60(&t, x+20, rowY, w-40)
	rowY += 12

	// 1. 导出配置备份
	label60("导出配置备份", x+20, rowY+2, 14, t.text, 600, w-170).Style(style.Overflow(style.Clip))
	label60("自动脱敏移除邮箱授权码、API Key、Cookie、DPAPI 密文与日志路径，附带 SHA-256 校验和", x+20, rowY+24, 12, t.secondary, 400, w-170).Style(style.Overflow(style.Clip))
	// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
	Button60(&t, "执行导出备份", x+w-132, rowY+8, 112, 34, "导出备份", "", 0, canAct, func() {
		a.chooseExportBackupPath()
	}).Label("执行导出备份").Style(style.Radius(17))

	rowY += 64
	rule60(&t, x+20, rowY, w-40)
	rowY += 12

	// 2. 导入配置备份
	label60("导入配置备份", x+20, rowY+2, 14, t.text, 600, w-170).Style(style.Overflow(style.Clip))
	label60("校验版本与 SHA-256 后弹出覆盖确认，采用两阶段事务写入并在崩溃时自动回滚恢复", x+20, rowY+24, 12, t.secondary, 400, w-170).Style(style.Overflow(style.Clip))
	Button60(&t, "执行导入恢复", x+w-132, rowY+8, 112, 34, "导入恢复", "", 1, canAct, func() {
		a.chooseImportBackupPath()
	}).Label("执行导入恢复").Style(style.Radius(17))

	rowY += 64
	rule60(&t, x+20, rowY, w-40)
	rowY += 12

	// 3. 恢复出厂设置
	label60("恢复出厂设置", x+20, rowY+2, 14, t.text, 600, w-170).Style(style.Overflow(style.Clip))
	label60("重置全部配置为默认值，需二次确认且重置前自动留存安全回滚点", x+20, rowY+24, 12, t.secondary, 400, w-170).Style(style.Overflow(style.Clip))
	Button60(&t, "执行恢复出厂", x+w-132, rowY+8, 112, 34, "恢复出厂", "", 1, canAct, func() {
		a.backup.confirmResetOpen = true
		a.Refresh()
	}).Label("执行恢复出厂").Style(style.Radius(17))

	// 4. 导入覆盖二次确认区块
	if a.backup.confirmImportOpen {
		rowY += 64
		rule60(&t, x+20, rowY, w-40)
		rowY += 12
		pv := a.backup.pendingImportPreview
		clipDesc := "不含剪贴板历史"
		if pv.IncludesClipboard {
			clipDesc = fmt.Sprintf("含 %d 条剪贴板历史与 %d 张图片", pv.ClipboardEntryCount, pv.ClipboardImageCount)
		}
		label60("确认覆盖导入该配置备份？", x+20, rowY, 13.5, t.text, 600, w-250).Style(style.Overflow(style.Clip))
		summary := fmt.Sprintf("来源版本 v%s · 导出时间 %s · %s（导入前将自动留存回滚点）", pv.AppVersion, pv.ExportedAt, clipDesc)
		label60(summary, x+20, rowY+22, 12, t.secondary, 400, w-40).Style(style.Overflow(style.Clip))
		label60(a.backup.pendingImportPath, x+20, rowY+42, 11.5, t.secondary, 400, w-250).Style(style.Overflow(style.Clip))

		Button60(&t, "取消覆盖导入", x+w-230, rowY+48, 96, 32, "取消", "", 1, !a.backup.busy, func() {
			a.backup.confirmImportOpen = false
			a.backup.pendingImportPath = ""
			a.Refresh()
		}).Label("取消覆盖导入").Style(style.Radius(16))

		Button60(&t, "确认覆盖导入", x+w-124, rowY+48, 104, 32, "确认导入", "", 0, canAct, func() {
			target := a.backup.pendingImportPath
			a.backup.confirmImportOpen = false
			a.importBackupFromPath(target)
		}).Label("确认覆盖导入").Style(style.Radius(16))
		rowY += 44
	}

	// 5. 状态反馈区块
	if a.backup.statusText != "" {
		rowY += 64
		rule60(&t, x+20, rowY, w-40)
		rowY += 10
		col := t.blue
		if a.backup.statusError {
			col = t.red
		}
		label60(a.backup.statusText, x+20, rowY, 12.5, col, 600, w-40).Style(style.Overflow(style.Clip))
		if a.backup.statusDetail != "" {
			label60(a.backup.statusDetail, x+20, rowY+20, 11.5, t.secondary, 400, w-40).Style(style.Overflow(style.Clip))
		}
	}

	// 6. 迁移后需在新电脑重新填写的凭据清单
	if len(a.backup.reenterCredentials) > 0 {
		rowY += 56
		rule60(&t, x+20, rowY, w-40)
		rowY += 12
		label60("需在新电脑重新填写的凭据清单", x+20, rowY, 13, t.text, 600, w-40).Style(style.Overflow(style.Clip))
		rowY += 24
		for _, hint := range a.backup.reenterCredentials {
			titleLine := fmt.Sprintf("• %s（位置：%s）", hint.TitleZh, hint.LocationZh)
			label60(titleLine, x+24, rowY, 12, t.blue, 600, w-48).Style(style.Overflow(style.Clip))
			label60(hint.ReasonZh, x+32, rowY+18, 11.5, t.secondary, 400, w-56).Style(style.Overflow(style.Clip))
			rowY += 42
		}
	}

	return cursor + cardH + 16
}

// factoryResetDialog 渲染恢复出厂设置的二次确认弹窗（正文采用多行自动换行，不截断关键提示）。
func (a *App) factoryResetDialog(width, height float32) {
	p := &a.Palette
	s := &p.Scheme
	t := theme60(p)
	dw, dh := min(width-48, float32(480)), min(height-48, float32(256))
	open := true
	dismiss := func() {
		if !a.backup.busy {
			a.backup.confirmResetOpen = false
			a.requestRebuild()
		}
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .38)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(dw)).Style(style.Height(dh)).Label("恢复出厂设置确认")
		setupDialogStyle(&panel, p)
		panel.Children(func() {
			heading60("确认恢复出厂设置？", 24, 22, 17, t.text, dw-48)
			bodyBox := ui.Box().Style(style.Position(style.Absolute), style.Left(24), style.Top(56), style.Width(dw-48), style.Height(112))
			bodyBox.Children(func() {
				// TODO(mygo 1.0): .TextColor(Col(s.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Text("此操作会将灵动岛外观、通知规则、多显示器、插件卡片与扩展开关全部恢复为出厂默认值。确认前不会修改任何现有配置；确认后系统会自动在数据目录 backups/ 中留存一份安全回滚点，方便随时恢复。").
					Style(style.Font(UIFont), style.FontSize(13), style.FixedLineHeight(20), style.TextColor(Col(s.OnSurfaceVariant)))
			})

			// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
			Button60(&t, "取消恢复出厂", dw-220, dh-56, 92, 36, "取消", "", 1, !a.backup.busy, func() {
				a.backup.confirmResetOpen = false
				a.Refresh()
			}).Label("取消恢复出厂").Style(style.Radius(18))

			Button60(&t, "确认恢复出厂", dw-118, dh-56, 94, 36, "确认重置", "", 0, !a.backup.busy, func() {
				a.confirmFactoryReset()
			}).Label("确认恢复出厂").Style(style.Radius(18))
		})
	})
	if !open && !a.backup.busy {
		a.backup.confirmResetOpen = false
		a.Refresh()
	}
}

func (a *App) pickExportBackupPath(owner uintptr, defaultName string) string {
	if a.backup.saveDialogFn != nil {
		return a.backup.saveDialogFn(owner, "导出 DotIsle 配置备份", filterBackupJSON, defaultName, "")
	}
	return saveBackupFileDialog(owner, "导出 DotIsle 配置备份", filterBackupJSON, defaultName, "")
}

func (a *App) pickImportBackupPath(owner uintptr) string {
	if a.backup.openDialogFn != nil {
		return a.backup.openDialogFn(owner, "选择 DotIsle 配置备份文件", filterBackupJSON, "")
	}
	return openFileDialog(owner, "选择 DotIsle 配置备份文件", filterBackupJSON, "")
}

func (a *App) chooseExportBackupPath() {
	if a.backup.busy {
		return
	}
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	defaultName := prefs.DefaultBackupFilename(time.Now())
	a.backup.busy = true
	a.Refresh()
	a.startAsync(func() {
		path := a.pickExportBackupPath(owner, defaultName)
		a.applyAsync(func() {
			a.backup.busy = false
			if path == "" {
				return
			}
			a.exportBackupToPath(path)
		})
	}, func(any) {
		a.backup.busy = false
		a.backup.statusError = true
		a.backup.statusText = "打开导出文件对话框时发生内部异常，请重试"
		a.backup.statusDetail = ""
		a.pushToast(a.backup.statusText)
	})
}

func (a *App) chooseImportBackupPath() {
	if a.backup.busy {
		return
	}
	var owner uintptr
	if a.Win != nil {
		owner = a.Win.NativeHandle()
	}
	a.backup.busy = true
	a.Refresh()
	a.startAsync(func() {
		path := a.pickImportBackupPath(owner)
		a.applyAsync(func() {
			a.backup.busy = false
			if path == "" {
				return
			}
			a.prepareImportBackupFromPath(path)
		})
	}, func(any) {
		a.backup.busy = false
		a.backup.statusError = true
		a.backup.statusText = "打开导入文件对话框时发生内部异常，请重试"
		a.backup.statusDetail = ""
		a.pushToast(a.backup.statusText)
	})
}

func (a *App) applyImportInspectionResult(srcPath string, preview prefs.BackupPreview, err error) {
	if err != nil {
		a.backup.confirmImportOpen = false
		a.backup.pendingImportPath = ""
		a.backup.statusError = true
		a.backup.statusText = "备份文件校验失败，原配置完整保留：" + err.Error()
		a.backup.statusDetail = srcPath
		a.pushToast("备份文件校验失败")
		a.Refresh()
		return
	}
	a.backup.pendingImportPath = srcPath
	a.backup.pendingImportPreview = preview
	a.backup.confirmImportOpen = true
	a.backup.statusError = false
	a.Refresh()
}

// prepareImportBackupFromPath 在真正覆盖写入前校验备份文件合法性并打开覆盖确认提示。
// 当运行在真实 UI 窗口中时异步执行文件读取与校验，避免大文件阻塞主线程。
func (a *App) prepareImportBackupFromPath(srcPath string) {
	if a.Win != nil {
		a.backup.busy = true
		a.backup.statusError = false
		a.backup.statusText = "正在校验备份文件完整性与 SHA-256…"
		a.backup.statusDetail = srcPath
		a.Refresh()
		a.startAsync(func() {
			preview, err := prefs.InspectBackupFile(srcPath)
			a.applyAsync(func() {
				a.backup.busy = false
				a.applyImportInspectionResult(srcPath, preview, err)
			})
		}, func(any) {
			a.backup.busy = false
			a.backup.statusError = true
			a.backup.statusText = "校验备份文件时发生内部异常，请重试"
			a.backup.statusDetail = ""
			a.pushToast(a.backup.statusText)
		})
		return
	}
	preview, err := prefs.InspectBackupFile(srcPath)
	a.applyImportInspectionResult(srcPath, preview, err)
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

func parseCredentialHintsFromReply(reply map[string]any) []prefs.CredentialHint {
	rawList, ok := reply["reenterCredentials"].([]any)
	if !ok || len(rawList) == 0 {
		return nil
	}
	out := make([]prefs.CredentialHint, 0, len(rawList))
	for _, item := range rawList {
		m, ok := item.(map[string]any)
		if !ok {
			continue
		}
		id, _ := m["id"].(string)
		title, _ := m["titleZh"].(string)
		loc, _ := m["locationZh"].(string)
		reason, _ := m["reasonZh"].(string)
		if id != "" && title != "" {
			out = append(out, prefs.CredentialHint{
				ID:         id,
				TitleZh:    title,
				LocationZh: loc,
				ReasonZh:   reason,
			})
		}
	}
	return out
}

func (a *App) exportBackupToPath(destPath string) {
	payload := map[string]any{
		"path":                   destPath,
		"includeClipboard":       a.backup.includeClipboard,
		"includeClipboardImages": a.backup.includeClipboard,
	}
	a.runBackupIPC("exportConfigBackup", payload, func(reply map[string]any, err error) {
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
		clipEntries := 0
		if f, ok := reply["clipboardEntryCount"].(float64); ok {
			clipEntries = int(f)
		}
		clipImages := 0
		if f, ok := reply["clipboardImageCount"].(float64); ok {
			clipImages = int(f)
		}
		checksum := stateString(reply, "", "checksum")
		if len(checksum) > 12 {
			checksum = checksum[:12] + "…"
		}
		a.backup.statusError = false
		if a.backup.includeClipboard {
			a.backup.statusText = fmt.Sprintf("配置备份导出成功（已脱敏 %d 项，含 %d 条剪贴板与 %d 张图片）", stripped, clipEntries, clipImages)
		} else {
			a.backup.statusText = fmt.Sprintf("配置备份导出成功（已自动脱敏 %d 项敏感信息）", stripped)
		}
		a.backup.statusDetail = fmt.Sprintf("SHA-256: %s · %s", checksum, destPath)
		a.pushToast("配置备份已导出")
	})
}

func (a *App) importBackupFromPath(srcPath string) {
	previewHints := a.backup.pendingImportPreview.ReenterCredentials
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
		hints := parseCredentialHintsFromReply(reply)
		if len(hints) == 0 && len(previewHints) > 0 {
			hints = previewHints
		}
		a.backup.reenterCredentials = hints
		if strings.TrimSpace(a.Data) != "" {
			if reloadErr := a.reloadProtectedPrefs(); reloadErr != nil {
				a.backup.statusError = true
				a.backup.statusText = "配置备份已导入，但双存储热重载失败：" + reloadErr.Error()
				a.backup.statusDetail = srcPath
				a.pushToast("配置热重载失败")
				return
			}
			settingsPath := filepath.Join(a.Data, "settings.json")
			if writeErr := prefs.CheckWritable(settingsPath); writeErr != nil {
				a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_STILL_READONLY", writeErr.Error(), "backupImport")
				a.SyncPrefsDiagnostics()
				a.backup.statusError = true
				a.backup.statusText = "配置备份已导入，但主设置文件仍处于只读保护态：" + writeErr.Error()
				a.backup.statusDetail = settingsPath
				a.pushToast("主设置仍处于只读保护，未能解锁")
				return
			}
			a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
		}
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
	a.Refresh()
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
		a.backup.reenterCredentials = nil
		if strings.TrimSpace(a.Data) != "" {
			if reloadErr := a.reloadProtectedPrefs(); reloadErr != nil {
				if owErr := a.confirmOverwriteCorruptPrefs(); owErr != nil {
					a.backup.statusError = true
					a.backup.statusText = "已恢复出厂配置，但双存储热重载失败：" + reloadErr.Error()
					a.backup.statusDetail = owErr.Error()
					a.pushToast("配置热重载失败")
					return
				}
				if reloadErr2 := a.reloadProtectedPrefs(); reloadErr2 != nil {
					a.backup.statusError = true
					a.backup.statusText = "已恢复出厂配置，但双存储校验仍未通过：" + reloadErr2.Error()
					a.backup.statusDetail = ""
					a.pushToast("配置热重载失败")
					return
				}
			}
			settingsPath := filepath.Join(a.Data, "settings.json")
			if writeErr := prefs.CheckWritable(settingsPath); writeErr != nil {
				a.RecordRuntimeError(diagnostics.CategoryPrefs, "SETTINGS_STILL_READONLY", writeErr.Error(), "factoryReset")
				a.SyncPrefsDiagnostics()
				a.backup.statusError = true
				a.backup.statusText = "已恢复出厂配置，但主设置文件仍处于只读保护态：" + writeErr.Error()
				a.backup.statusDetail = settingsPath
				a.pushToast("主设置仍处于只读保护，未能解锁")
				return
			}
			a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
		}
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
