package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"strings"
	"time"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"dotisle/settings/ui/core"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

var filterBackupJSON = tr(i18n.KeyUiBackupPanelC7d8bb63)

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
			a.backup.statusText = tr(i18n.KeyUiBackupPanelE0c1ddec) + err.Error()
		}
		a.backup.statusDetail = tr(i18n.KeyUiBackupPanel082021f1)
		return
	}
	if rec.HadPendingTransaction && rec.Recovered {
		a.backup.statusError = false
		a.backup.statusText = rec.MessageZh
		if len(rec.RestoredFiles) > 0 {
			a.backup.statusDetail = tr(i18n.KeyUiBackupPanel5c3b99a1) + strings.Join(rec.RestoredFiles, "、")
		} else {
			a.backup.statusDetail = tr(i18n.KeyUiBackupPanel3a86c514)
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

	cursor := couiCategory60(&t, tr(i18n.KeyUiBackupPanel2052e443), x, y+8, w)

	// 先按当前宽度动态估算多行折行后的高度，杜绝长路径、说明与诊断文案被硬截断或与下方控件重叠。
	descW0 := max(float32(160), w-120)
	descWAct := max(float32(160), w-170)
	fullW := max(float32(160), w-40)
	sub0 := tr(i18n.KeyUiBackupPanelD672faf2)
	sub1 := tr(i18n.KeyUiBackupPanel5518a008)
	sub2 := tr(i18n.KeyUiBackupPanel22fc3e76)
	sub3 := tr(i18n.KeyUiBackupPanel903f2064)
	row0H := max(float32(64), 26+core.WrappedTextHeight(sub0, descW0, 12, LineHeight(12))+12)
	row1H := max(float32(64), 26+core.WrappedTextHeight(sub1, descWAct, 12, LineHeight(12))+12)
	row2H := max(float32(64), 26+core.WrappedTextHeight(sub2, descWAct, 12, LineHeight(12))+12)
	row3H := max(float32(64), 26+core.WrappedTextHeight(sub3, descWAct, 12, LineHeight(12))+12)

	cardH := float32(14) + row0H + 12 + row1H + 12 + row2H + 12 + row3H + 8

	var importSummary string
	importBlockH := float32(0)
	if a.backup.confirmImportOpen {
		pv := a.backup.pendingImportPreview
		clipDesc := tr(i18n.KeyUiBackupPanelA3e898e5)
		if pv.IncludesClipboard {
			clipDesc = fmt.Sprintf(tr(i18n.KeyUiBackupPanel1bb279c6), pv.ClipboardEntryCount, pv.ClipboardImageCount)
		}
		importSummary = fmt.Sprintf(tr(i18n.KeyUiBackupPanelF00112cf), pv.AppVersion, pv.ExportedAt, clipDesc)
		sumH := core.WrappedTextHeight(importSummary, fullW, 12, LineHeight(12))
		pathH := core.WrappedTextHeight(a.backup.pendingImportPath, fullW, 12, LineHeight(12))
		importBlockH = 12 + 24 + sumH + 4 + pathH + 44
		cardH += importBlockH
	}

	statusBlockH := float32(0)
	if a.backup.statusText != "" {
		stH := core.WrappedTextHeight(a.backup.statusText, fullW, 12.5, LineHeight(12.5))
		detH := float32(0)
		if a.backup.statusDetail != "" {
			detH = 4 + core.WrappedTextHeight(a.backup.statusDetail, fullW, 12, LineHeight(12))
		}
		statusBlockH = 12 + stH + detH + 12
		cardH += statusBlockH
	}

	credBlockH := float32(0)
	if len(a.backup.reenterCredentials) > 0 {
		credBlockH = 12 + 24
		for _, hint := range a.backup.reenterCredentials {
			titleLine := fmt.Sprintf(tr(i18n.KeyUiBackupPanelD6b2b906), hint.TitleZh, hint.LocationZh)
			credBlockH += core.WrappedTextHeight(titleLine, max(float32(140), w-48), 12, LineHeight(12)) + 2 +
				core.WrappedTextHeight(hint.ReasonZh, max(float32(140), w-56), 12, LineHeight(12)) + 8
		}
		cardH += credBlockH
	}

	card60(&t, x, cursor, w, cardH, themes.RadiusCard60)

	// 0. 导出开关：包含剪贴板历史及图片
	rowY := cursor + 14
	label60(tr(i18n.KeyUiBackupPanel955eac4b), x+20, rowY+2, 14, t.text, 600, descW0)
	wrappedLabel60(sub0, x+20, rowY+24, 12, t.secondary, 400, descW0)
	Switch(p, tr(i18n.KeyUiBackupPanelAe842d16), x+w-64, rowY+12, a.backup.includeClipboard, func() {
		a.backup.includeClipboard = !a.backup.includeClipboard
		a.Refresh()
	})

	rowY += row0H
	rule60(&t, x+20, rowY, w-40)
	rowY += 12

	// 1. 导出配置备份
	label60(tr(i18n.KeyUiBackupPanelD75f0676), x+20, rowY+2, 14, t.text, 600, descWAct)
	wrappedLabel60(sub1, x+20, rowY+24, 12, t.secondary, 400, descWAct)
	Button60(&t, tr(i18n.KeyUiBackupPanelD73cebc7), x+w-132, rowY+8, 112, 34, tr(i18n.KeyUiBackupPanelD11b6684), "", 0, canAct, func() {
		a.chooseExportBackupPath()
	}).Label(tr(i18n.KeyUiBackupPanelD73cebc7)).Style(style.Radius(17))

	rowY += row1H
	rule60(&t, x+20, rowY, w-40)
	rowY += 12

	// 2. 导入配置备份
	label60(tr(i18n.KeyUiBackupPanelF78cb188), x+20, rowY+2, 14, t.text, 600, descWAct)
	wrappedLabel60(sub2, x+20, rowY+24, 12, t.secondary, 400, descWAct)
	Button60(&t, tr(i18n.KeyUiBackupPanelC09bdd8b), x+w-132, rowY+8, 112, 34, tr(i18n.KeyUiBackupPanel1741ce8d), "", 1, canAct, func() {
		a.chooseImportBackupPath()
	}).Label(tr(i18n.KeyUiBackupPanelC09bdd8b)).Style(style.Radius(17))

	rowY += row2H
	rule60(&t, x+20, rowY, w-40)
	rowY += 12

	// 3. 恢复出厂设置
	label60(tr(i18n.KeyUiBackupPanelB9c9edf3), x+20, rowY+2, 14, t.text, 600, descWAct)
	wrappedLabel60(sub3, x+20, rowY+24, 12, t.secondary, 400, descWAct)
	Button60(&t, tr(i18n.KeyUiBackupPanel36884b71), x+w-132, rowY+8, 112, 34, tr(i18n.KeyUiBackupPanelA30cddca), "", 1, canAct, func() {
		a.backup.confirmResetOpen = true
		a.Refresh()
	}).Label(tr(i18n.KeyUiBackupPanel36884b71)).Style(style.Radius(17))
	rowY += row3H

	// 4. 导入覆盖二次确认区块
	if a.backup.confirmImportOpen {
		rule60(&t, x+20, rowY, w-40)
		rowY += 12
		label60(tr(i18n.KeyUiBackupPanel0e4b349b), x+20, rowY, 13.5, t.text, 600, fullW)
		rowY += 24
		rowY += wrappedLabel60(importSummary, x+20, rowY, 12, t.secondary, 400, fullW) + 4
		rowY += wrappedLabel60(a.backup.pendingImportPath, x+20, rowY, 12, t.secondary, 400, fullW) + 8

		Button60(&t, tr(i18n.KeyUiBackupPanelDd03a348), x+w-230, rowY, 96, 32, tr(i18n.KeyUiBackupPanel4d0b4688), "", 1, !a.backup.busy, func() {
			a.backup.confirmImportOpen = false
			a.backup.pendingImportPath = ""
			a.Refresh()
		}).Label(tr(i18n.KeyUiBackupPanelDd03a348)).Style(style.Radius(16))

		Button60(&t, tr(i18n.KeyUiBackupPanel9613d9dd), x+w-124, rowY, 104, 32, tr(i18n.KeyUiBackupPanelDe6433b7), "", 0, canAct, func() {
			target := a.backup.pendingImportPath
			a.backup.confirmImportOpen = false
			a.importBackupFromPath(target)
		}).Label(tr(i18n.KeyUiBackupPanel9613d9dd)).Style(style.Radius(16))
		rowY += 40
	}

	// 5. 状态反馈区块
	if a.backup.statusText != "" {
		rule60(&t, x+20, rowY, w-40)
		rowY += 10
		col := t.blue
		if a.backup.statusError {
			col = t.red
		}
		rowY += wrappedLabel60(a.backup.statusText, x+20, rowY, 12.5, col, 600, fullW) + 4
		if a.backup.statusDetail != "" {
			rowY += wrappedLabel60(a.backup.statusDetail, x+20, rowY, 12, t.secondary, 400, fullW) + 6
		}
		rowY += 4
	}

	// 6. 迁移后需在新电脑重新填写的凭据清单
	if len(a.backup.reenterCredentials) > 0 {
		rule60(&t, x+20, rowY, w-40)
		rowY += 12
		label60(tr(i18n.KeyUiBackupPanelF2ead619), x+20, rowY, 13, t.text, 600, fullW)
		rowY += 24
		for _, hint := range a.backup.reenterCredentials {
			titleLine := fmt.Sprintf(tr(i18n.KeyUiBackupPanelD6b2b906), hint.TitleZh, hint.LocationZh)
			rowY += wrappedLabel60(titleLine, x+24, rowY, 12, t.blue, 600, max(float32(140), w-48)) + 2
			rowY += wrappedLabel60(hint.ReasonZh, x+32, rowY, 12, t.secondary, 400, max(float32(140), w-56)) + 8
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
		panel.Style(style.Width(dw)).Style(style.Height(dh)).Label(tr(i18n.KeyUiBackupPanel9a5b6817))
		setupDialogStyle(&panel, p)
		panel.Children(func() {
			heading60(tr(i18n.KeyUiBackupPanel70ee0767), 24, 22, 17, t.text, dw-48)
			bodyBox := ui.Box().Style(style.Position(style.Absolute), style.Left(24), style.Top(56), style.Width(dw-48), style.Height(112))
			bodyBox.Children(func() {
				// TODO(mygo 1.0): .TextColor(Col(s.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Text(tr(i18n.KeyUiBackupPanelD6a0cc51)).
					Style(style.Font(UIFont), style.FontSize(13), style.FixedLineHeight(20), style.TextColor(Col(s.OnSurfaceVariant)))
			})

			// TODO(mygo 1.0): c.Key is gone: give an element its key with .Key(k), and keyed rows with ui.For
			Button60(&t, tr(i18n.KeyUiBackupPanelE3d32bdc), dw-220, dh-56, 92, 36, tr(i18n.KeyUiBackupPanel4d0b4688), "", 1, !a.backup.busy, func() {
				a.backup.confirmResetOpen = false
				a.Refresh()
			}).Label(tr(i18n.KeyUiBackupPanelE3d32bdc)).Style(style.Radius(18))

			Button60(&t, tr(i18n.KeyUiBackupPanel03f9e4e4), dw-118, dh-56, 94, 36, tr(i18n.KeyUiBackupPanel30a6079c), "", 0, !a.backup.busy, func() {
				a.confirmFactoryReset()
			}).Label(tr(i18n.KeyUiBackupPanel03f9e4e4)).Style(style.Radius(18))
		})
	})
	if !open && !a.backup.busy {
		a.backup.confirmResetOpen = false
		a.Refresh()
	}
}

func (a *App) pickExportBackupPath(owner uintptr, defaultName string) string {
	if a.backup.saveDialogFn != nil {
		return a.backup.saveDialogFn(owner, tr(i18n.KeyUiBackupPanel52b4c5e3), filterBackupJSON, defaultName, "")
	}
	return saveBackupFileDialog(owner, tr(i18n.KeyUiBackupPanel52b4c5e3), filterBackupJSON, defaultName, "")
}

func (a *App) pickImportBackupPath(owner uintptr) string {
	if a.backup.openDialogFn != nil {
		return a.backup.openDialogFn(owner, tr(i18n.KeyUiBackupPanelE5a541a6), filterBackupJSON, "")
	}
	return openFileDialog(owner, tr(i18n.KeyUiBackupPanelE5a541a6), filterBackupJSON, "")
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
		a.backup.statusText = tr(i18n.KeyUiBackupPanel639801ef)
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
		a.backup.statusText = tr(i18n.KeyUiBackupPanelF198cb55)
		a.backup.statusDetail = ""
		a.pushToast(a.backup.statusText)
	})
}

func (a *App) applyImportInspectionResult(srcPath string, preview prefs.BackupPreview, err error) {
	if err != nil {
		a.backup.confirmImportOpen = false
		a.backup.pendingImportPath = ""
		a.backup.statusError = true
		a.backup.statusText = tr(i18n.KeyUiBackupPanel8088c015) + err.Error()
		a.backup.statusDetail = srcPath
		a.pushToast(tr(i18n.KeyUiBackupPanel7400fd7b))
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
		a.backup.statusText = tr(i18n.KeyUiBackupPanelDc30a13d)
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
			a.backup.statusText = tr(i18n.KeyUiBackupPanel745ad6b9)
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
		a.backup.statusText = tr(i18n.KeyUiBackupPanelCb7d3ea6)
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
		a.backup.statusText = tr(i18n.KeyUiBackupPanel549c2253)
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
			msg := stateString(reply, tr(i18n.KeyUiBackupPanel72edc102), "message")
			if err != nil {
				msg = tr(i18n.KeyUiBackupPanel38ab5838) + err.Error()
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
			a.backup.statusText = fmt.Sprintf(tr(i18n.KeyUiBackupPanel59d2cc11), stripped, clipEntries, clipImages)
		} else {
			a.backup.statusText = fmt.Sprintf(tr(i18n.KeyUiBackupPanel0fadfed0), stripped)
		}
		a.backup.statusDetail = fmt.Sprintf("SHA-256: %s · %s", checksum, destPath)
		a.pushToast(tr(i18n.KeyUiBackupPanel918aa88b))
	})
}

func (a *App) importBackupFromPath(srcPath string) {
	previewHints := a.backup.pendingImportPreview.ReenterCredentials
	a.runBackupIPC("importConfigBackup", map[string]any{"path": srcPath}, func(reply map[string]any, err error) {
		if err != nil || reply["success"] != true {
			msg := stateString(reply, tr(i18n.KeyUiBackupPanel90af3117), "message")
			if err != nil {
				msg = tr(i18n.KeyUiBackupPanelAeec838c) + err.Error()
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
				a.backup.statusText = tr(i18n.KeyUiBackupPanel8ffa3555) + reloadErr.Error()
				a.backup.statusDetail = srcPath
				a.pushToast(tr(i18n.KeyUiBackupPanel65ae011e))
				return
			}
			a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
		}
		a.backup.statusError = false
		a.backup.statusText = tr(i18n.KeyUiBackupPanel526871c5)
		if rb != "" {
			a.backup.statusDetail = tr(i18n.KeyUiBackupPanel9a18dba4) + rb
		} else {
			a.backup.statusDetail = srcPath
		}
		a.pushToast(tr(i18n.KeyUiBackupPanel88f98bea))
	})
}

func (a *App) confirmFactoryReset() {
	a.backup.confirmResetOpen = false
	a.Refresh()
	a.runBackupIPC("factoryResetConfig", map[string]any{"confirmed": true}, func(reply map[string]any, err error) {
		if err != nil || reply["success"] != true {
			msg := stateString(reply, tr(i18n.KeyUiBackupPanelC0049cb1), "message")
			if err != nil {
				msg = tr(i18n.KeyUiBackupPanelC8855c27) + err.Error()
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
					a.backup.statusText = tr(i18n.KeyUiBackupPanel9851992c) + reloadErr.Error()
					a.backup.statusDetail = owErr.Error()
					a.pushToast(tr(i18n.KeyUiBackupPanel65ae011e))
					return
				}
			}
			a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
		}
		a.backup.statusError = false
		a.backup.statusText = tr(i18n.KeyUiBackupPanel6a456fdc)
		if rb != "" {
			a.backup.statusDetail = tr(i18n.KeyUiBackupPanelD7e6a426) + rb
		} else {
			a.backup.statusDetail = ""
		}
		a.pushToast(tr(i18n.KeyUiBackupPanelBccc2059))
	})
}
