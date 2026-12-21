// Configuration Backup, Export, Import (with JSON & SHA-256 validation), and
// Factory Reset panel. Atomically updates Data/settings.json and dispatches
// "reloadSettings" over Named Pipe IPC so Cpp/island-core reloads immediately.
package ui

import (
	"fmt"
	"os"
	"path/filepath"
	"time"

	"dotisle/settings/i18n"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

const tabConfigBackup uint8 = 14

func (a *App) exportConfigBackupTo(targetPath string) prefs.BackupOperationResult {
	res := prefs.ExportConfigBackup(a.Data, targetPath, a.settings(), "manual")
	if res.Success {
		a.backupStatusMsg = i18n.T("center.backup.export_ok") + ": " + filepath.Base(res.TargetPath)
		a.pushToast(a.backupStatusMsg)
	} else {
		a.backupStatusMsg = res.Error
		a.pushToast(res.Error)
	}
	a.Refresh()
	return res
}

func (a *App) importConfigBackupFrom(sourcePath string) prefs.BackupOperationResult {
	res := prefs.ImportConfigBackup(a.Data, sourcePath)
	if res.Success {
		importedLang := i18n.LangAuto
		if lang, ok := prefs.ReadLanguageSetting(a.Data); ok {
			importedLang = i18n.NormalizeLanguageSetting(lang)
		}
		a.pendingLang = ""
		a.pendingLangUntil = time.Time{}
		if a.Prefs.Language != importedLang {
			a.Prefs.Language = importedLang
			a.savePrefs()
		}
		i18n.SetLanguage(importedLang)
		a.backupStatusMsg = i18n.T("center.backup.import_ok")
		a.command("reloadSettings", nil)
		a.pushToast(a.backupStatusMsg)
	} else {
		a.backupStatusMsg = res.Error
		a.pushToast(res.Error)
	}
	a.Refresh()
	return res
}

func (a *App) executeFactoryReset() prefs.BackupOperationResult {
	a.confirmFactoryReset = false
	res := prefs.ResetToFactoryDefaults(a.Data)
	if res.Success {
		if a.InvalidPrefs {
			prefsPath, _, _ := prefs.Paths(a.Data)
			if raw, err := os.ReadFile(prefsPath); err == nil {
				backupDir := prefs.BackupDirectoryFor(a.Data)
				if mkErr := os.MkdirAll(backupDir, 0o755); mkErr == nil {
					backupName := fmt.Sprintf("corrupt-preferences-%s.json", time.Now().UTC().Format("20060102-150405"))
					backupPath := filepath.Join(backupDir, backupName)
					if _, statErr := os.Stat(backupPath); statErr == nil {
						backupName = fmt.Sprintf("corrupt-preferences-%s.json", time.Now().UTC().Format("20060102-150405.000000000"))
						backupPath = filepath.Join(backupDir, backupName)
					}
					_ = os.WriteFile(backupPath, raw, 0o600)
				}
			}
			a.InvalidPrefs = false
		}
		a.pendingLang = ""
		a.pendingLangUntil = time.Time{}
		a.Prefs = prefs.Default()
		a.savePrefs()
		i18n.SetLanguage(a.Prefs.Language)
		a.backupStatusMsg = i18n.T("center.backup.reset_ok")
		a.command("reloadSettings", nil)
		a.pushToast(a.backupStatusMsg)
	} else {
		a.backupStatusMsg = res.Error
		a.pushToast(res.Error)
	}
	a.Refresh()
	return res
}

func (a *App) chooseAndExportBackup() {
	var target string
	if a.pickSaveFile != nil {
		target = a.pickSaveFile(i18n.T("center.backup.export_title"), prefs.SuggestBackupFilename())
	} else if a.Win != nil {
		target = saveFileDialog(
			a.Win.NativeHandle(),
			i18n.T("center.backup.export_title"),
			"DotIsle Backup (*.json)\x00*.json\x00All Files (*.*)\x00*.*\x00",
			prefs.BackupDirectoryFor(a.Data),
			prefs.SuggestBackupFilename(),
			"json",
		)
	}
	if target == "" {
		return
	}
	a.exportConfigBackupTo(target)
}

func (a *App) chooseAndImportBackup() {
	var source string
	if a.pickOpenFile != nil {
		source = a.pickOpenFile(i18n.T("center.backup.import_title"))
	} else if a.Win != nil {
		source = openFileDialog(
			a.Win.NativeHandle(),
			i18n.T("center.backup.import_title"),
			"DotIsle Backup (*.json)\x00*.json\x00All Files (*.*)\x00*.*\x00",
			prefs.BackupDirectoryFor(a.Data),
		)
	}
	if source == "" {
		return
	}
	a.importConfigBackupFrom(source)
}

func (a *App) configBackupBody(c *ui.Context, p *Palette, x, y, w float32) float32 {
	t := theme60(p)
	y = leafHeading(c, p, i18n.T("center.backup.title"), x, y, w)

	backups := prefs.ListAutoBackups(a.Data)
	exportY := y
	y = leafAction(c, p, x, y, w,
		i18n.T("center.backup.export_title"),
		i18n.T("center.backup.export_desc"),
		i18n.T("center.backup.export_btn"),
		a.chooseAndExportBackup,
	)
	a.markSettingControl(c, p, "ConfigBackupExport", x, exportY, w, 70)

	importY := y
	y = leafAction(c, p, x, y, w,
		i18n.T("center.backup.import_title"),
		i18n.T("center.backup.import_desc"),
		i18n.T("center.backup.import_btn"),
		a.chooseAndImportBackup,
	)
	a.markSettingControl(c, p, "ConfigBackupImport", x, importY, w, 70)

	// Factory reset card with two-step confirmation guard
	resetY := y
	if !a.confirmFactoryReset {
		y = actionCard60(c, &t, x, y, w,
			i18n.T("center.backup.reset_title"),
			i18n.T("center.backup.reset_desc"),
			cardButton60{
				key:     "config-factory-reset-arm",
				text:    i18n.T("center.backup.reset_btn"),
				kind:    1,
				enabled: true,
				minW:    120,
				onClick: func() {
					a.confirmFactoryReset = true
					a.Refresh()
				},
			},
		)
	} else {
		y = actionCard60(c, &t, x, y, w,
			i18n.T("center.backup.reset_title"),
			i18n.T("center.backup.reset_desc"),
			cardButton60{
				key:     "config-factory-reset-confirm",
				text:    i18n.T("center.backup.reset_confirm"),
				kind:    button60KindDanger,
				enabled: true,
				minW:    140,
				onClick: func() {
					a.executeFactoryReset()
				},
			},
			cardButton60{
				key:     "config-factory-reset-cancel",
				text:    i18n.T("center.common.cancel"),
				kind:    1,
				enabled: true,
				minW:    88,
				onClick: func() {
					a.confirmFactoryReset = false
					a.Refresh()
				},
			},
		)
	}
	a.markSettingControl(c, p, "ConfigFactoryReset", x, resetY, w, max(float32(72), y-resetY-14))

	// Auto-backups summary & open folder
	detail := fmt.Sprintf(i18n.T("center.backup.auto_count"), len(backups))
	if a.backupStatusMsg != "" {
		detail = a.backupStatusMsg
	}
	y = leafAction(c, p, x, y, w,
		i18n.T("center.backup.folder_title"),
		detail,
		i18n.T("center.backup.folder_btn"),
		func() {
			dir := prefs.BackupDirectoryFor(a.Data)
			if err := a.openExternalTarget(dir); err != nil {
				a.pushToast(err.Error())
			}
		},
	)

	return y + 8
}
