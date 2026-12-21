package ui

import (
	"fmt"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

type backupPanelState struct {
	confirmResetOpen bool
	busy             bool
	statusText       string
	statusError      bool
	lastMeta         string
	lastRollback     string
}

func backupFileFilter() string {
	return i18n.T("backup.filter.json") + "\x00*.json\x00" + i18n.T("backup.filter.all") + "\x00*.*\x00\x00"
}

func (a *App) syncBackupLanguage() {
	if lang, ok := a.settings()["Language"].(string); ok && lang != "" {
		i18n.SetLanguage(lang)
	}
}

func (a *App) localizedBackupErr(err error) string {
	if err == nil {
		return ""
	}
	if be, ok := err.(*prefs.BackupError); ok {
		return be.Localized(i18n.Language())
	}
	return err.Error()
}

// backupSettingsSection renders the Backup / Import / Factory Reset section inside
// the General & Window settings tab while preserving the 5.6.2 visual style.
func (a *App) backupSettingsSection(c *ui.Context, p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	y = leafHeading(c, p, i18n.T("backup.section.title"), x, y, w)

	// Language selector synchronized with Go i18n and C++ tray tooltip.
	currentLang := i18n.NormalizeLanguage(a.leafString("Language", i18n.Language()))
	y = leafChoices(c, p, x, y, w, i18n.T("backup.language.title"), [][2]string{
		{i18n.T("backup.language.zh_cn"), i18n.LangZH},
		{i18n.T("backup.language.en_us"), i18n.LangEN},
	}, currentLang, func(value string) {
		norm := i18n.SetLanguage(value)
		a.pushNative("Language", norm)
	})

	// Export configuration backup action row.
	y = leafAction(c, p, x, y, w,
		i18n.T("backup.export.title"),
		i18n.T("backup.export.detail"),
		i18n.T("backup.export.button"),
		func() { a.pickAndExportBackup() },
	)

	// Import configuration backup action row.
	y = leafAction(c, p, x, y, w,
		i18n.T("backup.import.title"),
		i18n.T("backup.import.detail"),
		i18n.T("backup.import.button"),
		func() { a.pickAndImportBackup() },
	)

	// Factory reset action row (opens two-step confirmation dialog; zero mutation before confirm).
	y = leafAction(c, p, x, y, w,
		i18n.T("backup.reset.title"),
		i18n.T("backup.reset.detail"),
		i18n.T("backup.reset.button"),
		func() { a.openFactoryResetDialog() },
	)

	// Metadata & feedback card.
	meta := a.backup.lastMeta
	if meta == "" {
		meta = i18n.T("backup.meta.idle")
	}
	cardH := float32(74)
	if a.backup.statusText != "" {
		cardH += 24
	}
	if a.backup.lastRollback != "" {
		cardH += 22
	}
	settingCard(c, x, y, w, cardH, s.Container)
	lineY := y + 14
	Label(c, i18n.T("backup.section.subtitle"), x+16, lineY, 12, s.OnSurfaceVariant, false, w-32)
	lineY += 24
	Label(c, meta, x+16, lineY, 12, s.OnSurface, false, w-32)
	lineY += 22
	if a.backup.lastRollback != "" {
		Label(c, i18n.Tf("backup.meta.rollback", filepath.Base(a.backup.lastRollback)), x+16, lineY, 11, s.OnSurfaceVariant, false, w-32)
		lineY += 22
	}
	if a.backup.statusText != "" {
		col := s.Primary
		if a.backup.statusError {
			col = s.Error
		}
		Label(c, a.backup.statusText, x+16, lineY, 12, col, true, w-32)
	}
	return y + cardH + 16
}

func (a *App) openFactoryResetDialog() {
	a.backup.confirmResetOpen = true
	a.Refresh()
}

func (a *App) cancelFactoryResetDialog() {
	a.backup.confirmResetOpen = false
	a.Refresh()
}

// factoryResetDialog renders the two-step confirmation modal before executing FactoryReset.
func (a *App) factoryResetDialog(c *ui.Context, w, h float32) {
	_ = w
	_ = h
	p := &a.Palette
	s := &p.Scheme
	const dw, dh = float32(480), float32(236)
	open := true
	ui.DialogBase(c, &open, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, 0.5))
		panel.Width(dw).Height(dh)
		overlayStyle(&panel, p)
		panel.Children(func() {
			Label(c, i18n.T("backup.reset.dialog.title"), 26, 22, 18, s.OnSurface, true, dw-52)
			Label(c, i18n.T("backup.reset.dialog.body"), 26, 62, 13, s.OnSurfaceVariant, false, dw-52)
			Button(c, p, i18n.T("backup.reset.dialog.cancel"), dw-244, dh-64, 102, 40,
				i18n.T("backup.reset.dialog.cancel"), "", true, true, func() {
					open = false
				})
			Button(c, p, i18n.T("backup.reset.dialog.confirm"), dw-132, dh-64, 106, 40,
				i18n.T("backup.reset.dialog.confirm"), "check", false, !a.backup.busy, func() {
					open = false
					a.confirmFactoryReset()
				})
		})
	})
	if !open {
		a.backup.confirmResetOpen = false
	}
}

func (a *App) pickAndExportBackup() {
	if a.backup.busy || a.Win == nil {
		return
	}
	defaultName := fmt.Sprintf("dotisle-backup-%s.json", time.Now().Format("20060102-150405"))
	dest := saveBackupFileDialog(a.Win.NativeHandle(), i18n.T("backup.export.dialog_title"), backupFileFilter(), defaultName, a.Data)
	if dest == "" {
		return
	}
	_ = a.exportBackupToPath(dest)
}

func (a *App) pickAndImportBackup() {
	if a.backup.busy || a.Win == nil {
		return
	}
	src := openFileDialog(a.Win.NativeHandle(), i18n.T("backup.import.dialog_title"), backupFileFilter(), a.Data)
	if src == "" {
		return
	}
	_ = a.importBackupFromPath(src)
}

func (a *App) exportBackupToPath(dest string) error {
	var override map[string]any
	if s := a.settings(); len(s) > 0 {
		override = s
	}
	res, err := prefs.ExportBackup(a.Data, dest, override)
	if err != nil {
		msg := i18n.Tf("backup.export.failed", a.localizedBackupErr(err))
		a.backup.statusText = msg
		a.backup.statusError = true
		a.pushToast(msg)
		return err
	}
	shortSum := res.Bundle.Checksum
	if len(shortSum) > 12 {
		shortSum = shortSum[:12]
	}
	a.backup.lastMeta = i18n.Tf("backup.meta.last_exported", res.Bundle.ExportedAt, shortSum)
	a.backup.statusText = i18n.Tf("backup.export.success", shortSum, res.StrippedSensitiveCount)
	a.backup.statusError = false
	a.pushToast(a.backup.statusText)
	return nil
}

func (a *App) importBackupFromPath(src string) error {
	res, err := prefs.ImportBackup(a.Data, src)
	if err != nil {
		msg := i18n.Tf("backup.import.failed", a.localizedBackupErr(err))
		a.backup.statusText = msg
		a.backup.statusError = true
		a.pushToast(msg)
		return err
	}
	a.applyImportedState(res)
	if a.Win != nil && a.Connected {
		a.startAsync(func() {
			reply, reqErr := island.Request("reloadSettings", map[string]any{})
			a.applyAsync(func() {
				a.applyCommandReply("reloadSettings", reply, reqErr)
			})
		})
	}
	return nil
}

func (a *App) applyImportedState(res *prefs.ImportResult) {
	if res == nil {
		return
	}
	if res.Preferences != nil {
		a.Prefs = *res.Preferences
	} else if a.Data != "" {
		if loaded, err := prefs.Load(filepath.Join(a.Data, "preferences.json")); err == nil {
			a.Prefs = loaded
		}
	}
	if a.State == nil {
		a.State = map[string]any{}
	}
	a.State["settings"] = res.NormalizedSettings
	i18n.SetLanguage(res.Language)
	a.backup.lastRollback = res.RollbackPath
	a.backup.lastMeta = i18n.Tf("backup.meta.last_imported", res.ExportedAt, res.AppVersion)
	a.backup.statusText = i18n.Tf("backup.import.success", res.AppVersion)
	a.backup.statusError = false
	a.pushToast(a.backup.statusText)
}

func (a *App) confirmFactoryReset() error {
	a.backup.confirmResetOpen = false
	res, err := prefs.FactoryReset(a.Data, true)
	if err != nil {
		msg := i18n.Tf("backup.reset.failed", a.localizedBackupErr(err))
		a.backup.statusText = msg
		a.backup.statusError = true
		a.pushToast(msg)
		return err
	}
	a.Prefs = res.Preferences
	if a.State == nil {
		a.State = map[string]any{}
	}
	a.State["settings"] = res.DefaultSettings
	i18n.SetLanguage(res.Language)
	a.backup.lastRollback = res.RollbackPath
	a.backup.statusText = i18n.T("backup.reset.success")
	a.backup.statusError = false
	a.pushToast(a.backup.statusText)
	if a.Win != nil && a.Connected {
		a.startAsync(func() {
			reply, reqErr := island.Request("reloadSettings", map[string]any{})
			a.applyAsync(func() {
				a.applyCommandReply("reloadSettings", reply, reqErr)
			})
		})
	}
	return nil
}

// backupStatusHasNoChinese verifies helper for tests in en-US mode.
func backupStringHasCJK(s string) bool {
	for _, r := range s {
		if r >= 0x4E00 && r <= 0x9FFF {
			return true
		}
	}
	return false
}

// ensure strings package is referenced cleanly across build tags.
var _ = strings.TrimSpace
