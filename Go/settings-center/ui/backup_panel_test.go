package ui

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

func TestBackupPanelRenderAndTwoStepResetConfirm(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Connected = true

	var sent []struct {
		name  string
		value any
	}
	a.onCommand = func(name string, value any) {
		sent = append(sent, struct {
			name  string
			value any
		}{name: name, value: value})
	}

	// 1. 验证「常规与窗口」页面真实渲染出配置备份与恢复卡片（含剪贴板历史及图片开关）
	tt := ui.NewTester(func() {
		st := a.signals()
		ui.Dynamic(func() {
			_ = st.rev.Get()
			st.building = true
			defer func() { st.building = false }()
			a.backupSettingsSection(&a.Palette, 20, 20, 720)
			if a.backup.confirmResetOpen {
				a.factoryResetDialog(960, 900)
			}
		})
	}, 960, 900)
	tt.Frame()

	for _, want := range []string{"配置备份与恢复", "包含剪贴板历史及图片", "导出配置备份", "导入配置备份", "恢复出厂设置"} {
		if !tt.HasText(want) {
			t.Fatalf("backupSettingsSection missing expected text %q; got %v", want, tt.Texts())
		}
	}

	// 2. 点击「执行恢复出厂」必须先弹二次确认框，绝不能直接发 factoryResetConfig
	if err := tt.Click("执行恢复出厂"); err != nil {
		t.Fatalf("failed to click 执行恢复出厂: %v", err)
	}
	tt.Frame()
	if !a.backup.confirmResetOpen {
		t.Fatal("expected confirmResetOpen == true after clicking reset button")
	}
	if len(sent) != 0 {
		t.Fatalf("reset must NOT dispatch command before confirmation, got: %+v", sent)
	}
	if !tt.HasText("确认恢复出厂设置？") {
		t.Fatalf("factoryResetDialog did not render confirmation heading")
	}

	// 3. 在弹窗中点击「确认恢复出厂」后才发出 factoryResetConfig{"confirmed":true}
	if err := tt.Click("确认恢复出厂"); err != nil {
		t.Fatalf("failed to click 确认恢复出厂: %v", err)
	}
	if len(sent) != 1 || sent[0].name != "factoryResetConfig" {
		t.Fatalf("expected factoryResetConfig command, got: %+v", sent)
	}
	if payload, ok := sent[0].value.(map[string]any); !ok || payload["confirmed"] != true {
		t.Fatalf("expected confirmed=true payload, got: %+v", sent[0].value)
	}
	tt.Frame()

	// 4. 切换「包含剪贴板历史及图片」开关后导出必须携带 includeClipboard=true
	if err := tt.Click("切换包含剪贴板历史及图片"); err != nil {
		t.Fatalf("failed to toggle 切换包含剪贴板历史及图片: %v", err)
	}
	tt.Frame()
	if !a.backup.includeClipboard {
		t.Fatal("expected includeClipboard == true after clicking switch")
	}
	a.exportBackupToPath(`C:\Temp\dotisle-backup-20261221.json`)
	if len(sent) != 2 || sent[1].name != "exportConfigBackup" {
		t.Fatalf("expected exportConfigBackup IPC call, got: %+v", sent)
	}
	if payload, ok := sent[1].value.(map[string]any); !ok || payload["includeClipboard"] != true || payload["includeClipboardImages"] != true {
		t.Fatalf("expected includeClipboard & includeClipboardImages == true, got: %+v", sent[1].value)
	}

	// 5. 导入前预检与覆盖确认提示 + 迁移后凭据重填清单渲染
	srcDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{
		"SettingsTheme": "Dark",
		"mailAuthCode": "secret-mail-code",
		"AiQuotaMonitor": {"enabled": true}
	}`), 0o644)
	backupFile := filepath.Join(srcDir, "dotisle-backup-20261221.json")
	if _, err := prefs.ExportConfigBackup(srcDir, backupFile, prefs.ExportBackupOptions{}); err != nil {
		t.Fatalf("ExportConfigBackup failed: %v", err)
	}
	a.prepareImportBackupFromPath(backupFile)
	tt.Frame()
	if !a.backup.confirmImportOpen {
		t.Fatal("expected confirmImportOpen == true after valid backup inspection")
	}
	if !tt.HasText("确认覆盖导入该配置备份？") {
		t.Fatalf("expected overwrite confirmation prompt in backup panel")
	}
	if err := tt.Click("确认覆盖导入"); err != nil {
		t.Fatalf("failed to click 确认覆盖导入: %v", err)
	}
	if len(sent) != 3 || sent[2].name != "importConfigBackup" {
		t.Fatalf("expected importConfigBackup IPC call after overwrite confirm, got: %+v", sent)
	}

	// 6. 验证凭据重填清单展示
	a.backup.reenterCredentials = a.backup.pendingImportPreview.ReenterCredentials
	a.Refresh()
	tt.Frame()
	if !tt.HasText("需在新电脑重新填写的凭据清单") {
		t.Fatalf("expected credential re-entry checklist to render; got %v", tt.Texts())
	}
}

func TestBackupPanelStartupPendingTransactionRecovery(t *testing.T) {
	RegisterFonts()
	a := newTestApp(t)
	a.Data = t.TempDir()

	origSettings := []byte(`{"SettingsTheme":"Light"}` + "\n")
	stageSettings := []byte(`{"SettingsTheme":"Dark"}` + "\n")
	bakDir := filepath.Join(a.Data, prefs.MigrationBackupDirName)
	stgDir := filepath.Join(a.Data, prefs.MigrationStagingDirName)
	_ = os.MkdirAll(bakDir, 0o755)
	_ = os.MkdirAll(stgDir, 0o755)
	_ = os.WriteFile(filepath.Join(bakDir, "bak-0.bak"), origSettings, 0o644)
	_ = os.WriteFile(filepath.Join(stgDir, "stage-0.bin"), stageSettings, 0o644)
	_ = os.WriteFile(filepath.Join(a.Data, "settings.json"), []byte(`{"corrupted":`), 0o644)
	bakSum := sha256.Sum256(origSettings)
	stgSum := sha256.Sum256(stageSettings)
	_ = os.WriteFile(filepath.Join(a.Data, prefs.MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1,
		"state": "committing",
		"startedAt": "2026-12-21T00:00:00Z",
		"files": [
			{"relativePath": "settings.json", "existedBefore": true, "backupName": "bak-0.bak", "backupSha256": %q, "stagingName": "stage-0.bin", "stagingSha256": %q}
		]
	}`, hex.EncodeToString(bakSum[:]), hex.EncodeToString(stgSum[:]))), 0o644)

	tt := ui.NewTester(func() {
		a.backupSettingsSection(&a.Palette, 20, 20, 720)
	}, 960, 720)
	tt.Frame()

	got, err := os.ReadFile(filepath.Join(a.Data, "settings.json"))
	if err != nil || string(got) != string(origSettings) {
		t.Fatalf("expected startup recovery in backup panel to restore settings.json, got %q err=%v", string(got), err)
	}
	if !tt.HasText("检测到上次配置迁移未完成，已自动回滚并恢复原有配置与数据") {
		t.Fatalf("expected recovery notice in backup panel; got %v", tt.Texts())
	}
}

func TestBackupPanelReceivesStartupRecoveryFromPrefsLoadWithRecovery(t *testing.T) {
	RegisterFonts()
	dataDir := t.TempDir()
	origSettings := []byte(`{"SettingsTheme":"Light"}` + "\n")
	origPrefs := []byte(`{"schema":3,"dark":false}` + "\n")
	stageSettings := []byte(`{"SettingsTheme":"Dark"}` + "\n")
	stagePrefs := []byte(`{"schema":3,"dark":true}` + "\n")
	bakDir := filepath.Join(dataDir, prefs.MigrationBackupDirName)
	stgDir := filepath.Join(dataDir, prefs.MigrationStagingDirName)
	_ = os.MkdirAll(bakDir, 0o755)
	_ = os.MkdirAll(stgDir, 0o755)
	_ = os.WriteFile(filepath.Join(bakDir, "bak-0.bak"), origSettings, 0o644)
	_ = os.WriteFile(filepath.Join(bakDir, "bak-1.bak"), origPrefs, 0o644)
	_ = os.WriteFile(filepath.Join(stgDir, "stage-0.bin"), stageSettings, 0o644)
	_ = os.WriteFile(filepath.Join(stgDir, "stage-1.bin"), stagePrefs, 0o644)
	_ = os.WriteFile(filepath.Join(dataDir, "settings.json"), []byte(`{"corrupted":`), 0o644)
	_ = os.WriteFile(filepath.Join(dataDir, "preferences.json"), []byte(`{"corrupted":`), 0o644)
	shaHex := func(b []byte) string {
		s := sha256.Sum256(b)
		return hex.EncodeToString(s[:])
	}
	_ = os.WriteFile(filepath.Join(dataDir, prefs.MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1,
		"state": "committing",
		"startedAt": "2026-12-21T00:00:00Z",
		"files": [
			{"relativePath": "settings.json", "existedBefore": true, "backupName": "bak-0.bak", "backupSha256": %q, "stagingName": "stage-0.bin", "stagingSha256": %q},
			{"relativePath": "preferences.json", "existedBefore": true, "backupName": "bak-1.bak", "backupSha256": %q, "stagingName": "stage-1.bin", "stagingSha256": %q}
		]
	}`, shaHex(origSettings), shaHex(stageSettings), shaHex(origPrefs), shaHex(stagePrefs))), 0o644)

	// Simulate exact main.go startup sequence: prefs.LoadWithRecovery runs BEFORE ui.App is constructed.
	prefsPath, _, _ := prefs.Paths(dataDir)
	p, rec, err := prefs.LoadWithRecovery(prefsPath)
	if err != nil {
		t.Fatalf("LoadWithRecovery failed: %v", err)
	}
	if !rec.HadPendingTransaction || !rec.Recovered {
		t.Fatalf("expected recovery result from LoadWithRecovery, got %+v", rec)
	}

	a := newTestApp(t)
	a.Prefs = p
	a.Data = dataDir
	a.StartupRecovery = rec

	tt := ui.NewTester(func() {
		a.backupSettingsSection(&a.Palette, 20, 20, 720)
	}, 960, 720)
	tt.Frame()

	if !tt.HasText("检测到上次配置迁移未完成，已自动回滚并恢复原有配置与数据") {
		t.Fatalf("expected startup recovery notice passed from main.go to render; got %v", tt.Texts())
	}
}

func TestBackupImportAndFactoryResetReloadPreferences(t *testing.T) {
	dataDir := t.TempDir()
	prefsPath, _, _ := prefs.Paths(dataDir)

	initial := prefs.Default()
	initial.Dark = false
	initial.Monet = true
	initial.ControlCenterTheme = "Original"
	if err := prefs.Save(prefsPath, &initial); err != nil {
		t.Fatalf("save initial prefs: %v", err)
	}

	a := &App{
		Prefs:                 initial,
		Data:                  dataDir,
		Connected:             true,
		layoutLoaded:          true,
		startupSettingsLoaded: true,
	}
	a.overview.loaded = true
	a.islandDraft.loaded = true

	done := make(chan struct{}, 4)
	a.onApplyAsync = func(fn func()) {
		fn()
		done <- struct{}{}
	}
	waitAsync := func(step string) {
		t.Helper()
		select {
		case <-done:
		case <-time.After(3 * time.Second):
			t.Fatalf("timed out waiting for async callback in %s", step)
		}
	}

	// 1. importBackupFromPath 成功后必须立即从磁盘热重载 preferences.json，后续 savePrefs 不覆写恢复字段
	a.onAsyncRequest = func(name string, _ any) (map[string]any, error) {
		if name != "importConfigBackup" {
			t.Fatalf("unexpected IPC command: %s", name)
		}
		restored := prefs.Default()
		restored.Dark = true
		restored.Monet = false
		restored.ControlCenterTheme = "Gallery"
		if err := prefs.SaveCenterLayout(filepath.Join(dataDir, "center-layout.json"), prefs.CenterLayout{DisabledModules: map[string]bool{"mail": true}}); err != nil {
			return nil, err
		}
		if err := prefs.Save(prefsPath, &restored); err != nil {
			return nil, err
		}
		return map[string]any{
			"success":      true,
			"reloaded":     true,
			"rollbackPath": filepath.Join(dataDir, "backups", "auto-backup-test.json"),
		}, nil
	}

	a.importBackupFromPath(filepath.Join(dataDir, "backup.json"))
	waitAsync("importBackupFromPath")

	if a.backup.statusError {
		t.Fatalf("expected import to succeed cleanly, got error: %s", a.backup.statusText)
	}
	if !a.Prefs.Dark || a.Prefs.Monet || a.Prefs.ControlCenterTheme != "Gallery" {
		t.Fatalf("expected in-memory prefs hot-reloaded after import, got dark=%v monet=%v theme=%q",
			a.Prefs.Dark, a.Prefs.Monet, a.Prefs.ControlCenterTheme)
	}
	if a.overview.loaded || !a.layoutLoaded || a.islandDraft.loaded || a.startupSettingsLoaded {
		t.Fatal("expected cached local store flags to reset after import hot-reload")
	}
	if !a.layout.DisabledModules["mail"] {
		t.Fatal("导入后的邮箱禁用标记未立即热重载")
	}

	// 修改另一偏好并保存：不得用旧内存覆写刚恢复的 Dark/Monet/ControlCenterTheme
	a.Prefs.Translation = false
	if !a.savePrefs() {
		t.Fatal("expected savePrefs to succeed after import reload")
	}
	onDiskAfterImportSave, err := prefs.Load(prefsPath)
	if err != nil {
		t.Fatalf("load prefs after post-import save: %v", err)
	}
	if !onDiskAfterImportSave.Dark || onDiskAfterImportSave.Monet ||
		onDiskAfterImportSave.ControlCenterTheme != "Gallery" || onDiskAfterImportSave.Translation {
		t.Fatalf("post-import savePrefs corrupted restored prefs on disk: %+v", onDiskAfterImportSave)
	}

	// 2. confirmFactoryReset 成功后必须立即从磁盘热重载 preferences.json，后续 savePrefs 不回写旧内存
	a.overview.loaded = true
	a.layoutLoaded = true
	a.islandDraft.loaded = true
	a.startupSettingsLoaded = true
	a.onAsyncRequest = func(name string, _ any) (map[string]any, error) {
		if name != "factoryResetConfig" {
			t.Fatalf("unexpected IPC command: %s", name)
		}
		if err := os.Remove(prefsPath); err != nil && !os.IsNotExist(err) {
			return nil, err
		}
		_ = os.Remove(filepath.Join(dataDir, "settings.json"))
		if err := os.Remove(filepath.Join(dataDir, "center-layout.json")); err != nil {
			return nil, err
		}
		return map[string]any{
			"success":      true,
			"reset":        true,
			"rollbackPath": filepath.Join(dataDir, "backups", "auto-reset-test.json"),
		}, nil
	}

	a.confirmFactoryReset()
	waitAsync("confirmFactoryReset")

	if a.backup.statusError {
		t.Fatalf("expected factory reset to succeed cleanly, got error: %s", a.backup.statusText)
	}
	if a.Prefs.Dark || !a.Prefs.Monet || a.Prefs.ControlCenterTheme != "Original" {
		t.Fatalf("expected in-memory prefs reloaded to defaults after factory reset, got dark=%v monet=%v theme=%q",
			a.Prefs.Dark, a.Prefs.Monet, a.Prefs.ControlCenterTheme)
	}
	if a.overview.loaded || !a.layoutLoaded || a.islandDraft.loaded || a.startupSettingsLoaded {
		t.Fatal("expected cached local store flags to reset after factory reset reload")
	}
	if a.layout.DisabledModules["mail"] {
		t.Fatal("恢复出厂后的旧邮箱禁用标记未清除")
	}
	a.Prefs.WordHighlight = false
	if !a.savePrefs() {
		t.Fatal("expected savePrefs to succeed after factory reset reload")
	}
	onDiskAfterResetSave, err := prefs.Load(prefsPath)
	if err != nil {
		t.Fatalf("load prefs after post-reset save: %v", err)
	}
	if onDiskAfterResetSave.Dark || !onDiskAfterResetSave.Monet ||
		onDiskAfterResetSave.ControlCenterTheme != "Original" || onDiskAfterResetSave.WordHighlight {
		t.Fatalf("post-reset savePrefs overwrote disk with stale pre-reset prefs: %+v", onDiskAfterResetSave)
	}

	// 3. 负向用例：磁盘 preferences.json 损坏时不得吞错伪成功，必须显式报错并进入只读保护
	corruptRaw := []byte(`{"schema":3,"dark":true`)
	a.onAsyncRequest = func(name string, _ any) (map[string]any, error) {
		if err := os.WriteFile(prefsPath, corruptRaw, 0o600); err != nil {
			return nil, err
		}
		return map[string]any{"success": true, "reloaded": true}, nil
	}
	a.importBackupFromPath(filepath.Join(dataDir, "corrupt_prefs_backup.json"))
	waitAsync("importBackupFromPath-corrupt")

	if !a.backup.statusError {
		t.Fatal("expected statusError == true when preferences.json reload fails after import")
	}
	if !a.PrefsReadOnly {
		t.Fatal("expected PrefsReadOnly == true when preferences.json is corrupt")
	}
	if a.savePrefs() {
		t.Fatal("expected savePrefs to refuse writing while PrefsReadOnly is active")
	}
	preserved, err := os.ReadFile(prefsPath)
	if err != nil {
		t.Fatalf("read preserved corrupt prefs: %v", err)
	}
	if !bytes.Equal(preserved, corruptRaw) {
		t.Fatalf("corrupt preferences.json was modified: got %q want %q", preserved, corruptRaw)
	}
}
