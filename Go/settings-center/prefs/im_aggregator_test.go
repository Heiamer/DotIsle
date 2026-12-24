package prefs

import (
	"bytes"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

func TestImAggregatorThreeStateCompatibility(t *testing.T) {
	dir := t.TempDir()

	// 1. 全新安装（无 settings.json）：与 C++ ImConfig 默认值严格对齐（enabled=true, uiaReadBody=true, wechat=false）
	cleanPath := filepath.Join(dir, "clean", "settings.json")
	cfg, err := LoadImAggregatorFromSettings(cleanPath)
	if err != nil {
		t.Fatalf("clean install load failed: %v", err)
	}
	if !cfg.Enabled || !cfg.UiaReadBody || cfg.WeChat || !cfg.QQ || !cfg.Discord || !cfg.Telegram || !cfg.DingTalk || !cfg.Feishu || !cfg.WeCom ||
		cfg.DedupeWindowSeconds != 8 || cfg.UiaTimeoutMs != 350 || cfg.UiaThrottleMs != 1200 || cfg.MaxConversations != 24 {
		t.Fatalf("unexpected clean install defaults: %+v", cfg)
	}
	cfg.Enabled = false
	cfg.UiaReadBody = false
	cfg.Telegram = false
	cfg.DedupeWindowSeconds = 999 // 应钳制到 120
	cfg.UiaThrottleMs = 50        // 应钳制到 200
	cfg.MaxConversations = 999    // 应钳制到 64
	if err := SaveImAggregatorToSettings(cleanPath, cfg); err != nil {
		t.Fatalf("clean install save failed: %v", err)
	}
	reloaded, err := LoadImAggregatorFromSettings(cleanPath)
	if err != nil {
		t.Fatalf("clean install reload failed: %v", err)
	}
	if reloaded.Enabled || reloaded.UiaReadBody || reloaded.Telegram ||
		reloaded.DedupeWindowSeconds != 120 || reloaded.UiaThrottleMs != 200 || reloaded.MaxConversations != 64 {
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
	if !upgraded.Enabled || !upgraded.UiaReadBody || upgraded.WeChat || !upgraded.Feishu || upgraded.DingTalk || upgraded.WeCom {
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

func TestImAggregatorDefaultsMatchCppCanonical(t *testing.T) {
	// 与 C++ settings_merge.h canonicalCoreDefaultsJson() 及 backup_migration.go coreDefaultsJSON 逐字段对齐
	var canonicalRoot map[string]json.RawMessage
	if err := json.Unmarshal([]byte(coreDefaultsJSON), &canonicalRoot); err != nil {
		t.Fatalf("parse coreDefaultsJSON failed: %v", err)
	}
	rawIm, ok := canonicalRoot["ImAggregator"]
	if !ok {
		t.Fatal("coreDefaultsJSON missing ImAggregator")
	}
	var canonicalCfg ImAggregatorConfig
	if err := json.Unmarshal(rawIm, &canonicalCfg); err != nil {
		t.Fatalf("unmarshal canonical ImAggregator failed: %v", err)
	}
	got := DefaultImAggregatorConfig()
	if got != canonicalCfg {
		t.Fatalf("Go DefaultImAggregatorConfig() diverges from C++ canonical defaults:\n got: %+v\nwant: %+v", got, canonicalCfg)
	}
}
