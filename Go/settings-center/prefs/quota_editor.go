package prefs

import (
	"encoding/json"
	"os"
)

// QuotaEditor keeps the optional AI-quota presentation switches that have no
// native settings contract. The quota readings themselves always come from the
// island snapshot; no credential, token or password is stored here.
type QuotaEditor struct {
	LowQuotaPinned         bool `json:"lowQuotaPinned"`
	RefreshEveryFiveMinute bool `json:"refreshEveryFiveMinutes"`
	KeepTray               bool `json:"keepTray"`
}

func DefaultQuotaEditor() QuotaEditor {
	return QuotaEditor{LowQuotaPinned: true, RefreshEveryFiveMinute: true, KeepTray: true}
}

func LoadQuotaEditor(path string) (QuotaEditor, error) {
	p := DefaultQuotaEditor()
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return p, nil
	}
	if err != nil {
		return p, err
	}
	if len(raw) > 4096 {
		return p, ErrPrefs("AI 额度扩展配置过大，已保留原文件")
	}
	if err := json.Unmarshal(raw, &p); err != nil {
		return DefaultQuotaEditor(), err
	}
	return p, nil
}

func SaveQuotaEditor(path string, p QuotaEditor) error { return atomicSave(path, p) }
