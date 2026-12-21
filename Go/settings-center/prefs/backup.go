package prefs

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"math"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"time"
)

const (
	BackupSchemaVersion = 1
	BackupAppVersion    = "5.6.2"
	MaxBackupBytes      = 16 * 1024 * 1024
)

// BackupError represents a structured bilingual error returned by backup validation or IO.
type BackupError struct {
	Code      string
	MessageZH string
	MessageEN string
}

func (e *BackupError) Error() string {
	if e == nil {
		return ""
	}
	if e.MessageZH != "" {
		return e.MessageZH
	}
	return e.MessageEN
}

// Localized returns the error message for the given language ("en-US" or "zh-CN").
func (e *BackupError) Localized(lang string) string {
	if e == nil {
		return ""
	}
	if strings.EqualFold(lang, "en-US") || strings.EqualFold(lang, "en") {
		if e.MessageEN != "" {
			return e.MessageEN
		}
	}
	return e.MessageZH
}

// BackupBundle is the versioned, checksummed JSON backup structure.
type BackupBundle struct {
	SchemaVersion int            `json:"schemaVersion"`
	AppVersion    string         `json:"appVersion"`
	ExportedAt    string         `json:"exportedAt"`
	Checksum      string         `json:"checksum"`
	Settings      map[string]any `json:"settings"`
	Preferences   map[string]any `json:"preferences,omitempty"`
}

// ExportResult holds metadata from a successful ExportBackup call.
type ExportResult struct {
	Bundle                 BackupBundle
	JSON                   []byte
	OutputPath             string
	StrippedSensitiveCount int
	StrippedKeys           []string
}

// ImportResult holds metadata from a successful ImportBackup call.
type ImportResult struct {
	SchemaVersion          int
	AppVersion             string
	ExportedAt             string
	Checksum               string
	Language               string
	RollbackPath           string
	StrippedSensitiveCount int
	NormalizedSettings     map[string]any
	Preferences            *Preferences
}

// ResetResult holds metadata from a successful FactoryReset call.
type ResetResult struct {
	RollbackPath    string
	Language        string
	DefaultSettings map[string]any
	Preferences     Preferences
}

// StripUTF8BOM removes a leading UTF-8 BOM (EF BB BF) if present.
func StripUTF8BOM(raw []byte) []byte {
	if len(raw) >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF {
		return raw[3:]
	}
	return raw
}

// DefaultIslandSettingsMap returns the canonical DotIsle 5.6.2 settings defaults,
// strictly aligned with Cpp/island-core/src/model.cpp defaults() and config_backup.cpp.
func DefaultIslandSettingsMap() map[string]any {
	return map[string]any{
		"Language":                            "zh-CN",
		"Animation":                           true,
		"HoverExpand":                         false,
		"AlwaysOnTop":                         true,
		"HideWhenPaused":                      true,
		"ClickAnywhereExpand":                 true,
		"CompactTranslation":                  true,
		"ChineseTwoLine":                      true,
		"AutoCompactWidth":                    true,
		"CompactWidth":                        float64(260),
		"AutoCompactMaxWidth":                 float64(420),
		"PlayerResponseMode":                  "All",
		"IgnoredSources":                      []any{"Browser"},
		"LocalFolders":                        []any{},
		"SelectedSources":                     []any{"Netease", "QQMusic", "Kugou", "Kuwo", "SodaMusic", "Spotify", "AppleMusic", "YouTubeMusic", "PotPlayer", "Foobar2000", "MusicBee", "AIMP", "SaltPlayer", "LXMusic", "MusicFree", "Cider", "YesPlayMusic"},
		"Display":                             "",
		"Floating":                            false,
		"SwipeActivities":                     true,
		"TopFraction":                         0.015,
		"dockMode":                            "Top",
		"dragToSideDock":                      true,
		"sideDock":                            map[string]any{"edge": "Left", "yRatio": 0.45, "expandTrigger": "Click", "coverProgressStyle": "Stroke", "englishRotate90": true},
		"taskbar":                             map[string]any{"autoAvoidIcons": true, "alignMode": "Auto", "positionPct": float64(0), "expandTrigger": "Click", "showPlayerBadge": true, "coverProgressStyle": "Stroke", "noLyricDisplay": map[string]any{"searching": "Title", "instrumental": "Title", "notFound": "Title", "customText": "", "hideSearchingHint": false}},
		"idleFallback":                        map[string]any{"mode": "FallbackChain", "pauseGraceSeconds": float64(15), "sessionDebounceMs": float64(1800), "aiFailureTolerance": float64(2), "allowWheelSwitch": true},
		"TaskbarModeEnabled":                  false,
		"TaskbarAlwaysShow":                   true,
		"TaskbarStyle":                        "Transparent",
		"TaskbarDockAlign":                    "Auto",
		"TaskbarPosition":                     float64(0),
		"TaskbarWidth":                        float64(340),
		"HiddenDisplay":                       "Strip",
		"EdgeHoverRevealEnabled":              false,
		"CapsuleCornerRadius":                 float64(21),
		"AutoStart":                           false,
		"MusicClickOpenApp":                   false,
		"TranslationButton":                   true,
		"TimerMonoDigits":                     true,
		"NotificationClickOpenApp":            true,
		"IslandResidentShowSystem":            false,
		"IslandResidentShowDevices":           false,
		"ReduceMotionEnabled":                 false,
		"ExpandedTextColor":                   "#FFFFFF",
		"ExpandedComponentColor":              "#A9E6CD",
		"IslandColorSource":                   "Content",
		"IslandDynamicSeedColor":              "#A9E6CD",
		"IslandFontFamily":                    "",
		"CoverBackground":                     false,
		"ExpandedMonetEnabled":                true,
		"LyricColorFromCover":                 true,
		"ExpandedCoverOverlay":                false,
		"ClassicCapsuleMaterial":              "SmokedCrystal",
		"IslandMaterial":                      "SmokedCrystal",
		"MiniMaterial":                        "SmokedCrystal",
		"MiniExpandedMaterial":                "SmokedCrystal",
		"PopupMaterial":                       "SmokedCrystal",
		"AcrylicCardFrost":                    float64(40),
		"AcrylicCardOpacity":                  float64(60),
		"AcrylicCapsuleFrost":                 float64(40),
		"AcrylicCapsuleOpacity":               float64(0),
		"MusicGlowEnabled":                    false,
		"TimerGlowEnabled":                    false,
		"UpdateGlowEnabled":                   false,
		"MusicGlowMode":                       "Breath",
		"MusicLyricGlow":                      true,
		"MailExtensionEnabled":                true,
		"WidgetSystemEnabled":                 true,
		"WeatherAlertsEnabled":                true,
		"WeatherCity":                         "",
		"StartupSignatureEnabled":             true,
		"StartupGreetingEnabled":              true,
		"HiddenEdgeStripEnabled":              true,
		"DynamicColorHighContrast":            false,
		"AcrylicAdjustTarget":                 "Card",
		"NeteaseCdpPort":                      "9223",
		"GestureTutorialSeen":                 false,
		"GesturePracticeSeen":                 false,
		"AutoCheckUpdatesEnabled":             false,
		"UpdateChannel":                       "stable",
		"UpdateSource":                        "gitcode",
		"WeChatTaskbarWarningAccepted":        false,
		"LocalFoldersConfigured":              false,
		"ReminderPlugins":                     map[string]any{"hydration": map[string]any{"enabled": false, "minutes": float64(60), "goalMl": float64(2000), "dailyGoalMl": float64(2000), "servingMl": float64(250)}, "sedentary": map[string]any{"enabled": false, "minutes": float64(45)}},
		"AiQuotaMonitor":                      map[string]any{"enabled": false, "codex": false, "claude": false, "antigravity": false, "cursor": false, "codexQuestions": false, "fiveHour": float64(20), "weekly": float64(10), "relayCurrency": "USD"},
		"AiQuotaSources":                      []any{},
		"DesktopWidgets":                      []any{},
		"WeChatMessageHintsEnabled":           true,
		"WeComMessageHintsEnabled":            true,
		"FeishuMessageHintsEnabled":           true,
		"DingTalkMessageHintsEnabled":         true,
		"AppEntryRemindersEnabled":            false,
		"AppUsageRemindersEnabled":            false,
		"IslandSizeMode":                      "Classic",
		"IslandModuleOrder":                   nil,
		"VerificationCodeEnabled":             true,
		"TransportTheme":                      "Layered",
		"MusicExpandedLayout":                 "Console",
		"ProgressBarStyle":                    "Normal",
		"ProgressBarThumb":                    "Pill",
		"ProgressBarThumbEnabled":             false,
		"ProgressBarThumbSpin":                false,
		"Translation":                         true,
		"WordHighlight":                       true,
		"LyricProgressColor":                  "#DDF6FF",
		"FontSize":                            float64(14),
		"HideIslandWhenFullscreen":            true,
		"IslandKeepVisibleEnabled":            false,
		"IslandResidentShowTime":              true,
		"IslandOpacity":                       float64(100),
		"CenterX":                             0.5,
		"ProgressBarGlow":                     true,
		"BrowserMediaEnabled":                 false,
		"OnlineSongInfo":                      true,
		"OffsetMilliseconds":                  float64(0),
		"TodoIslandEnabled":                   true,
		"TodoRemindersEnabled":                true,
		"TodoDefaultColor":                    "#F3D79B",
		"QuickReminderHotkey":                 "",
		"FocusPauseOnLock":                    false,
		"FocusCountUp":                        false,
		"SettingsTheme":                       "System",
		"ControlCenterStartPage":              "overview",
		"SettingsLightAccentColor":            "#2563EB",
		"SettingsDarkAccentColor":             "#6EA8FF",
		"ControlCenterMonetEnabled":           true,
		"ControlCenterDynamicColorEnabled":    false,
		"ControlCenterColorSource":            "Content",
		"ControlCenterCustomColor":            "#9ABFE8",
		"NotificationsEnabled":                true,
		"PauseNotifications":                  false,
		"DeviceRemindersEnabled":              true,
		"DeviceDisconnectRemindersEnabled":    true,
		"HeadphoneConnectionRemindersEnabled": true,
		"SpeakerConnectionRemindersEnabled":   true,
		"GamepadConnectionRemindersEnabled":   true,
		"MouseConnectionRemindersEnabled":     false,
		"KeyboardConnectionRemindersEnabled":  false,
		"NotificationHistoryEnabled":          true,
		"NotificationHistoryDays":             float64(7),
		"NotificationWhitelistEnabled":        false,
		"NotificationBlacklistEnabled":        false,
		"NotificationAllowedApps":             []any{"QQNT", "QQ"},
		"NotificationBlockedApps":             []any{},
		"IslandTopGap":                        float64(3),
		"IslandDualSatellite":                 true,
		"Motion":                              map[string]any{"Radius": float64(30), "Duration": float64(480), "CollapseDuration": float64(440), "Spring": map[string]any{"Stiffness": float64(380), "Damping": float64(28), "Mass": 0.8}},
		"SystemStateHintPlacement":            "Island",
		"SystemStateHintsEnabled":             true,
		"CapsLockHintEnabled":                 true,
		"NumLockHintEnabled":                  true,
		"MicrophoneMuteHintEnabled":           true,
		"TouchpadHintEnabled":                 true,
		"WorkflowModules": []any{
			map[string]any{"id": "builtin-thinking", "name": "整理思路", "minutes": float64(5), "kind": float64(0)},
			map[string]any{"id": "builtin-focus", "name": "专注", "minutes": float64(25), "kind": float64(1)},
			map[string]any{"id": "builtin-rest", "name": "休息", "minutes": float64(5), "kind": float64(2)},
			map[string]any{"id": "builtin-review", "name": "复盘", "minutes": float64(10), "kind": float64(3)},
			map[string]any{"id": "builtin-move", "name": "活动一下", "minutes": float64(3), "kind": float64(4)},
			map[string]any{"id": "builtin-custom", "name": "自定义", "minutes": float64(10), "kind": float64(5)},
		},
	}
}

var sensitiveKeyPatterns = []string{
	"token", "apikey", "api_key", "secret", "password", "passwd",
	"cookie", "credential", "authorization", "bearer", "dpapi",
	"encrypted", "privatekey", "private_key", "sessionkey", "session_key",
	"accesskey", "access_key", "csrf", "authkey", "auth_key", "authheader",
	"auth_header", "oauth", "passphrase", "clientsecret", "client_secret",
}

// IsSensitiveKeyName reports whether a JSON object key represents credentials or secrets.
func IsSensitiveKeyName(key string) bool {
	lower := strings.ToLower(key)
	for _, pat := range sensitiveKeyPatterns {
		if strings.Contains(lower, pat) {
			return true
		}
	}
	return lower == "auth" || lower == "key" || lower == "keys"
}

// IsSensitiveValueString reports whether a string value looks like a DPAPI blob or credential token.
func IsSensitiveValueString(val string) bool {
	if len(val) < 6 {
		return false
	}
	lower := strings.ToLower(val)
	if strings.HasPrefix(lower, "dpapi:") ||
		strings.HasPrefix(lower, "bearer ") ||
		strings.HasPrefix(val, "AQAAANCMnd8BFdERjHoAwE/Cl+s") ||
		strings.HasPrefix(val, "sk-") ||
		strings.HasPrefix(val, "ghp_") ||
		strings.HasPrefix(val, "gho_") ||
		strings.HasPrefix(val, "ghu_") ||
		strings.HasPrefix(val, "github_pat_") ||
		strings.HasPrefix(val, "xoxb-") ||
		strings.HasPrefix(val, "xoxp-") {
		return true
	}
	return false
}

// StripSensitiveFields recursively removes sensitive keys and DPAPI/token values from a JSON tree.
func StripSensitiveFields(v any, prefix string, strippedKeys *[]string) (any, int) {
	switch node := v.(type) {
	case map[string]any:
		out := make(map[string]any, len(node))
		count := 0
		for k, child := range node {
			fullPath := k
			if prefix != "" {
				fullPath = prefix + "." + k
			}
			valSensitive := false
			if s, ok := child.(string); ok && IsSensitiveValueString(s) {
				valSensitive = true
			}
			if IsSensitiveKeyName(k) || valSensitive {
				if strippedKeys != nil {
					*strippedKeys = append(*strippedKeys, fullPath)
				}
				count++
				continue
			}
			cleaned, sub := StripSensitiveFields(child, fullPath, strippedKeys)
			out[k] = cleaned
			count += sub
		}
		return out, count
	case []any:
		out := make([]any, len(node))
		count := 0
		for i, elem := range node {
			cleaned, sub := StripSensitiveFields(elem, fmt.Sprintf("%s[%d]", prefix, i), strippedKeys)
			out[i] = cleaned
			count += sub
		}
		return out, count
	default:
		return v, 0
	}
}

// SerializeCanonicalJSON encodes a JSON value with lexicographically sorted keys and no whitespace,
// matching Cpp/island-core/src/config_backup.cpp byte-for-byte.
func SerializeCanonicalJSON(v any) ([]byte, error) {
	var buf bytes.Buffer
	if err := writeCanonicalJSON(&buf, v); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

func writeCanonicalJSON(buf *bytes.Buffer, v any) error {
	switch val := v.(type) {
	case nil:
		buf.WriteString("null")
	case bool:
		if val {
			buf.WriteString("true")
		} else {
			buf.WriteString("false")
		}
	case float64:
		if math.IsNaN(val) || math.IsInf(val, 0) {
			buf.WriteString("null")
			return nil
		}
		if val == 0 {
			buf.WriteByte('0')
			return nil
		}
		if val == math.Trunc(val) && math.Abs(val) < 9007199254740992 {
			buf.WriteString(strconv.FormatInt(int64(val), 10))
			return nil
		}
		buf.WriteString(strconv.FormatFloat(val, 'g', -1, 64))
	case int:
		buf.WriteString(strconv.Itoa(val))
	case int64:
		buf.WriteString(strconv.FormatInt(val, 10))
	case uint32:
		buf.WriteString(strconv.FormatUint(uint64(val), 10))
	case string:
		writeJSONString(buf, val)
	case []any:
		buf.WriteByte('[')
		for i, elem := range val {
			if i > 0 {
				buf.WriteByte(',')
			}
			if err := writeCanonicalJSON(buf, elem); err != nil {
				return err
			}
		}
		buf.WriteByte(']')
	case map[string]any:
		keys := make([]string, 0, len(val))
		for k := range val {
			keys = append(keys, k)
		}
		sort.Strings(keys)
		buf.WriteByte('{')
		for i, k := range keys {
			if i > 0 {
				buf.WriteByte(',')
			}
			writeJSONString(buf, k)
			buf.WriteByte(':')
			if err := writeCanonicalJSON(buf, val[k]); err != nil {
				return err
			}
		}
		buf.WriteByte('}')
	default:
		raw, err := json.Marshal(val)
		if err != nil {
			return err
		}
		var generic any
		if err := json.Unmarshal(raw, &generic); err != nil {
			return err
		}
		return writeCanonicalJSON(buf, generic)
	}
	return nil
}

func writeJSONString(buf *bytes.Buffer, s string) {
	buf.WriteByte('"')
	for i := 0; i < len(s); i++ {
		ch := s[i]
		switch ch {
		case '"':
			buf.WriteString(`\"`)
		case '\\':
			buf.WriteString(`\\`)
		case '\b':
			buf.WriteString(`\b`)
		case '\f':
			buf.WriteString(`\f`)
		case '\n':
			buf.WriteString(`\n`)
		case '\r':
			buf.WriteString(`\r`)
		case '\t':
			buf.WriteString(`\t`)
		default:
			if ch < 0x20 {
				fmt.Fprintf(buf, `\u%04x`, ch)
			} else {
				buf.WriteByte(ch)
			}
		}
	}
	buf.WriteByte('"')
}

// ComputePayloadChecksum computes the lowercase 64-char SHA-256 hex digest of the canonical payload.
func ComputePayloadChecksum(settings map[string]any, preferences map[string]any) (string, error) {
	payload := map[string]any{"settings": settings}
	if preferences != nil {
		payload["preferences"] = preferences
	}
	canonical, err := SerializeCanonicalJSON(payload)
	if err != nil {
		return "", err
	}
	sum := sha256.Sum256(canonical)
	return hex.EncodeToString(sum[:]), nil
}

func normalizeLanguageCode(lang string) string {
	switch strings.ToLower(strings.TrimSpace(lang)) {
	case "en", "en-us", "en_us":
		return "en-US"
	default:
		return "zh-CN"
	}
}

func jsonTypeTag(v any) string {
	switch v.(type) {
	case nil:
		return "null"
	case bool:
		return "bool"
	case float64, int, int64, uint32:
		return "number"
	case string:
		return "string"
	case []any:
		return "array"
	case map[string]any:
		return "object"
	default:
		return "other"
	}
}

func toFloat64(v any, fallback float64) float64 {
	switch n := v.(type) {
	case float64:
		if !math.IsNaN(n) && !math.IsInf(n, 0) {
			return n
		}
	case int:
		return float64(n)
	case int64:
		return float64(n)
	}
	return fallback
}

// NormalizeIslandSettings merges partial/legacy settings onto DefaultIslandSettingsMap() and clamps bounds.
func NormalizeIslandSettings(input map[string]any) map[string]any {
	dst := DefaultIslandSettingsMap()
	for k, v := range input {
		if defVal, exists := dst[k]; exists {
			if k == "IslandModuleOrder" && (v == nil || jsonTypeTag(v) == "array") {
				dst[k] = v
				continue
			}
			if jsonTypeTag(defVal) != jsonTypeTag(v) {
				continue
			}
		}
		dst[k] = v
	}

	clampNum := func(key string, lo, hi, fallback float64) {
		val := clamp(toFloat64(dst[key], fallback), lo, hi)
		dst[key] = val
	}
	clampNum("CompactWidth", 180, 420, 260)
	clampNum("AutoCompactMaxWidth", 260, 600, 420)
	clampNum("FontSize", 10, 28, 14)
	clampNum("IslandOpacity", 20, 100, 100)
	clampNum("TopFraction", 0, 0.95, 0.015)
	clampNum("CenterX", 0.05, 0.95, 0.5)
	clampNum("TaskbarPosition", 0, 100, 0)
	clampNum("TaskbarWidth", 220, 640, 340)
	clampNum("OffsetMilliseconds", -10000, 10000, 0)
	clampNum("NotificationHistoryDays", 1, 30, 7)

	r := toFloat64(dst["CapsuleCornerRadius"], 21)
	if r <= 0 {
		dst["CapsuleCornerRadius"] = float64(21)
	} else {
		dst["CapsuleCornerRadius"] = clamp(r, 8, 32)
	}

	if lang, ok := dst["Language"].(string); ok {
		dst["Language"] = normalizeLanguageCode(lang)
	} else {
		dst["Language"] = "zh-CN"
	}
	if style, _ := dst["TaskbarStyle"].(string); style != "Transparent" && style != "Pill" {
		dst["TaskbarStyle"] = "Transparent"
	}
	if align, _ := dst["TaskbarDockAlign"].(string); align != "Free" && align != "Auto" && align != "Left" && align != "Right" {
		dst["TaskbarDockAlign"] = "Auto"
	}
	if hidden, _ := dst["HiddenDisplay"].(string); hidden != "None" && hidden != "Strip" && hidden != "Mini" {
		dst["HiddenDisplay"] = "Strip"
	}
	if theme, _ := dst["SettingsTheme"].(string); theme != "System" && theme != "Light" && theme != "Dark" {
		dst["SettingsTheme"] = "System"
	}

	cleaned, _ := StripSensitiveFields(dst, "", nil)
	return cleaned.(map[string]any)
}

func atomicWriteRaw(path string, data []byte) error {
	if len(data) > MaxBackupBytes {
		return &BackupError{
			Code:      "FILE_TOO_LARGE",
			MessageZH: "写入数据超过 16 MB 上限",
			MessageEN: "Payload exceeds 16 MB limit",
		}
	}
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(dir, ".dotisle-backup-*.tmp")
	if err != nil {
		return err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	if _, err := f.Write(data); err != nil {
		_ = f.Close()
		return err
	}
	if err := f.Sync(); err != nil {
		_ = f.Close()
		return err
	}
	if err := f.Close(); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

func marshalPrettyNoEscape(v any) ([]byte, error) {
	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	enc.SetEscapeHTML(false)
	enc.SetIndent("", "  ")
	if err := enc.Encode(v); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

func parseStrictJSONObject(raw []byte) (map[string]any, error) {
	trimmed := bytes.TrimSpace(StripUTF8BOM(raw))
	if len(trimmed) == 0 {
		return nil, &BackupError{Code: "EMPTY_BACKUP", MessageZH: "备份文件为空", MessageEN: "Backup file is empty"}
	}
	var root any
	dec := json.NewDecoder(bytes.NewReader(trimmed))
	if err := dec.Decode(&root); err != nil {
		return nil, &BackupError{Code: "INVALID_JSON", MessageZH: "备份文件 JSON 语法无效或已截断", MessageEN: "Backup file is malformed or truncated JSON"}
	}
	var trailing any
	if err := dec.Decode(&trailing); err != io.EOF {
		return nil, &BackupError{Code: "INVALID_JSON", MessageZH: "备份文件包含多余的尾部字符", MessageEN: "Backup file contains trailing garbage"}
	}
	obj, ok := root.(map[string]any)
	if !ok {
		return nil, &BackupError{Code: "ROOT_NOT_OBJECT", MessageZH: "备份文件根节点必须是 JSON 对象", MessageEN: "Backup root must be a JSON object"}
	}
	return obj, nil
}

func randomHexBytes(n int) string {
	b := make([]byte, n)
	_, _ = rand.Read(b)
	return hex.EncodeToString(b)
}

func createRollbackSnapshot(dataDir string) string {
	settingsPath := filepath.Join(dataDir, "settings.json")
	raw, err := os.ReadFile(settingsPath)
	if err != nil {
		return ""
	}
	backupDir := filepath.Join(dataDir, "backups")
	stamp := time.Now().UTC().Format("20060102-150405") + "-" + randomHexBytes(3)
	if parsed, err := parseStrictJSONObject(raw); err == nil {
		dest := filepath.Join(backupDir, "auto-backup-"+stamp+".json")
		if res, err := ExportBackup(dataDir, dest, parsed); err == nil {
			return res.OutputPath
		}
		return ""
	}
	// Existing settings.json is corrupted: preserve exact raw bytes untouched.
	dest := filepath.Join(backupDir, "corrupted-settings-"+stamp+".json")
	if err := atomicWriteRaw(dest, raw); err == nil {
		return dest
	}
	return ""
}

// ExportBackup creates a sanitized, checksummed backup bundle from dataDir (or settingsOverride)
// and atomically writes it to destPath when destPath != "".
func ExportBackup(dataDir, destPath string, settingsOverride map[string]any) (*ExportResult, error) {
	var settingsMap map[string]any
	if settingsOverride != nil {
		settingsMap = settingsOverride
	} else {
		settingsPath := filepath.Join(dataDir, "settings.json")
		if raw, err := os.ReadFile(settingsPath); err == nil {
			parsed, perr := parseStrictJSONObject(raw)
			if perr != nil {
				return nil, &BackupError{
					Code:      "CORRUPTED_SOURCE_SETTINGS",
					MessageZH: "当前 settings.json 已损坏，拒绝导出以免生成无效备份",
					MessageEN: "Current settings.json is corrupted; export aborted",
				}
			}
			settingsMap = parsed
		} else if os.IsNotExist(err) {
			settingsMap = DefaultIslandSettingsMap()
		} else {
			return nil, &BackupError{Code: "IO_READ_FAILED", MessageZH: "读取 settings.json 失败", MessageEN: "Failed to read settings.json"}
		}
	}

	var prefsMap map[string]any
	if dataDir != "" {
		prefsPath := filepath.Join(dataDir, "preferences.json")
		if rawPrefs, err := os.ReadFile(prefsPath); err == nil {
			if parsedPrefs, perr := parseStrictJSONObject(rawPrefs); perr == nil {
				prefsMap = parsedPrefs
			}
		}
	}

	var strippedKeys []string
	cleanedSettingsAny, strippedCount := StripSensitiveFields(settingsMap, "settings", &strippedKeys)
	cleanedSettings := cleanedSettingsAny.(map[string]any)
	var cleanedPrefs map[string]any
	if prefsMap != nil {
		cpAny, pCount := StripSensitiveFields(prefsMap, "preferences", &strippedKeys)
		cleanedPrefs = cpAny.(map[string]any)
		strippedCount += pCount
	}

	checksum, err := ComputePayloadChecksum(cleanedSettings, cleanedPrefs)
	if err != nil {
		return nil, &BackupError{Code: "CHECKSUM_FAILED", MessageZH: "计算备份校验和失败", MessageEN: "Failed to compute backup checksum"}
	}

	bundle := BackupBundle{
		SchemaVersion: BackupSchemaVersion,
		AppVersion:    BackupAppVersion,
		ExportedAt:    time.Now().UTC().Format(time.RFC3339),
		Checksum:      checksum,
		Settings:      cleanedSettings,
		Preferences:   cleanedPrefs,
	}

	pretty, err := marshalPrettyNoEscape(bundle)
	if err != nil {
		return nil, &BackupError{Code: "SERIALIZE_FAILED", MessageZH: "序列化备份 JSON 失败", MessageEN: "Failed to serialize backup JSON"}
	}

	if destPath != "" {
		if err := atomicWriteRaw(destPath, pretty); err != nil {
			return nil, &BackupError{Code: "IO_WRITE_FAILED", MessageZH: "写入备份文件失败：" + err.Error(), MessageEN: "Failed to write backup file: " + err.Error()}
		}
	}

	return &ExportResult{
		Bundle:                 bundle,
		JSON:                   pretty,
		OutputPath:             destPath,
		StrippedSensitiveCount: strippedCount,
		StrippedKeys:           strippedKeys,
	}, nil
}

// ValidateBackupBytes strictly validates a backup JSON byte slice (UTF-8 BOM compatible).
func ValidateBackupBytes(raw []byte) (*BackupBundle, *BackupError) {
	if len(raw) == 0 {
		return nil, &BackupError{Code: "EMPTY_BACKUP", MessageZH: "备份文件为空", MessageEN: "Backup file is empty"}
	}
	if len(raw) > MaxBackupBytes {
		return nil, &BackupError{Code: "BACKUP_TOO_LARGE", MessageZH: "备份文件超过 16 MB 上限", MessageEN: "Backup file exceeds 16 MB limit"}
	}

	obj, err := parseStrictJSONObject(raw)
	if err != nil {
		if be, ok := err.(*BackupError); ok {
			return nil, be
		}
		return nil, &BackupError{Code: "INVALID_JSON", MessageZH: "备份文件 JSON 无效", MessageEN: "Invalid backup JSON"}
	}

	svVal, ok := obj["schemaVersion"].(float64)
	if !ok || math.IsNaN(svVal) || math.IsInf(svVal, 0) || svVal != math.Trunc(svVal) || svVal < 1 {
		return nil, &BackupError{Code: "INVALID_SCHEMA_VERSION", MessageZH: "备份文件缺少有效的正整数 schemaVersion", MessageEN: "Backup is missing a valid positive integer schemaVersion"}
	}
	schemaVer := int(svVal)
	if schemaVer > BackupSchemaVersion {
		return nil, &BackupError{Code: "UNSUPPORTED_SCHEMA_VERSION", MessageZH: "备份文件版本高于当前程序支持的版本，拒绝导入", MessageEN: "Backup schema version is newer than supported by this version"}
	}

	appVer, ok := obj["appVersion"].(string)
	if !ok || appVer == "" {
		return nil, &BackupError{Code: "INVALID_APP_VERSION", MessageZH: "备份文件缺少有效的 appVersion", MessageEN: "Backup is missing a valid appVersion"}
	}
	exportedAt, ok := obj["exportedAt"].(string)
	if !ok || exportedAt == "" {
		return nil, &BackupError{Code: "INVALID_EXPORTED_AT", MessageZH: "备份文件缺少有效的 exportedAt 时间戳", MessageEN: "Backup is missing a valid exportedAt timestamp"}
	}

	settingsRaw, ok := obj["settings"].(map[string]any)
	if !ok {
		return nil, &BackupError{Code: "MISSING_SETTINGS", MessageZH: "备份文件缺少有效的 settings 对象", MessageEN: "Backup is missing a valid settings object"}
	}

	defs := DefaultIslandSettingsMap()
	for k, v := range settingsRaw {
		defVal, exists := defs[k]
		if !exists {
			continue
		}
		if k == "IslandModuleOrder" && (v == nil || jsonTypeTag(v) == "array") {
			continue
		}
		if jsonTypeTag(defVal) != jsonTypeTag(v) {
			return nil, &BackupError{
				Code:      "INVALID_FIELD_TYPE",
				MessageZH: fmt.Sprintf("备份文件字段 %s 类型非法", k),
				MessageEN: fmt.Sprintf("Backup field %s has an invalid type", k),
			}
		}
	}

	var prefsRaw map[string]any
	if pv, exists := obj["preferences"]; exists && pv != nil {
		pm, ok := pv.(map[string]any)
		if !ok {
			return nil, &BackupError{Code: "INVALID_PREFERENCES", MessageZH: "备份文件 preferences 字段必须是 JSON 对象", MessageEN: "Backup preferences must be a JSON object"}
		}
		prefsRaw = pm
	}

	checksumStr, ok := obj["checksum"].(string)
	if !ok || len(checksumStr) != 64 {
		return nil, &BackupError{Code: "INVALID_CHECKSUM", MessageZH: "备份文件缺少有效的 SHA-256 校验和", MessageEN: "Backup is missing a valid SHA-256 checksum"}
	}
	expectedChecksum, err := ComputePayloadChecksum(settingsRaw, prefsRaw)
	if err != nil || strings.ToLower(checksumStr) != expectedChecksum {
		return nil, &BackupError{Code: "CHECKSUM_MISMATCH", MessageZH: "备份文件校验和不匹配，文件可能已损坏或被篡改", MessageEN: "Backup checksum mismatch; file may be corrupted or tampered"}
	}

	return &BackupBundle{
		SchemaVersion: schemaVer,
		AppVersion:    appVer,
		ExportedAt:    exportedAt,
		Checksum:      expectedChecksum,
		Settings:      settingsRaw,
		Preferences:   prefsRaw,
	}, nil
}

// ImportBackupBytes strictly validates raw backup bytes, creates a rollback snapshot if existing
// settings.json is valid, and atomically writes normalized settings.json (and preferences.json if present).
// On any validation error, existing files are guaranteed untouched byte-for-byte.
func ImportBackupBytes(dataDir string, raw []byte) (*ImportResult, error) {
	bundle, verr := ValidateBackupBytes(raw)
	if verr != nil {
		return nil, verr
	}
	if dataDir == "" {
		return nil, &BackupError{Code: "INVALID_DATA_DIR", MessageZH: "数据目录路径为空", MessageEN: "Data directory path is empty"}
	}

	cleanedSettingsAny, stripped := StripSensitiveFields(bundle.Settings, "settings", nil)
	normalized := NormalizeIslandSettings(cleanedSettingsAny.(map[string]any))

	var cleanedPrefsBytes []byte
	var importedPrefs *Preferences
	if bundle.Preferences != nil {
		cpAny, pStripped := StripSensitiveFields(bundle.Preferences, "preferences", nil)
		stripped += pStripped
		rawP, err := marshalPrettyNoEscape(cpAny)
		if err != nil {
			return nil, &BackupError{Code: "INVALID_PREFERENCES", MessageZH: "preferences 序列化失败", MessageEN: "Failed to serialize preferences"}
		}
		p := Default()
		if err := json.Unmarshal(rawP, &p); err != nil {
			return nil, &BackupError{Code: "INVALID_PREFERENCES", MessageZH: "preferences 格式非法", MessageEN: "Invalid preferences format"}
		}
		if p.Schema == 0 {
			p.Schema = 3
		}
		importedPrefs = &p
		cleanedPrefsBytes, err = marshalPrettyNoEscape(&p)
		if err != nil {
			return nil, &BackupError{Code: "IO_WRITE_FAILED", MessageZH: "序列化 preferences 失败", MessageEN: "Failed to serialize preferences"}
		}
	}

	rollbackPath := createRollbackSnapshot(dataDir)

	settingsBytes, err := marshalPrettyNoEscape(normalized)
	if err != nil {
		return nil, &BackupError{Code: "SERIALIZE_FAILED", MessageZH: "序列化 settings.json 失败", MessageEN: "Failed to serialize settings.json"}
	}
	if err := atomicWriteRaw(filepath.Join(dataDir, "settings.json"), settingsBytes); err != nil {
		return nil, &BackupError{Code: "IO_WRITE_FAILED", MessageZH: "写入 settings.json 失败：" + err.Error(), MessageEN: "Failed to write settings.json: " + err.Error()}
	}
	if cleanedPrefsBytes != nil {
		if err := atomicWriteRaw(filepath.Join(dataDir, "preferences.json"), cleanedPrefsBytes); err != nil {
			return nil, &BackupError{Code: "IO_WRITE_FAILED", MessageZH: "写入 preferences.json 失败：" + err.Error(), MessageEN: "Failed to write preferences.json: " + err.Error()}
		}
	}

	lang, _ := normalized["Language"].(string)
	if lang == "" {
		lang = "zh-CN"
	}

	return &ImportResult{
		SchemaVersion:          bundle.SchemaVersion,
		AppVersion:             bundle.AppVersion,
		ExportedAt:             bundle.ExportedAt,
		Checksum:               bundle.Checksum,
		Language:               lang,
		RollbackPath:           rollbackPath,
		StrippedSensitiveCount: stripped,
		NormalizedSettings:     normalized,
		Preferences:            importedPrefs,
	}, nil
}

// ImportBackup reads srcPath and executes ImportBackupBytes transactionally.
func ImportBackup(dataDir, srcPath string) (*ImportResult, error) {
	info, err := os.Stat(srcPath)
	if err != nil {
		return nil, &BackupError{Code: "FILE_NOT_FOUND", MessageZH: "找不到指定的备份文件", MessageEN: "Backup file not found"}
	}
	if info.Size() > MaxBackupBytes {
		return nil, &BackupError{Code: "BACKUP_TOO_LARGE", MessageZH: "备份文件超过 16 MB 上限", MessageEN: "Backup file exceeds 16 MB limit"}
	}
	raw, err := os.ReadFile(srcPath)
	if err != nil {
		return nil, &BackupError{Code: "IO_READ_FAILED", MessageZH: "读取备份文件失败", MessageEN: "Failed to read backup file"}
	}
	return ImportBackupBytes(dataDir, raw)
}

// FactoryReset atomically restores canonical defaults for both settings.json and preferences.json.
// Requires confirmed == true; returns an error without modifying any files if confirmed == false.
func FactoryReset(dataDir string, confirmed bool) (*ResetResult, error) {
	if !confirmed {
		return nil, &BackupError{
			Code:      "CONFIRMATION_REQUIRED",
			MessageZH: "恢复出厂设置需要二次确认，当前配置未作任何修改",
			MessageEN: "Explicit confirmation is required before factory reset",
		}
	}
	if dataDir == "" {
		return nil, &BackupError{Code: "INVALID_DATA_DIR", MessageZH: "数据目录路径为空", MessageEN: "Data directory path is empty"}
	}

	rollbackPath := createRollbackSnapshot(dataDir)
	defaults := DefaultIslandSettingsMap()
	settingsBytes, err := marshalPrettyNoEscape(defaults)
	if err != nil {
		return nil, &BackupError{Code: "SERIALIZE_FAILED", MessageZH: "序列化默认配置失败", MessageEN: "Failed to serialize default settings"}
	}
	if err := atomicWriteRaw(filepath.Join(dataDir, "settings.json"), settingsBytes); err != nil {
		return nil, &BackupError{Code: "IO_WRITE_FAILED", MessageZH: "写入默认 settings.json 失败：" + err.Error(), MessageEN: "Failed to write default settings.json: " + err.Error()}
	}

	defPrefs := Default()
	if err := Save(filepath.Join(dataDir, "preferences.json"), &defPrefs); err != nil {
		return nil, &BackupError{Code: "IO_WRITE_FAILED", MessageZH: "写入默认 preferences.json 失败：" + err.Error(), MessageEN: "Failed to write default preferences.json: " + err.Error()}
	}

	return &ResetResult{
		RollbackPath:    rollbackPath,
		Language:        "zh-CN",
		DefaultSettings: defaults,
		Preferences:     defPrefs,
	}, nil
}
