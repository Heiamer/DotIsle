package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
)

// ImAggregatorConfig mirrors C++ settings.json "ImAggregator" 1:1.
type ImAggregatorConfig struct {
	Enabled             bool `json:"enabled"`
	UiaReadBody         bool `json:"uiaReadBody"`
	WeChat              bool `json:"wechat"`
	QQ                  bool `json:"qq"`
	Discord             bool `json:"discord"`
	Telegram            bool `json:"telegram"`
	DingTalk            bool `json:"dingtalk"`
	Feishu              bool `json:"feishu"`
	WeCom               bool `json:"wecom"`
	DedupeWindowSeconds int  `json:"dedupeWindowSeconds"`
	UiaTimeoutMs        int  `json:"uiaTimeoutMs"`
}

// DefaultImAggregatorConfig returns the canonical 5.6.2+ defaults.
func DefaultImAggregatorConfig() ImAggregatorConfig {
	return ImAggregatorConfig{
		Enabled:             true,
		UiaReadBody:         false,
		WeChat:              true,
		QQ:                  true,
		Discord:             true,
		Telegram:            true,
		DingTalk:            true,
		Feishu:              true,
		WeCom:               true,
		DedupeWindowSeconds: 8,
		UiaTimeoutMs:        350,
	}
}

// Normalize clamps numeric fields to valid bounds.
func (c *ImAggregatorConfig) Normalize() {
	if c.DedupeWindowSeconds < 1 {
		c.DedupeWindowSeconds = 1
	} else if c.DedupeWindowSeconds > 120 {
		c.DedupeWindowSeconds = 120
	}
	if c.UiaTimeoutMs < 50 {
		c.UiaTimeoutMs = 50
	} else if c.UiaTimeoutMs > 2000 {
		c.UiaTimeoutMs = 2000
	}
}

// LoadImAggregatorFromSettings reads ImAggregator from settings.json with strict
// three-state compatibility:
//   - clean install (missing file) -> defaults, nil error;
//   - 5.6.2 upgrade (missing ImAggregator object) -> defaults merged with legacy *MessageHintsEnabled keys;
//   - corrupted JSON -> ErrPrefs error, original file bytes untouched.
func LoadImAggregatorFromSettings(path string) (ImAggregatorConfig, error) {
	cfg := DefaultImAggregatorConfig()
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return cfg, nil
	}
	if err != nil {
		return cfg, err
	}
	if len(raw) == 0 || len(raw) > 16*1024*1024 {
		return DefaultImAggregatorConfig(), ErrPrefs("settings.json 读取失败，原文件已保留")
	}
	// Strip UTF-8 BOM if present
	if len(raw) >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF {
		raw = raw[3:]
	}
	var root map[string]any
	if err := json.Unmarshal(raw, &root); err != nil || root == nil {
		return DefaultImAggregatorConfig(), ErrPrefs("settings.json 读取失败，原文件已保留")
	}

	if v, ok := root["WeChatMessageHintsEnabled"].(bool); ok {
		cfg.WeChat = v
	}
	if v, ok := root["WeComMessageHintsEnabled"].(bool); ok {
		cfg.WeCom = v
	}
	if v, ok := root["FeishuMessageHintsEnabled"].(bool); ok {
		cfg.Feishu = v
	}
	if v, ok := root["DingTalkMessageHintsEnabled"].(bool); ok {
		cfg.DingTalk = v
	}

	if imMap, ok := root["ImAggregator"].(map[string]any); ok {
		if v, ok := imMap["enabled"].(bool); ok {
			cfg.Enabled = v
		}
		if v, ok := imMap["uiaReadBody"].(bool); ok {
			cfg.UiaReadBody = v
		}
		if v, ok := imMap["wechat"].(bool); ok {
			cfg.WeChat = v
		}
		if v, ok := imMap["qq"].(bool); ok {
			cfg.QQ = v
		}
		if v, ok := imMap["discord"].(bool); ok {
			cfg.Discord = v
		}
		if v, ok := imMap["telegram"].(bool); ok {
			cfg.Telegram = v
		}
		if v, ok := imMap["dingtalk"].(bool); ok {
			cfg.DingTalk = v
		}
		if v, ok := imMap["feishu"].(bool); ok {
			cfg.Feishu = v
		}
		if v, ok := imMap["wecom"].(bool); ok {
			cfg.WeCom = v
		}
		if v, ok := imMap["dedupeWindowSeconds"].(float64); ok {
			cfg.DedupeWindowSeconds = int(v)
		}
		if v, ok := imMap["uiaTimeoutMs"].(float64); ok {
			cfg.UiaTimeoutMs = int(v)
		}
	}

	cfg.Normalize()
	return cfg, nil
}

// SaveImAggregatorToSettings merges ImAggregator (and legacy *MessageHintsEnabled keys)
// into settings.json atomically. Refuses to overwrite corrupted JSON files.
func SaveImAggregatorToSettings(path string, cfg ImAggregatorConfig) error {
	cfg.Normalize()
	root := map[string]any{}
	raw, err := os.ReadFile(path)
	if err == nil {
		if len(raw) == 0 || len(raw) > 16*1024*1024 {
			return ErrPrefs("设置文件异常，原文件已保留")
		}
		if len(raw) >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF {
			raw = raw[3:]
		}
		if err := json.Unmarshal(raw, &root); err != nil || root == nil {
			return ErrPrefs("设置文件异常，原文件已保留")
		}
	} else if !os.IsNotExist(err) {
		return err
	}

	root["ImAggregator"] = cfg
	root["WeChatMessageHintsEnabled"] = cfg.WeChat
	root["WeComMessageHintsEnabled"] = cfg.WeCom
	root["FeishuMessageHintsEnabled"] = cfg.Feishu
	root["DingTalkMessageHintsEnabled"] = cfg.DingTalk

	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	return atomicSave(path, root)
}
