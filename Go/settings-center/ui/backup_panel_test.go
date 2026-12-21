package ui

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestBackupPanelCOUI17RenderAndTwoStepResetConfirm(t *testing.T) {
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

	// 1. 验证「常规与窗口」页面真实渲染出配置备份与恢复卡片
	tt := ui.NewTester(func(c *ui.Context) {
		a.backupSettingsSection(c, &a.Palette, 20, 20, 720)
		if a.backup.confirmResetOpen {
			a.factoryResetDialog(c, 960, 720)
		}
	}, 960, 720)
	tt.Frame()

	for _, want := range []string{"配置备份与恢复", "导出配置备份", "导入配置备份", "恢复出厂设置"} {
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

	// 4. 验证导出与导入均统一通过 C++ IPC 单一真源派发
	a.exportBackupToPath(`C:\Temp\dotisle-backup.json`)
	a.importBackupFromPath(`C:\Temp\dotisle-backup.json`)
	if len(sent) != 3 || sent[1].name != "exportConfigBackup" || sent[2].name != "importConfigBackup" {
		t.Fatalf("expected exportConfigBackup & importConfigBackup IPC calls, got: %+v", sent)
	}
}
