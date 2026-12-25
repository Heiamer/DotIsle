package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
)

// ImAggregatorConfig 与 C++ settings.json 中 "ImAggregator" 保持 1:1 映射。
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
	UiaThrottleMs       int  `json:"uiaThrottleMs"`
	MaxConversations    int  `json:"maxConversations"`
}

// DefaultImAggregatorConfig 返回与 C++ ImConfig / canonicalCoreDefaultsJson 对齐的默认配置：
// IM 聚合器与 UIA 正文读取默认开启，微信（需风险确认）默认关闭，其余 6 平台默认开启。
func DefaultImAggregatorConfig() ImAggregatorConfig {
	return ImAggregatorConfig{
		Enabled:             true,
		UiaReadBody:         true,
		WeChat:              false,
		QQ:                  true,
		Discord:             true,
		Telegram:            true,
		DingTalk:            true,
		Feishu:              true,
		WeCom:               true,
		DedupeWindowSeconds: 8,
		UiaTimeoutMs:        350,
		UiaThrottleMs:       1200,
		MaxConversations:    24,
	}
}

// Normalize 钳制数值范围到与 C++ ImConfig::normalize() 一致的合法边界。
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
	if c.UiaThrottleMs == 0 {
		c.UiaThrottleMs = 1200
	} else if c.UiaThrottleMs < 200 {
		c.UiaThrottleMs = 200
	} else if c.UiaThrottleMs > 10000 {
		c.UiaThrottleMs = 10000
	}
	if c.MaxConversations == 0 {
		c.MaxConversations = 24
	} else if c.MaxConversations < 4 {
		c.MaxConversations = 4
	} else if c.MaxConversations > 64 {
		c.MaxConversations = 64
	}
}

// LoadImAggregatorFromSettings 以严格三态兼容性读取 settings.json 中的 ImAggregator：
//   - 全新安装（文件不存在）-> 返回安全默认值，nil 错误；
//   - 5.6.2 升级（缺少 ImAggregator 对象）-> 默认值合并旧版 *MessageHintsEnabled 键；
//   - 损坏 JSON -> 返回 ErrPrefs 错误，原文件字节保持原封不动。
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
	raw = StripUTF8BOM(raw)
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
		if v, ok := imMap["uiaThrottleMs"].(float64); ok {
			cfg.UiaThrottleMs = int(v)
		}
		if v, ok := imMap["maxConversations"].(float64); ok {
			cfg.MaxConversations = int(v)
		}
	}

	cfg.Normalize()
	return cfg, nil
}

// SaveImAggregatorToSettings 原子写回 ImAggregator 与旧版 *MessageHintsEnabled 键，拒绝覆盖损坏 JSON。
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
