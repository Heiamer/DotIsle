// Package i18n provides bilingual (zh-CN / en-US) localization for the Go control center,
// synchronized with Assets/Locales/zh-CN.json and Assets/Locales/en-US.json.
package i18n

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
)

const (
	LangZH = "zh-CN"
	LangEN = "en-US"
)

var (
	mu      sync.RWMutex
	current = LangZH
	catalog = map[string]map[string]string{
		LangZH: defaultZH(),
		LangEN: defaultEN(),
	}
)

// NormalizeLanguage maps locale variants to canonical "zh-CN" or "en-US".
func NormalizeLanguage(lang string) string {
	switch strings.ToLower(strings.TrimSpace(lang)) {
	case "en", "en-us", "en_us":
		return LangEN
	default:
		return LangZH
	}
}

// SetLanguage switches the active UI language and returns the normalized code.
func SetLanguage(lang string) string {
	norm := NormalizeLanguage(lang)
	mu.Lock()
	current = norm
	mu.Unlock()
	return norm
}

// Language returns the currently active UI language ("zh-CN" or "en-US").
func Language() string {
	mu.RLock()
	lang := current
	mu.RUnlock()
	return lang
}

// LoadFromDir optionally overrides catalogs from Assets/Locales/{zh-CN,en-US}.json on disk.
func LoadFromDir(localesDir string) error {
	for _, lang := range []string{LangZH, LangEN} {
		path := filepath.Join(localesDir, lang+".json")
		raw, err := os.ReadFile(path)
		if err != nil {
			if os.IsNotExist(err) {
				continue
			}
			return err
		}
		// Strip UTF-8 BOM if present.
		if len(raw) >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF {
			raw = raw[3:]
		}
		var parsed map[string]string
		if err := json.Unmarshal(raw, &parsed); err != nil {
			return fmt.Errorf("parse locale %s: %w", lang, err)
		}
		mu.Lock()
		dst := catalog[lang]
		for k, v := range parsed {
			dst[k] = v
		}
		mu.Unlock()
	}
	return nil
}

// T looks up a localized string for the current language.
func T(key string) string {
	mu.RLock()
	lang := current
	if v, ok := catalog[lang][key]; ok && v != "" {
		mu.RUnlock()
		return v
	}
	if v, ok := catalog[LangZH][key]; ok && v != "" {
		mu.RUnlock()
		return v
	}
	mu.RUnlock()
	return key
}

// Tf formats a localized string for the current language.
func Tf(key string, args ...any) string {
	return fmt.Sprintf(T(key), args...)
}

// Keys returns the built-in catalog copy for a given language (used by parity tests).
func CatalogCopy(lang string) map[string]string {
	norm := NormalizeLanguage(lang)
	mu.RLock()
	defer mu.RUnlock()
	src := catalog[norm]
	out := make(map[string]string, len(src))
	for k, v := range src {
		out[k] = v
	}
	return out
}

func defaultZH() map[string]string {
	return map[string]string{
		"backup.section.title":            "配置备份与重置",
		"backup.section.subtitle":         "导出或导入完整配置，或将所有设置恢复为出厂默认值。",
		"backup.language.title":           "界面语言",
		"backup.language.detail":          "切换控制中心与托盘提示的显示语言。",
		"backup.language.zh_cn":           "简体中文",
		"backup.language.en_us":           "English",
		"backup.export.title":             "导出配置备份",
		"backup.export.detail":            "导出带版本与 SHA-256 校验和的 JSON 备份（自动剥离敏感凭据与密钥）。",
		"backup.export.button":            "导出配置",
		"backup.export.dialog_title":      "导出 DotIsle 配置备份",
		"backup.export.success":           "配置已导出（校验和：%s，已剥离敏感字段：%d）",
		"backup.export.failed":            "导出配置失败：%s",
		"backup.import.title":             "导入配置备份",
		"backup.import.detail":            "校验备份完整性后原子写入配置，并在写入前自动留存本地回滚点。",
		"backup.import.button":            "导入配置",
		"backup.import.dialog_title":      "选择要导入的 DotIsle 配置备份",
		"backup.import.success":           "配置已导入并同步生效（版本：%s）",
		"backup.import.failed":            "导入配置失败：%s（当前配置已完整保留）",
		"backup.reset.title":              "恢复出厂设置",
		"backup.reset.detail":             "将灵动岛与控制中心全部设置恢复为出厂默认值，重置前自动创建本地备份。",
		"backup.reset.button":             "恢复出厂设置",
		"backup.reset.dialog.title":       "确认恢复出厂设置？",
		"backup.reset.dialog.body":        "此操作会将所有外观、布局、提醒与通用偏好恢复为出厂默认值。确认前不会修改任何现有配置，确认后将先留存安全回滚点。",
		"backup.reset.dialog.cancel":      "取消",
		"backup.reset.dialog.confirm":     "确认重置",
		"backup.reset.success":            "已恢复出厂设置并完成同步",
		"backup.reset.failed":             "恢复出厂设置失败：%s",
		"backup.meta.last_exported":       "最近导出：%s · 校验和 %s",
		"backup.meta.last_imported":       "最近导入：%s · 版本 %s",
		"backup.meta.rollback":            "已留存回滚点：%s",
		"backup.meta.idle":                "尚未执行备份或导入操作。",
		"backup.filter.json":              "DotIsle 配置备份 (*.json)",
		"backup.filter.all":               "所有文件 (*.*)",
		"backup.error.empty":              "备份文件为空",
		"backup.error.too_large":          "备份文件超过大小限制（16 MB）",
		"backup.error.invalid_json":       "备份文件不是有效的 JSON 格式",
		"backup.error.root_not_object":    "备份文件根节点必须是 JSON 对象",
		"backup.error.unsupported_schema": "不支持的备份架构版本",
		"backup.error.missing_settings":   "备份文件缺少有效的 settings 配置对象",
		"backup.error.checksum_mismatch":  "备份文件校验和不匹配，可能已被篡改或损坏",
		"backup.error.invalid_field_type": "备份文件包含非法字段类型",
		"backup.error.confirm_required":   "恢复出厂设置需要显式二次确认",
		"backup.error.io_failed":          "读写配置文件失败",
	}
}

func defaultEN() map[string]string {
	return map[string]string{
		"backup.section.title":            "Backup & Reset",
		"backup.section.subtitle":         "Export or import your full configuration, or restore all settings to factory defaults.",
		"backup.language.title":           "Display Language",
		"backup.language.detail":          "Switch the display language for Control Center and tray tooltip.",
		"backup.language.zh_cn":           "Simplified Chinese",
		"backup.language.en_us":           "English",
		"backup.export.title":             "Export Configuration Backup",
		"backup.export.detail":            "Export a versioned JSON backup with SHA-256 checksum (credentials and secrets are stripped automatically).",
		"backup.export.button":            "Export Config",
		"backup.export.dialog_title":      "Export DotIsle Configuration Backup",
		"backup.export.success":           "Configuration exported (checksum: %s, sensitive fields stripped: %d)",
		"backup.export.failed":            "Export failed: %s",
		"backup.import.title":             "Import Configuration Backup",
		"backup.import.detail":            "Validates backup integrity before atomic write and automatically saves a local rollback snapshot.",
		"backup.import.button":            "Import Config",
		"backup.import.dialog_title":      "Select DotIsle Configuration Backup to Import",
		"backup.import.success":           "Configuration imported and synchronized (version: %s)",
		"backup.import.failed":            "Import failed: %s (existing configuration preserved intact)",
		"backup.reset.title":              "Factory Reset",
		"backup.reset.detail":             "Restore all Island and Control Center settings to factory defaults with an automatic pre-reset backup.",
		"backup.reset.button":             "Factory Reset",
		"backup.reset.dialog.title":       "Confirm Factory Reset?",
		"backup.reset.dialog.body":        "This will restore all appearance, layout, reminder, and general preferences to factory defaults. No changes are made until you confirm, and a rollback snapshot is saved first.",
		"backup.reset.dialog.cancel":      "Cancel",
		"backup.reset.dialog.confirm":     "Confirm Reset",
		"backup.reset.success":            "Factory defaults restored and synchronized",
		"backup.reset.failed":             "Factory reset failed: %s",
		"backup.meta.last_exported":       "Last export: %s | Checksum %s",
		"backup.meta.last_imported":       "Last import: %s | Version %s",
		"backup.meta.rollback":            "Rollback snapshot saved: %s",
		"backup.meta.idle":                "No backup or import performed yet.",
		"backup.filter.json":              "DotIsle Config Backup (*.json)",
		"backup.filter.all":               "All Files (*.*)",
		"backup.error.empty":              "Backup file is empty",
		"backup.error.too_large":          "Backup file exceeds maximum size limit (16 MB)",
		"backup.error.invalid_json":       "Backup file is not valid JSON",
		"backup.error.root_not_object":    "Backup root must be a JSON object",
		"backup.error.unsupported_schema": "Unsupported backup schema version",
		"backup.error.missing_settings":   "Backup is missing a valid settings object",
		"backup.error.checksum_mismatch":  "Backup checksum mismatch; file may be corrupted or tampered",
		"backup.error.invalid_field_type": "Backup contains an invalid field type",
		"backup.error.confirm_required":   "Explicit confirmation is required for factory reset",
		"backup.error.io_failed":          "Failed to read or write configuration file",
	}
}
