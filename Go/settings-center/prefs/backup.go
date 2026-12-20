// Configuration backup, export, import (with SHA-256 verification and safe JSON
// parsing), and factory reset for Data/settings.json. Compatible with the
// versioned DotIsle backup envelope (schemaVersion 1) and raw settings.json files.
package prefs

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync/atomic"
	"time"

	"dotisle/settings/i18n"
)

const (
	ConfigBackupSchemaVersion = 1
	ConfigBackupAppName       = "DotIsle"
	maxBackupFileBytes        = 4 * 1024 * 1024
)

var autoBackupSeq atomic.Uint64

var recognizedSettingsKeys = []string{
	"AlwaysOnTop",
	"HideIslandWhenFullscreen",
	"Animation",
	"HoverExpand",
	"ClickAnywhereExpand",
	"HideWhenPaused",
	"dockMode",
	"TaskbarModeEnabled",
	"TaskbarDockAlign",
	"TaskbarPosition",
	"HiddenDisplay",
	"IslandOpacity",
	"CompactWidth",
	"CapsuleCornerRadius",
	"FontSize",
	"IslandMaterial",
	"SettingsTheme",
	"ThemeMode",
	"DesktopWidgets",
	"OverviewWidgets",
	"DesktopWidgetMaterial",
	"WidgetMaterial",
	"DesktopWidgetTheme",
	"WidgetSystemEnabled",
	"AiQuotaMonitor",
	"AiSessionMonitor",
	"ImAggregator",
	"CalendarSync",
	"FileShelf",
	"UnreadInbox",
	"Motion",
	"MusicCustomLayout",
	"ReminderPlugins",
	"WorkflowModules",
	"taskbar",
	"sideDock",
	"idleFallback",
	"multiMonitor",
	"plugins",
	"Translation",
	"CompactTranslation",
	"WordHighlight",
	"ClipboardEnabled",
	"NotificationsEnabled",
	"AutoStart",
	"StartupSignatureEnabled",
	"AutoCheckUpdatesEnabled",
	"ControlCenterStartPage",
	"QuickReminderHotkey",
	"ClipboardHotkey",
	"UpdateChannel",
	"UpdateSource",
	"Language",
}

type BackupEnvelope struct {
	SchemaVersion int            `json:"schemaVersion"`
	App           string         `json:"app"`
	ExportedAt    string         `json:"exportedAt"`
	Kind          string         `json:"kind"`
	Sequence      uint64         `json:"sequence,omitempty"`
	Checksum      string         `json:"checksum"`
	Files         map[string]any `json:"files"`
}

type BackupValidationResult struct {
	Valid             bool
	IsRawSettingsJSON bool
	SchemaVersion     int
	ExportedAt        string
	Kind              string
	Checksum          string
	Files             map[string]any
	Error             string
}

type BackupOperationResult struct {
	Success        bool
	TargetPath     string
	AutoBackupPath string
	RestoredFiles  []string
	Error          string
}

type BackupEntry struct {
	Name       string
	Path       string
	ExportedAt string
	Kind       string
	SizeBytes  int64
}

func BackupDirectoryFor(dataDir string) string {
	return filepath.Join(dataDir, "backups")
}

func SuggestBackupFilename() string {
	return "dotisle-backup-" + time.Now().UTC().Format("20060102-150405") + ".json"
}

func isSafeManagedFilename(name string) bool {
	if name == "" || len(name) > 64 || name == "." || name == ".." {
		return false
	}
	if strings.ContainsAny(name, `/\`) || strings.Contains(name, "..") {
		return false
	}
	if !strings.HasSuffix(name, ".json") {
		return false
	}
	for _, r := range name {
		if !((r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') || r == '_' || r == '-' || r == '.') {
			return false
		}
	}
	return true
}

func hasRecognizedSettingsKey(obj map[string]any) bool {
	for _, key := range recognizedSettingsKeys {
		if _, ok := obj[key]; ok {
			return true
		}
	}
	return false
}

func sha256CompactJSON(v any) (string, error) {
	raw, err := json.Marshal(v)
	if err != nil {
		return "", err
	}
	sum := sha256.Sum256(raw)
	return hex.EncodeToString(sum[:]), nil
}

// ValidateBackupJSON validates a versioned DotIsle backup envelope or a raw
// settings.json payload, rejecting malformed JSON, checksum mismatches, and
// unsafe filenames.
func ValidateBackupJSON(raw []byte) BackupValidationResult {
	var res BackupValidationResult
	if len(raw) == 0 {
		res.Error = "备份文件内容为空"
		return res
	}
	if len(raw) > maxBackupFileBytes {
		res.Error = "备份文件过大"
		return res
	}
	raw = StripUTF8BOM(raw)
	var root map[string]any
	if err := json.Unmarshal(raw, &root); err != nil || root == nil {
		res.Error = "备份文件不是合法的 JSON 对象"
		return res
	}

	_, hasSchema := root["schemaVersion"]
	_, hasFiles := root["files"]
	_, hasApp := root["app"]

	if hasSchema || hasFiles || hasApp {
		verNum, ok := root["schemaVersion"].(float64)
		if !ok {
			res.Error = "备份包缺少有效的 schemaVersion 字段"
			return res
		}
		schemaVer := int(verNum)
		if schemaVer <= 0 || schemaVer > ConfigBackupSchemaVersion {
			res.Error = fmt.Sprintf("不支持的备份包版本：v%d", schemaVer)
			return res
		}
		res.SchemaVersion = schemaVer

		app, ok := root["app"].(string)
		if !ok || app != ConfigBackupAppName {
			res.Error = "备份包来源标识不匹配（预期 DotIsle）"
			return res
		}

		filesMap, ok := root["files"].(map[string]any)
		if !ok {
			res.Error = "备份包缺少 files 配置映射"
			return res
		}
		if _, ok := filesMap["settings.json"].(map[string]any); !ok {
			res.Error = "备份包缺少有效的 settings.json 配置内容"
			return res
		}
		for fname, fval := range filesMap {
			if !isSafeManagedFilename(fname) {
				res.Error = fmt.Sprintf("备份包包含非法文件名：%s", fname)
				return res
			}
			switch fval.(type) {
			case map[string]any, []any, nil:
			default:
				res.Error = fmt.Sprintf("备份包内文件格式无效：%s", fname)
				return res
			}
		}

		checksumStr, ok := root["checksum"].(string)
		if !ok || len(checksumStr) != 64 {
			res.Error = "备份包缺少有效的 SHA-256 校验和"
			return res
		}
		actual, err := sha256CompactJSON(filesMap)
		if err != nil || strings.ToLower(checksumStr) != actual {
			res.Error = "备份包校验和不匹配，文件可能已损坏或被篡改"
			return res
		}
		if s, ok := root["exportedAt"].(string); ok {
			res.ExportedAt = s
		}
		if s, ok := root["kind"].(string); ok && s != "" {
			res.Kind = s
		} else {
			res.Kind = "manual"
		}
		res.Checksum = actual
		res.Files = filesMap
		res.Valid = true
		return res
	}

	if !hasRecognizedSettingsKey(root) {
		res.Error = "JSON 文件不是有效的 DotIsle 备份包或 settings.json"
		return res
	}
	filesMap := map[string]any{"settings.json": root}
	sum, _ := sha256CompactJSON(filesMap)
	res.Valid = true
	res.IsRawSettingsJSON = true
	res.SchemaVersion = 0
	res.Kind = "raw"
	res.Files = filesMap
	res.Checksum = sum
	return res
}

func defaultUpdateSource() string {
	if i18n.DetectSystemLocale() == i18n.LangZhCN {
		return "gitcode"
	}
	return "github"
}

// DefaultIslandSettingsMap returns the factory-default settings.json map aligned
// with Cpp/island-core/src/model.cpp defaults.
func DefaultIslandSettingsMap() map[string]any {
	return map[string]any{
		"AlwaysOnTop":              true,
		"HideIslandWhenFullscreen": true,
		"Animation":                true,
		"HoverExpand":              false,
		"ClickAnywhereExpand":      true,
		"HideWhenPaused":           true,
		"dockMode":                 "Top",
		"TaskbarModeEnabled":       false,
		"IslandOpacity":            100,
		"CompactWidth":             260,
		"CapsuleCornerRadius":      21,
		"FontSize":                 14,
		"IslandMaterial":           "SmokedCrystal",
		"SettingsTheme":            "System",
		"Translation":              true,
		"CompactTranslation":       true,
		"WordHighlight":            true,
		"AutoStart":                false,
		"StartupSignatureEnabled":  true,
		"StartupGreetingEnabled":   true,
		"AutoCheckUpdatesEnabled":  true,
		"UpdateChannel":            "stable",
		"UpdateSource":             defaultUpdateSource(),
		"Language":                 "auto",
		"ControlCenterStartPage":   "overview",
		"WidgetSystemEnabled":      true,
		"NotificationsEnabled":     true,
		"PauseNotifications":       false,
		"VerificationCodeEnabled":  true,
		"DeviceRemindersEnabled":   true,
		"ClipboardEnabled":         true,
		"AiSessionMonitor":         DefaultAiSessionMonitor().ToMap(),
		"ImAggregator":             DefaultImAggregator().ToMap(),
		"CalendarSync":             DefaultCalendarSync().ToConfigMap(),
		"FileShelf":                DefaultFileShelf().ToMap(),
		"UnreadInbox":              DefaultUnreadInbox().ToMap(),
		"multiMonitor":             DefaultMultiMonitor().ToMap(),
		"plugins":                  map[string]any{"enabledOverrides": map[string]any{}},
	}
}

func readJSONFileObject(path string) (map[string]any, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	if len(raw) > maxBackupFileBytes {
		return nil, errors.New("配置文件过大")
	}
	var obj map[string]any
	if err := json.Unmarshal(StripUTF8BOM(raw), &obj); err != nil || obj == nil {
		return nil, errors.New("配置文件不是合法的 JSON 对象")
	}
	return obj, nil
}

// ExportConfigBackup exports <dataDir>/settings.json (and optional managed widget
// files if present) as a checksummed DotIsle backup envelope.
func ExportConfigBackup(dataDir, targetPath string, fallbackSettings map[string]any, kind string) BackupOperationResult {
	var res BackupOperationResult
	if strings.TrimSpace(dataDir) == "" {
		res.Error = "数据目录为空，无法导出配置备份"
		return res
	}
	if strings.TrimSpace(targetPath) == "" {
		res.Error = "未指定导出文件路径"
		return res
	}
	if kind == "" {
		kind = "manual"
	}

	settingsPath := filepath.Join(dataDir, "settings.json")
	settingsObj, err := readJSONFileObject(settingsPath)
	if err != nil {
		if len(fallbackSettings) > 0 {
			settingsObj = fallbackSettings
		} else {
			settingsObj = DefaultIslandSettingsMap()
		}
	}

	files := map[string]any{
		"settings.json": settingsObj,
	}
	for _, optName := range []string{"widgets.json", "desktop_widgets.json"} {
		optPath := filepath.Join(dataDir, optName)
		if raw, err := os.ReadFile(optPath); err == nil && len(raw) > 0 && len(raw) <= maxBackupFileBytes {
			var parsed any
			if json.Unmarshal(StripUTF8BOM(raw), &parsed) == nil {
				files[optName] = parsed
			}
		}
	}

	checksum, err := sha256CompactJSON(files)
	if err != nil {
		res.Error = "计算备份校验和失败：" + err.Error()
		return res
	}
	env := BackupEnvelope{
		SchemaVersion: ConfigBackupSchemaVersion,
		App:           ConfigBackupAppName,
		ExportedAt:    time.Now().UTC().Format(time.RFC3339),
		Kind:          kind,
		Sequence:      autoBackupSeq.Add(1),
		Checksum:      checksum,
		Files:         files,
	}
	if err := atomicSave(targetPath, env); err != nil {
		res.Error = "写入备份文件失败：" + err.Error()
		return res
	}
	res.Success = true
	res.TargetPath = targetPath
	return res
}

func atomicWriteBytes(path string, raw []byte) error {
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".backup-*.tmp")
	if err != nil {
		return err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	if _, err = f.Write(raw); err != nil {
		f.Close()
		return err
	}
	if err = f.Sync(); err != nil {
		f.Close()
		return err
	}
	if err = f.Close(); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

func createAutoBackup(dataDir, prefix string) string {
	dir := BackupDirectoryFor(dataDir)
	seq := autoBackupSeq.Add(1)
	name := fmt.Sprintf("%s-%s-%d.json", prefix, time.Now().UTC().Format("20060102-150405"), seq)
	target := filepath.Join(dir, name)
	settingsPath := filepath.Join(dataDir, "settings.json")
	if _, statErr := os.Stat(settingsPath); statErr == nil {
		if _, parseErr := readJSONFileObject(settingsPath); parseErr != nil {
			// Preserve the exact raw bytes of an existing corrupted settings.json
			// instead of substituting DefaultIslandSettingsMap().
			if raw, readErr := os.ReadFile(settingsPath); readErr == nil {
				if atomicWriteBytes(target, raw) == nil {
					return target
				}
			}
			return ""
		}
	}
	if out := ExportConfigBackup(dataDir, target, nil, prefix); out.Success {
		return target
	}
	return ""
}

// ImportConfigBackup validates sourcePath, writes an automatic pre-import backup,
// and atomically installs settings.json (and any validated managed files) into dataDir.
func ImportConfigBackup(dataDir, sourcePath string) BackupOperationResult {
	var res BackupOperationResult
	if strings.TrimSpace(dataDir) == "" {
		res.Error = "数据目录为空，无法导入配置"
		return res
	}
	if strings.TrimSpace(sourcePath) == "" {
		res.Error = "未指定备份文件路径"
		return res
	}
	raw, err := os.ReadFile(sourcePath)
	if err != nil {
		res.Error = "无法读取备份文件：" + err.Error()
		return res
	}
	val := ValidateBackupJSON(raw)
	if !val.Valid {
		res.Error = val.Error
		return res
	}

	res.AutoBackupPath = createAutoBackup(dataDir, "pre-import")

	if settingsObj, ok := val.Files["settings.json"].(map[string]any); ok {
		MigrateLegacySettingsMap(settingsObj)
	}

	restored := make([]string, 0, len(val.Files))
	for fname, content := range val.Files {
		if !isSafeManagedFilename(fname) || content == nil {
			continue
		}
		dst := filepath.Join(dataDir, fname)
		if err := atomicSave(dst, content); err != nil {
			res.Error = fmt.Sprintf("写入 %s 失败：%v", fname, err)
			return res
		}
		restored = append(restored, fname)
	}
	sort.Strings(restored)
	res.Success = true
	res.TargetPath = filepath.Join(dataDir, "settings.json")
	res.RestoredFiles = restored
	return res
}

// ResetToFactoryDefaults creates an automatic pre-reset backup and atomically
// writes factory-default settings to <dataDir>/settings.json.
func ResetToFactoryDefaults(dataDir string) BackupOperationResult {
	var res BackupOperationResult
	if strings.TrimSpace(dataDir) == "" {
		res.Error = "数据目录为空，无法恢复出厂设置"
		return res
	}
	res.AutoBackupPath = createAutoBackup(dataDir, "pre-reset")
	dst := filepath.Join(dataDir, "settings.json")
	if err := atomicSave(dst, DefaultIslandSettingsMap()); err != nil {
		res.Error = "写入默认配置失败：" + err.Error()
		return res
	}
	res.Success = true
	res.TargetPath = dst
	res.RestoredFiles = []string{"settings.json"}
	return res
}

// ListAutoBackups returns backup files stored under <dataDir>/backups sorted newest first.
func ListAutoBackups(dataDir string) []BackupEntry {
	dir := BackupDirectoryFor(dataDir)
	entries, err := os.ReadDir(dir)
	if err != nil {
		return nil
	}
	out := make([]BackupEntry, 0, len(entries))
	for _, e := range entries {
		if e.IsDir() || !strings.HasSuffix(e.Name(), ".json") {
			continue
		}
		info, err := e.Info()
		if err != nil {
			continue
		}
		out = append(out, BackupEntry{
			Name:       e.Name(),
			Path:       filepath.Join(dir, e.Name()),
			ExportedAt: info.ModTime().UTC().Format(time.RFC3339),
			SizeBytes:  info.Size(),
		})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Name > out[j].Name })
	return out
}
