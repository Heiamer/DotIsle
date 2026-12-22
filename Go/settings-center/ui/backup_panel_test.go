package ui

import (
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"os"
	"path/filepath"
	"testing"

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
	tt := ui.NewTester(func(c *ui.Context) {
		a.backupSettingsSection(c, &a.Palette, 20, 20, 720)
		if a.backup.confirmResetOpen {
			a.factoryResetDialog(c, 960, 900)
		}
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

	tt := ui.NewTester(func(c *ui.Context) {
		a.backupSettingsSection(c, &a.Palette, 20, 20, 720)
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

	tt := ui.NewTester(func(c *ui.Context) {
		a.backupSettingsSection(c, &a.Palette, 20, 20, 720)
	}, 960, 720)
	tt.Frame()

	if !tt.HasText("检测到上次配置迁移未完成，已自动回滚并恢复原有配置与数据") {
		t.Fatalf("expected startup recovery notice passed from main.go to render; got %v", tt.Texts())
	}
}
