package prefs

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"
)

func TestImAggregatorThreeStateCompatibility(t *testing.T) {
	dir := t.TempDir()

	// 1. 全新安装（无 settings.json）：默认安全关闭总开关、UIA 正文与微信
	cleanPath := filepath.Join(dir, "clean", "settings.json")
	cfg, err := LoadImAggregatorFromSettings(cleanPath)
	if err != nil {
		t.Fatalf("clean install load failed: %v", err)
	}
	if cfg.Enabled || cfg.UiaReadBody || cfg.WeChat || !cfg.QQ || !cfg.Discord || !cfg.Telegram || !cfg.DingTalk || !cfg.Feishu || !cfg.WeCom {
		t.Fatalf("unexpected clean install defaults: %+v", cfg)
	}
	cfg.Enabled = true
	cfg.UiaReadBody = true
	cfg.Telegram = false
	cfg.DedupeWindowSeconds = 999 // 应钳制到 120
	if err := SaveImAggregatorToSettings(cleanPath, cfg); err != nil {
		t.Fatalf("clean install save failed: %v", err)
	}
	reloaded, err := LoadImAggregatorFromSettings(cleanPath)
	if err != nil {
		t.Fatalf("clean install reload failed: %v", err)
	}
	if !reloaded.Enabled || !reloaded.UiaReadBody || reloaded.Telegram || reloaded.DedupeWindowSeconds != 120 {
		t.Fatalf("clean reload mismatch: %+v", reloaded)
	}

	// 2. 从 5.6.2 升级（无 ImAggregator 字段，兼容旧版 *MessageHintsEnabled）
	upgradePath := filepath.Join(dir, "upgrade_settings.json")
	legacyJSON := `{"SettingsTheme":"Dark","WeChatMessageHintsEnabled":false,"FeishuMessageHintsEnabled":true,"DingTalkMessageHintsEnabled":false,"WeComMessageHintsEnabled":false}`
	if err := os.WriteFile(upgradePath, []byte(legacyJSON), 0o600); err != nil {
		t.Fatal(err)
	}
	upgraded, err := LoadImAggregatorFromSettings(upgradePath)
	if err != nil {
		t.Fatalf("5.6.2 upgrade load failed: %v", err)
	}
	if upgraded.Enabled || upgraded.UiaReadBody || upgraded.WeChat || !upgraded.Feishu || upgraded.DingTalk || upgraded.WeCom {
		t.Fatalf("legacy hints migration mismatch: %+v", upgraded)
	}
	if !upgraded.QQ || !upgraded.Discord || !upgraded.Telegram {
		t.Fatalf("new platform defaults lost during upgrade: %+v", upgraded)
	}

	// 3. 损坏 JSON（必须返回错误、拒绝写入，并逐字节保留原文件）
	corruptPath := filepath.Join(dir, "corrupted_settings.json")
	corruptBytes := []byte("{\"SettingsTheme\":\"Dark\", BROKEN_JSON_DO_NOT_OVERWRITE\n")
	if err := os.WriteFile(corruptPath, corruptBytes, 0o600); err != nil {
		t.Fatal(err)
	}
	if _, err := LoadImAggregatorFromSettings(corruptPath); err == nil {
		t.Fatal("corrupted settings.json must return an error")
	}
	if err := SaveImAggregatorToSettings(corruptPath, DefaultImAggregatorConfig()); err == nil {
		t.Fatal("save must refuse to overwrite corrupted settings.json")
	}
	afterBytes, err := os.ReadFile(corruptPath)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(afterBytes, corruptBytes) {
		t.Fatalf("corrupted settings.json was modified: got %q want %q", afterBytes, corruptBytes)
	}
}
