package prefs

import (
	"bytes"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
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
	MigrationSchemaVersion       = 1
	MigrationAppVersion          = "5.6.3"
	MaxBackupBytes               = 16 * 1024 * 1024
	MaxSingleClipboardImageBytes = 2 * 1024 * 1024
	MaxTotalClipboardImagesBytes = 6 * 1024 * 1024
	MaxClipboardImagesCount      = 64
	MigrationJournalFileName     = ".dotisle-migration-journal.json"
	MigrationStagingDirName      = ".dotisle-migration-staging"
	MigrationBackupDirName       = ".dotisle-migration-backup"
)

type ExportBackupOptions struct {
	IncludeClipboard       bool
	IncludeClipboardImages bool
	MaxSingleImageBytes    int
	MaxTotalImageBytes     int
}

type StrippedCategorySummary struct {
	Category string `json:"category"`
	LabelZh  string `json:"labelZh"`
	Count    int    `json:"count"`
}

type CredentialHint struct {
	ID         string `json:"id"`
	TitleZh    string `json:"titleZh"`
	LocationZh string `json:"locationZh"`
	ReasonZh   string `json:"reasonZh"`
}

type MigrationRecoveryResult struct {
	Recovered             bool
	HadPendingTransaction bool
	RestoredFiles         []string
	RemovedPartialFiles   []string
	MessageZh             string
}

type BackupPreview struct {
	Path                   string
	SchemaVersion          int
	AppVersion             string
	ExportedAt             string
	Checksum               string
	IncludesClipboard      bool
	ClipboardEntryCount    int
	ClipboardImageCount    int
	StrippedSensitiveCount int
	StrippedCategories     []StrippedCategorySummary
	ReenterCredentials     []CredentialHint
}

type MigrationExportResult struct {
	JSON                   []byte
	OutputPath             string
	Checksum               string
	StrippedSensitiveCount int
	StrippedKeys           []string
	StrippedCategories     []StrippedCategorySummary
	ReenterCredentials     []CredentialHint
	ClipboardEntryCount    int
	ClipboardImageCount    int
	SkippedImageCount      int
}

type MigrationImportResult struct {
	SchemaVersion               int
	AppVersion                  string
	ExportedAt                  string
	Checksum                    string
	StrippedSensitiveCount      int
	ClipboardRestoredCount      int
	ClipboardImageRestoredCount int
	ReenterCredentials          []CredentialHint
	TransactionRolledBack       bool
}

type migrationJournalFile struct {
	RelativePath  string `json:"relativePath"`
	ExistedBefore bool   `json:"existedBefore"`
	BackupName    string `json:"backupName"`
	StagingName   string `json:"stagingName"`
}

type migrationJournal struct {
	Version   int                    `json:"version"`
	State     string                 `json:"state"`
	StartedAt string                 `json:"startedAt"`
	Files     []migrationJournalFile `json:"files"`
}

// DefaultBackupFilename 返回带日期的默认备份文件名（dotisle-backup-YYYYMMDD.json）。
func DefaultBackupFilename(now time.Time) string {
	if now.IsZero() {
		now = time.Now()
	}
	return fmt.Sprintf("dotisle-backup-%s.json", now.Format("20060102"))
}

// StripUTF8BOM 去除可选的 UTF-8 BOM。
func StripUTF8BOM(raw []byte) []byte {
	if len(raw) >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF {
		return raw[3:]
	}
	return raw
}

func parseJSONStrict(raw []byte) (any, error) {
	cleaned := StripUTF8BOM(raw)
	dec := json.NewDecoder(bytes.NewReader(cleaned))
	dec.UseNumber()
	var val any
	if err := dec.Decode(&val); err != nil {
		return nil, err
	}
	var trailing any
	if err := dec.Decode(&trailing); err != io.EOF {
		return nil, errors.New("trailing characters after JSON document")
	}
	return val, nil
}

func appendCanonicalJSON(buf *bytes.Buffer, v any) {
	switch x := v.(type) {
	case nil:
		buf.WriteString("null")
	case bool:
		if x {
			buf.WriteString("true")
		} else {
			buf.WriteString("false")
		}
	case json.Number:
		if f, err := x.Float64(); err == nil && !math.IsNaN(f) && !math.IsInf(f, 0) {
			appendCanonicalFloat(buf, f)
		} else {
			buf.WriteString("null")
		}
	case float64:
		appendCanonicalFloat(buf, x)
	case int:
		buf.WriteString(strconv.Itoa(x))
	case int64:
		buf.WriteString(strconv.FormatInt(x, 10))
	case string:
		b, _ := json.Marshal(x)
		buf.Write(b)
	case []any:
		buf.WriteByte('[')
		for i, item := range x {
			if i > 0 {
				buf.WriteByte(',')
			}
			appendCanonicalJSON(buf, item)
		}
		buf.WriteByte(']')
	case map[string]any:
		keys := make([]string, 0, len(x))
		for k := range x {
			keys = append(keys, k)
		}
		sort.Strings(keys)
		buf.WriteByte('{')
		for i, k := range keys {
			if i > 0 {
				buf.WriteByte(',')
			}
			kb, _ := json.Marshal(k)
			buf.Write(kb)
			buf.WriteByte(':')
			appendCanonicalJSON(buf, x[k])
		}
		buf.WriteByte('}')
	default:
		b, _ := json.Marshal(x)
		buf.Write(b)
	}
}

func appendCanonicalFloat(buf *bytes.Buffer, f float64) {
	if math.IsNaN(f) || math.IsInf(f, 0) {
		buf.WriteString("null")
		return
	}
	if f == 0 {
		buf.WriteByte('0')
		return
	}
	if f == math.Trunc(f) && math.Abs(f) < 9007199254740992.0 {
		buf.WriteString(strconv.FormatInt(int64(f), 10))
		return
	}
	buf.WriteString(strconv.FormatFloat(f, 'g', -1, 64))
}

// ComputeBackupPayloadChecksum 与 C++ config_backup.cpp 的 computePayloadChecksum 保持 1:1 一致。
func ComputeBackupPayloadChecksum(settings map[string]any, preferences map[string]any, clipboard map[string]any) string {
	payload := map[string]any{
		"settings": settings,
	}
	if preferences != nil {
		payload["preferences"] = preferences
	}
	if clipboard != nil {
		payload["clipboard"] = clipboard
	}
	var buf bytes.Buffer
	appendCanonicalJSON(&buf, payload)
	sum := sha256.Sum256(buf.Bytes())
	return hex.EncodeToString(sum[:])
}

var sensitiveKeyPatterns = []string{
	"token", "apikey", "api_key", "secret", "password", "passwd", "cookie",
	"credential", "authorization", "bearer", "dpapi", "encrypted", "protected",
	"privatekey", "private_key", "sessionkey", "session_key", "accesskey",
	"access_key", "csrf", "authkey", "auth_key", "authcode", "auth_code",
	"authheader", "auth_header", "oauth", "passphrase", "clientsecret",
	"client_secret", "imappass", "smtppass", "mailpass", "rawconfig",
	"raw_config", "thirdpartyconfig", "third_party_config", "loginstate",
	"login_state", "accountstate", "account_state", "sessionstate",
	"session_state", "authjson", "auth_json", "credentialsjson",
	"credentials_json", "logpath", "log_path", "logfile", "log_file",
	"logsdir", "logs_dir", "cachepath", "cache_path", "cachedir", "cache_dir",
	"tempdir", "temp_dir", "tmppath", "tmp_path",
}

func IsSensitiveKeyName(key string) bool {
	lower := strings.ToLower(key)
	for _, pat := range sensitiveKeyPatterns {
		if strings.Contains(lower, pat) {
			return true
		}
	}
	return lower == "auth" || lower == "key" || lower == "keys"
}

func isLocalLogOrCachePath(val string) bool {
	if len(val) < 5 {
		return false
	}
	lower := strings.ToLower(val)
	if !strings.Contains(lower, "\\") && !strings.Contains(lower, "/") {
		return false
	}
	if strings.HasSuffix(lower, ".log") || strings.HasSuffix(lower, ".tmp") || strings.HasSuffix(lower, ".dmp") {
		return true
	}
	for _, m := range []string{
		`\temp\`, `/temp/`, `/tmp/`, `\tmp\`, `\cache\`, `/cache/`,
		`\caches\`, `/caches/`, `\logs\`, `/logs/`, `appdata\local\temp`, `appdata/local/temp`,
	} {
		if strings.Contains(lower, m) {
			return true
		}
	}
	return false
}

func IsSensitiveValueString(value string) bool {
	if len(value) < 6 {
		return false
	}
	lower := strings.ToLower(value)
	if strings.HasPrefix(lower, "dpapi:") || strings.HasPrefix(lower, "bearer ") ||
		strings.HasPrefix(lower, "basic ") ||
		strings.HasPrefix(value, "AQAAANCMnd8BFdERjHoAwE/Cl+s") ||
		strings.HasPrefix(value, "sk-") || strings.HasPrefix(value, "ghp_") ||
		strings.HasPrefix(value, "gho_") || strings.HasPrefix(value, "ghu_") ||
		strings.HasPrefix(value, "github_pat_") || strings.HasPrefix(value, "xoxb-") ||
		strings.HasPrefix(value, "xoxp-") || strings.HasPrefix(value, "AIza") ||
		strings.HasPrefix(value, "AKIA") || strings.Contains(value, "-----BEGIN ") {
		return true
	}
	if isLocalLogOrCachePath(value) {
		return true
	}
	if strings.HasPrefix(value, "eyJ") {
		if d1 := strings.IndexByte(value, '.'); d1 >= 0 && strings.IndexByte(value[d1+1:], '.') >= 0 {
			return true
		}
	}
	if (strings.Contains(lower, "session=") || strings.Contains(lower, "sessionid=") ||
		strings.Contains(lower, "jsessionid=") || strings.Contains(lower, "auth_token=") ||
		strings.Contains(lower, "cf_clearance=")) && strings.Contains(value, "=") {
		return true
	}
	if idx := strings.Index(lower, "://"); idx >= 0 {
		rest := lower[idx+3:]
		slash := strings.IndexByte(rest, '/')
		at := strings.IndexByte(rest, '@')
		if at >= 0 && (slash < 0 || at < slash) {
			if colon := strings.IndexByte(rest, ':'); colon >= 0 && colon < at {
				return true
			}
		}
		for _, q := range []string{"/private-", "?token=", "&token=", "?key=", "&key=", "?api_key=", "&api_key=", "?secret=", "&secret="} {
			if strings.Contains(lower, q) {
				return true
			}
		}
	}
	return false
}

func isStructuredAllowlistArray(key string) bool {
	switch strings.ToLower(key) {
	case "aiquotasources", "calendarsources", "mailaccounts":
		return true
	default:
		return false
	}
}

func isAllowedKeyForStructuredArray(arrayName, key string) bool {
	k := strings.ToLower(key)
	switch strings.ToLower(arrayName) {
	case "aiquotasources":
		switch k {
		case "id", "name", "label", "provider", "enabled", "endpoint", "baseurl", "url", "currency", "model", "fivehour", "weekly", "refreshminutes":
			return true
		}
		return false
	case "calendarsources":
		switch k {
		case "id", "name", "label", "provider", "enabled", "url", "color", "refreshminutes", "leadminutes":
			return true
		}
		return false
	case "mailaccounts":
		switch k {
		case "id", "name", "label", "provider", "enabled", "host", "imaphost", "port", "imapport", "usetls", "folder", "mailbox", "address", "email", "username":
			return true
		}
		return false
	default:
		return true
	}
}

// StripSensitiveFields 递归剥离敏感字段、DPAPI 密文、第三方原始配置与本机日志/缓存路径。
func StripSensitiveFields(v any, prefix string, stripped *[]string) any {
	switch x := v.(type) {
	case map[string]any:
		out := make(map[string]any, len(x))
		keys := make([]string, 0, len(x))
		for k := range x {
			keys = append(keys, k)
		}
		sort.Strings(keys)
		for _, k := range keys {
			val := x[k]
			fullPath := k
			if prefix != "" {
				fullPath = prefix + "." + k
			}
			valStr, isStr := val.(string)
			if IsSensitiveKeyName(k) || (isStr && IsSensitiveValueString(valStr)) {
				if stripped != nil {
					*stripped = append(*stripped, fullPath)
				}
				continue
			}
			if arr, isArr := val.([]any); isArr && isStructuredAllowlistArray(k) {
				cleanArr := make([]any, 0, len(arr))
				for i, elem := range arr {
					elemPath := fmt.Sprintf("%s[%d]", fullPath, i)
					elemMap, ok := elem.(map[string]any)
					if !ok {
						cleanArr = append(cleanArr, StripSensitiveFields(elem, elemPath, stripped))
						continue
					}
					cleanElem := make(map[string]any, len(elemMap))
					ekeys := make([]string, 0, len(elemMap))
					for ek := range elemMap {
						ekeys = append(ekeys, ek)
					}
					sort.Strings(ekeys)
					for _, ek := range ekeys {
						ev := elemMap[ek]
						fPath := elemPath + "." + ek
						evStr, evIsStr := ev.(string)
						if !isAllowedKeyForStructuredArray(k, ek) || IsSensitiveKeyName(ek) || (evIsStr && IsSensitiveValueString(evStr)) {
							if stripped != nil {
								*stripped = append(*stripped, fPath)
							}
							continue
						}
						cleanElem[ek] = StripSensitiveFields(ev, fPath, stripped)
					}
					cleanArr = append(cleanArr, cleanElem)
				}
				out[k] = cleanArr
			} else {
				out[k] = StripSensitiveFields(val, fullPath, stripped)
			}
		}
		return out
	case []any:
		out := make([]any, 0, len(x))
		for i, elem := range x {
			elemPath := fmt.Sprintf("%s[%d]", prefix, i)
			if s, ok := elem.(string); ok && IsSensitiveValueString(s) {
				if stripped != nil {
					*stripped = append(*stripped, elemPath)
				}
				continue
			}
			out = append(out, StripSensitiveFields(elem, elemPath, stripped))
		}
		return out
	default:
		return v
	}
}

func classifyStrippedKeyPath(keyPath string) string {
	lower := strings.ToLower(keyPath)
	switch {
	case strings.Contains(lower, "mail") || strings.Contains(lower, "imap") || strings.Contains(lower, "smtp") || strings.Contains(lower, "authcode") || strings.Contains(lower, "auth_code"):
		return "mail_auth_code"
	case strings.Contains(lower, "dpapi") || strings.Contains(lower, "encrypted") || strings.Contains(lower, "protected"):
		return "dpapi_credential"
	case strings.Contains(lower, "cookie") || strings.Contains(lower, "session") || strings.Contains(lower, "csrf"):
		return "cookie_session"
	case strings.Contains(lower, "aiquota") || strings.Contains(lower, "quota") || strings.Contains(lower, "bearer") || strings.Contains(lower, "oauth") || strings.Contains(lower, "token"):
		return "ai_quota_token"
	case strings.Contains(lower, "thirdparty") || strings.Contains(lower, "third_party") || strings.Contains(lower, "rawconfig") || strings.Contains(lower, "raw_config") || strings.Contains(lower, "loginstate") || strings.Contains(lower, "login_state") || strings.Contains(lower, "accountstate") || strings.Contains(lower, "credentialsjson") || strings.Contains(lower, "authjson"):
		return "third_party_config"
	case strings.Contains(lower, "logpath") || strings.Contains(lower, "logfile") || strings.Contains(lower, "logsdir") || strings.Contains(lower, "cache") || strings.Contains(lower, "tempdir") || strings.Contains(lower, "tmppath"):
		return "log_cache_path"
	case strings.Contains(lower, "calendar"):
		return "calendar_credential"
	default:
		return "api_key"
	}
}

func categoryLabelZh(cat string) string {
	switch cat {
	case "mail_auth_code":
		return "邮箱授权码 / IMAP 密码"
	case "dpapi_credential":
		return "本机 DPAPI 加密凭据"
	case "cookie_session":
		return "登录 Cookie / 会话态"
	case "ai_quota_token":
		return "AI 配额 Token / 鉴权令牌"
	case "third_party_config":
		return "第三方登录态 / 配置原文"
	case "log_cache_path":
		return "本机日志与临时缓存路径"
	case "calendar_credential":
		return "日历私有订阅凭据"
	default:
		return "第三方 API Key / 密钥"
	}
}

func SummarizeStrippedCategories(strippedKeys []string) []StrippedCategorySummary {
	counts := make(map[string]int)
	for _, k := range strippedKeys {
		counts[classifyStrippedKeyPath(k)]++
	}
	cats := make([]string, 0, len(counts))
	for c := range counts {
		cats = append(cats, c)
	}
	sort.Strings(cats)
	out := make([]StrippedCategorySummary, 0, len(cats))
	for _, c := range cats {
		out = append(out, StrippedCategorySummary{
			Category: c,
			LabelZh:  categoryLabelZh(c),
			Count:    counts[c],
		})
	}
	return out
}

func BuildReenterCredentialHints(settings map[string]any, stripped []StrippedCategorySummary) []CredentialHint {
	var hints []CredentialHint
	seen := make(map[string]bool)
	add := func(id, title, loc, reason string) {
		if !seen[id] {
			seen[id] = true
			hints = append(hints, CredentialHint{ID: id, TitleZh: title, LocationZh: loc, ReasonZh: reason})
		}
	}
	for _, s := range stripped {
		switch s.Category {
		case "mail_auth_code":
			add("mail_auth_code", "邮箱授权码 / IMAP 密码", "扩展与集成 → 邮箱验证码", "备份时已剥离邮箱授权码与密码，请在新电脑重新授权")
		case "ai_quota_token", "cookie_session", "dpapi_credential":
			add("ai_quota_credentials", "AI 配额 Cookie / Token / 登录态", "扩展与集成 → AI 额度监控", "备份时已剥离本机 DPAPI 密文与登录会话，请在新电脑重新登录或粘贴令牌")
		case "api_key", "third_party_config":
			add("third_party_api_key", "第三方中转站 / 服务 API Key", "扩展与集成 → AI 额度监控 / 插件配置", "备份时已剥离明文 API Key 与第三方原始凭据，请在新电脑重新填写")
		case "calendar_credential":
			add("calendar_credential", "日历私有订阅鉴权链接", "扩展与集成 → 日历同步", "备份时已剥离包含私有 Token 或账号密码的日历订阅地址")
		}
	}
	if settings != nil {
		if arr, ok := settings["MailAccounts"].([]any); ok && len(arr) > 0 {
			add("mail_auth_code", "邮箱授权码 / IMAP 密码", "扩展与集成 → 邮箱验证码", "检测到已配置邮箱账号，请在新电脑重新填写各邮箱的 IMAP 授权码")
		}
		if arr, ok := settings["AiQuotaSources"].([]any); ok && len(arr) > 0 {
			add("third_party_api_key", "第三方中转站 / 服务 API Key", "扩展与集成 → AI 额度监控", "检测到已保留 AI 额度来源配置，请在新电脑重新填写对应 API Key 或 Token")
		}
		if qm, ok := settings["AiQuotaMonitor"].(map[string]any); ok {
			if en, _ := qm["enabled"].(bool); en {
				add("ai_quota_credentials", "AI 配额 Cookie / Token / 登录态", "扩展与集成 → AI 额度监控", "已开启 AI 额度监控，请在新电脑重新登录或更新各平台 Cookie/Token")
			}
		}
		if arr, ok := settings["CalendarSources"].([]any); ok && len(arr) > 0 {
			add("calendar_credential", "日历私有订阅鉴权链接", "扩展与集成 → 日历同步", "检测到已配置日历订阅源，如使用私有鉴权链接请在新电脑核对并重填")
		}
	}
	return hints
}

func isSafeRelativeSubpath(rel string) bool {
	if rel == "" || len(rel) > 260 {
		return false
	}
	if strings.HasPrefix(rel, "/") || strings.HasPrefix(rel, `\`) {
		return false
	}
	if len(rel) >= 2 && rel[1] == ':' {
		return false
	}
	for i := 0; i < len(rel); i++ {
		c := rel[i]
		if c < 0x20 || c == 0x7F || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' {
			return false
		}
	}
	norm := strings.ReplaceAll(rel, `\`, "/")
	for _, seg := range strings.Split(norm, "/") {
		if seg == "" || seg == "." || seg == ".." {
			return false
		}
	}
	return true
}

func isAllowedImageExtension(name string) bool {
	switch strings.ToLower(filepath.Ext(name)) {
	case ".png", ".jpg", ".jpeg", ".webp", ".bmp", ".gif":
		return true
	default:
		return false
	}
}

func detectImageMimeFromMagic(raw []byte) string {
	if len(raw) >= 8 && bytes.Equal(raw[:8], []byte{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}) {
		return "image/png"
	}
	if len(raw) >= 3 && raw[0] == 0xFF && raw[1] == 0xD8 && raw[2] == 0xFF {
		return "image/jpeg"
	}
	if len(raw) >= 6 && (string(raw[:6]) == "GIF87a" || string(raw[:6]) == "GIF89a") {
		return "image/gif"
	}
	if len(raw) >= 2 && raw[0] == 'B' && raw[1] == 'M' {
		return "image/bmp"
	}
	if len(raw) >= 12 && string(raw[:4]) == "RIFF" && string(raw[8:12]) == "WEBP" {
		return "image/webp"
	}
	return ""
}

func safeDataSubpath(dataDir, rel string) (string, bool) {
	if !isSafeRelativeSubpath(rel) {
		return "", false
	}
	base := filepath.Clean(dataDir)
	cand := filepath.Clean(filepath.Join(base, filepath.FromSlash(strings.ReplaceAll(rel, `\`, "/"))))
	relOut, err := filepath.Rel(base, cand)
	if err != nil || relOut == "." || strings.HasPrefix(relOut, "..") {
		return "", false
	}
	return cand, true
}

func atomicWriteBytes(path string, data []byte) error {
	if len(data) > MaxBackupBytes {
		return errors.New("写入数据超过 16 MB 上限")
	}
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(dir, ".dotisle-migration-*.tmp")
	if err != nil {
		return err
	}
	tmp := f.Name()
	defer os.Remove(tmp)
	if _, err = f.Write(data); err != nil {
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

func cleanupTransactionArtifacts(dataDir string) {
	_ = os.Remove(filepath.Join(dataDir, MigrationJournalFileName))
	_ = os.RemoveAll(filepath.Join(dataDir, MigrationStagingDirName))
	_ = os.RemoveAll(filepath.Join(dataDir, MigrationBackupDirName))
}

// RecoverPendingBackupTransaction 在启动或加载配置前检测并回滚上次崩溃遗留的未提交迁移事务。
func RecoverPendingBackupTransaction(dataDir string) (MigrationRecoveryResult, error) {
	var res MigrationRecoveryResult
	if strings.TrimSpace(dataDir) == "" {
		return res, nil
	}
	journalPath := filepath.Join(dataDir, MigrationJournalFileName)
	stagingDir := filepath.Join(dataDir, MigrationStagingDirName)
	backupDir := filepath.Join(dataDir, MigrationBackupDirName)

	_, jErr := os.Stat(journalPath)
	_, sErr := os.Stat(stagingDir)
	_, bErr := os.Stat(backupDir)
	hasJournal := jErr == nil
	hasStaging := sErr == nil
	hasBackup := bErr == nil
	if !hasJournal && !hasStaging && !hasBackup {
		return res, nil
	}

	res.HadPendingTransaction = true
	var j migrationJournal
	parsedJournal := false
	if hasJournal {
		if raw, err := os.ReadFile(journalPath); err == nil {
			if err := json.Unmarshal(StripUTF8BOM(raw), &j); err == nil && j.Version > 0 {
				parsedJournal = true
			}
		}
	}

	if parsedJournal {
		if j.State == "committed" {
			cleanupTransactionArtifacts(dataDir)
			res.Recovered = true
			res.MessageZh = "已清理上次迁移残留的临时事务文件"
			return res, nil
		}
		for _, f := range j.Files {
			target, ok := safeDataSubpath(dataDir, f.RelativePath)
			if !ok {
				continue
			}
			if f.ExistedBefore {
				if isSafeRelativeSubpath(f.BackupName) {
					bakPath := filepath.Join(backupDir, f.BackupName)
					if bakBytes, err := os.ReadFile(bakPath); err == nil {
						if err := atomicWriteBytes(target, bakBytes); err == nil {
							res.RestoredFiles = append(res.RestoredFiles, f.RelativePath)
						}
					}
				}
			} else {
				if _, err := os.Stat(target); err == nil {
					if err := os.Remove(target); err == nil {
						res.RemovedPartialFiles = append(res.RemovedPartialFiles, f.RelativePath)
					}
				}
			}
		}
	} else if hasBackup {
		for _, name := range []string{"settings.json", "preferences.json", "clipboard_history.json"} {
			bakPath := filepath.Join(backupDir, name+".bak")
			if bakBytes, err := os.ReadFile(bakPath); err == nil {
				if err := atomicWriteBytes(filepath.Join(dataDir, name), bakBytes); err == nil {
					res.RestoredFiles = append(res.RestoredFiles, name)
				}
			}
		}
	}

	cleanupTransactionArtifacts(dataDir)
	res.Recovered = true
	res.MessageZh = "检测到上次配置迁移未完成，已自动回滚并恢复原有配置与数据"
	return res, nil
}

// ValidateBackupBytes 严格校验备份 JSON（格式、版本、SHA-256 校验和与剪贴板/图片安全校验）。
func ValidateBackupBytes(raw []byte) (BackupPreview, map[string]any, error) {
	var preview BackupPreview
	if len(raw) == 0 {
		return preview, nil, errors.New("备份文件为空")
	}
	if len(raw) > MaxBackupBytes {
		return preview, nil, errors.New("备份文件超过 16 MB 上限")
	}
	parsed, err := parseJSONStrict(raw)
	if err != nil {
		return preview, nil, fmt.Errorf("备份文件 JSON 语法无效或已截断：%w", err)
	}
	root, ok := parsed.(map[string]any)
	if !ok {
		return preview, nil, errors.New("备份文件根节点必须是 JSON 对象")
	}
	svNum, ok := root["schemaVersion"].(json.Number)
	if !ok {
		return preview, nil, errors.New("备份文件缺少有效的 schemaVersion 字段")
	}
	svFloat, err := svNum.Float64()
	if err != nil || math.IsNaN(svFloat) || svFloat != math.Trunc(svFloat) || svFloat < 1 {
		return preview, nil, errors.New("备份文件 schemaVersion 必须是正整数")
	}
	if int(svFloat) > MigrationSchemaVersion {
		return preview, nil, errors.New("备份文件版本高于当前程序支持的版本，拒绝导入")
	}
	appVer, _ := root["appVersion"].(string)
	exportedAt, _ := root["exportedAt"].(string)
	if appVer == "" || exportedAt == "" {
		return preview, nil, errors.New("备份文件缺少 appVersion 或 exportedAt 字段")
	}
	settingsMap, ok := root["settings"].(map[string]any)
	if !ok {
		return preview, nil, errors.New("备份文件缺少有效的 settings 对象")
	}
	var prefsMap map[string]any
	if pv, exists := root["preferences"]; exists && pv != nil {
		pm, ok := pv.(map[string]any)
		if !ok {
			return preview, nil, errors.New("备份文件 preferences 字段必须是 JSON 对象")
		}
		prefsMap = pm
	}
	var clipMap map[string]any
	if cv, exists := root["clipboard"]; exists && cv != nil {
		cm, ok := cv.(map[string]any)
		if !ok {
			return preview, nil, errors.New("备份文件 clipboard 字段必须是 JSON 对象")
		}
		if err := validateClipboardMap(cm); err != nil {
			return preview, nil, err
		}
		clipMap = cm
	}
	checksum, _ := root["checksum"].(string)
	if len(checksum) != 64 {
		return preview, nil, errors.New("备份文件缺少有效的 SHA-256 校验和")
	}
	expected := ComputeBackupPayloadChecksum(settingsMap, prefsMap, clipMap)
	if strings.ToLower(checksum) != expected {
		return preview, nil, errors.New("备份文件校验和不匹配，文件可能已损坏或被篡改")
	}

	preview.SchemaVersion = int(svFloat)
	preview.AppVersion = appVer
	preview.ExportedAt = exportedAt
	preview.Checksum = expected
	if clipMap != nil {
		preview.IncludesClipboard = true
		if entries, ok := clipMap["entries"].([]any); ok {
			preview.ClipboardEntryCount = len(entries)
		}
		if images, ok := clipMap["images"].([]any); ok {
			preview.ClipboardImageCount = len(images)
		}
	}
	if meta, ok := root["migrationMetadata"].(map[string]any); ok {
		if cnt, ok := meta["strippedSensitiveCount"].(json.Number); ok {
			if n, err := cnt.Int64(); err == nil && n > 0 {
				preview.StrippedSensitiveCount = int(n)
			}
		}
		if cats, ok := meta["strippedCategories"].([]any); ok {
			for _, item := range cats {
				if co, ok := item.(map[string]any); ok {
					cat, _ := co["category"].(string)
					lbl, _ := co["labelZh"].(string)
					cnt := 0
					if n, ok := co["count"].(json.Number); ok {
						if iv, err := n.Int64(); err == nil {
							cnt = int(iv)
						}
					}
					if cat != "" {
						preview.StrippedCategories = append(preview.StrippedCategories, StrippedCategorySummary{
							Category: cat, LabelZh: lbl, Count: cnt,
						})
					}
				}
			}
		}
		if hints, ok := meta["reenterCredentials"].([]any); ok {
			for _, item := range hints {
				if ho, ok := item.(map[string]any); ok {
					id, _ := ho["id"].(string)
					title, _ := ho["titleZh"].(string)
					loc, _ := ho["locationZh"].(string)
					reason, _ := ho["reasonZh"].(string)
					if id != "" && title != "" {
						preview.ReenterCredentials = append(preview.ReenterCredentials, CredentialHint{
							ID: id, TitleZh: title, LocationZh: loc, ReasonZh: reason,
						})
					}
				}
			}
		}
	}
	return preview, root, nil
}

// InspectBackupFile 读取并校验外部备份文件，供控制中心导入确认弹窗展示摘要。
func InspectBackupFile(srcPath string) (BackupPreview, error) {
	if strings.TrimSpace(srcPath) == "" {
		return BackupPreview{}, errors.New("备份文件路径为空")
	}
	raw, err := os.ReadFile(srcPath)
	if err != nil {
		return BackupPreview{}, fmt.Errorf("无法读取备份文件：%w", err)
	}
	preview, _, err := ValidateBackupBytes(raw)
	if err != nil {
		return BackupPreview{}, err
	}
	preview.Path = srcPath
	return preview, nil
}

func validateClipboardMap(cm map[string]any) error {
	if entriesVal, exists := cm["entries"]; exists {
		entries, ok := entriesVal.([]any)
		if !ok {
			return errors.New("剪贴板历史 entries 必须是数组")
		}
		if len(entries) > 512 {
			return errors.New("剪贴板历史条目超过上限（512）")
		}
		for _, item := range entries {
			obj, ok := item.(map[string]any)
			if !ok {
				return errors.New("剪贴板历史条目必须是对象")
			}
			if ip, ok := obj["imagePath"].(string); ok && ip != "" {
				norm := strings.ReplaceAll(ip, `\`, "/")
				if !isSafeRelativeSubpath(norm) || !strings.HasPrefix(norm, "clipboard_images/") {
					return errors.New("剪贴板条目包含非法图片路径（拦截路径穿越）")
				}
			}
		}
	}
	if imagesVal, exists := cm["images"]; exists {
		images, ok := imagesVal.([]any)
		if !ok {
			return errors.New("剪贴板图片 images 必须是数组")
		}
		if len(images) > MaxClipboardImagesCount {
			return errors.New("剪贴板图片数量超过上限")
		}
		totalDecoded := 0
		seen := make(map[string]bool)
		for _, item := range images {
			obj, ok := item.(map[string]any)
			if !ok {
				return errors.New("剪贴板图片条目必须是对象")
			}
			name, _ := obj["name"].(string)
			b64, _ := obj["dataBase64"].(string)
			if name == "" || b64 == "" {
				return errors.New("剪贴板图片缺少 name 或 dataBase64 字段")
			}
			if !isSafeRelativeSubpath(name) || strings.Contains(name, "/") || strings.Contains(name, `\`) || !isAllowedImageExtension(name) {
				return errors.New("剪贴板图片文件名非法或存在路径穿越攻击")
			}
			if seen[name] {
				return errors.New("剪贴板图片存在重复文件名")
			}
			seen[name] = true
			decoded, err := base64.StdEncoding.DecodeString(b64)
			if err != nil || len(decoded) == 0 {
				return errors.New("剪贴板图片 Base64 编码已损坏")
			}
			if len(decoded) > MaxSingleClipboardImageBytes {
				return errors.New("剪贴板单张图片体积超出安全上限")
			}
			totalDecoded += len(decoded)
			if totalDecoded > MaxTotalClipboardImagesBytes {
				return errors.New("剪贴板图片总体积超出安全上限")
			}
			if detectImageMimeFromMagic(decoded) == "" {
				return errors.New("剪贴板图片文件头损坏或非合法图片格式")
			}
			if shaStr, ok := obj["sha256"].(string); ok && shaStr != "" {
				sum := sha256.Sum256(decoded)
				if strings.ToLower(shaStr) != hex.EncodeToString(sum[:]) {
					return errors.New("剪贴板图片 SHA-256 校验和不匹配")
				}
			}
		}
	}
	return nil
}

// ExportConfigBackup 在 Go 侧构建与 C++ 协议一致的脱敏备份包（支持可选剪贴板历史及图片）。
func ExportConfigBackup(dataDir, destPath string, opts ExportBackupOptions) (MigrationExportResult, error) {
	var res MigrationExportResult
	if opts.MaxSingleImageBytes <= 0 {
		opts.MaxSingleImageBytes = MaxSingleClipboardImageBytes
	}
	if opts.MaxTotalImageBytes <= 0 {
		opts.MaxTotalImageBytes = MaxTotalClipboardImagesBytes
	}

	settingsMap := map[string]any{}
	if dataDir != "" {
		settingsPath := filepath.Join(dataDir, "settings.json")
		if raw, err := os.ReadFile(settingsPath); err == nil {
			parsed, pErr := parseJSONStrict(raw)
			if pErr != nil {
				return res, errors.New("当前 settings.json 已损坏，拒绝导出以免生成无效备份")
			}
			m, ok := parsed.(map[string]any)
			if !ok {
				return res, errors.New("当前 settings.json 根节点不是对象")
			}
			settingsMap = m
		} else if !os.IsNotExist(err) {
			return res, err
		}
	}

	var prefsMap map[string]any
	if dataDir != "" {
		prefsPath := filepath.Join(dataDir, "preferences.json")
		if raw, err := os.ReadFile(prefsPath); err == nil {
			if parsed, pErr := parseJSONStrict(raw); pErr == nil {
				if m, ok := parsed.(map[string]any); ok {
					prefsMap = m
				}
			}
		}
	}

	var strippedKeys []string
	cleanedSettings := StripSensitiveFields(settingsMap, "settings", &strippedKeys).(map[string]any)
	var cleanedPrefs map[string]any
	if prefsMap != nil {
		cleanedPrefs = StripSensitiveFields(prefsMap, "preferences", &strippedKeys).(map[string]any)
	}

	var clipMap map[string]any
	if opts.IncludeClipboard && dataDir != "" {
		entriesOut := make([]any, 0)
		clipPath := filepath.Join(dataDir, "clipboard_history.json")
		if raw, err := os.ReadFile(clipPath); err == nil {
			if parsed, pErr := parseJSONStrict(raw); pErr == nil {
				if arr, ok := parsed.([]any); ok {
					for i, item := range arr {
						obj, ok := item.(map[string]any)
						if !ok {
							continue
						}
						if txt, ok := obj["text"].(string); ok && IsSensitiveValueString(txt) {
							strippedKeys = append(strippedKeys, fmt.Sprintf("clipboard.entries[%d].text", i))
							continue
						}
						cleanItem := StripSensitiveFields(obj, fmt.Sprintf("clipboard.entries[%d]", i), &strippedKeys).(map[string]any)
						if ip, ok := cleanItem["imagePath"].(string); ok && ip != "" {
							norm := strings.ReplaceAll(ip, `\`, "/")
							if !isSafeRelativeSubpath(norm) {
								res.SkippedImageCount++
								delete(cleanItem, "imagePath")
							} else {
								base := filepath.Base(norm)
								if !isSafeRelativeSubpath(base) {
									res.SkippedImageCount++
									delete(cleanItem, "imagePath")
								} else {
									cleanItem["imagePath"] = "clipboard_images/" + base
								}
							}
						}
						entriesOut = append(entriesOut, cleanItem)
					}
				}
			}
		}
		res.ClipboardEntryCount = len(entriesOut)

		imagesOut := make([]any, 0)
		if opts.IncludeClipboardImages {
			imgDir := filepath.Join(dataDir, "clipboard_images")
			if dirEntries, err := os.ReadDir(imgDir); err == nil {
				totalImgBytes := 0
				for _, de := range dirEntries {
					if len(imagesOut) >= MaxClipboardImagesCount {
						res.SkippedImageCount++
						continue
					}
					name := de.Name()
					if de.IsDir() || !isSafeRelativeSubpath(name) || !isAllowedImageExtension(name) {
						res.SkippedImageCount++
						continue
					}
					fullPath := filepath.Join(imgDir, name)
					info, err := os.Lstat(fullPath)
					if err != nil || info.Mode()&os.ModeSymlink != 0 || info.Size() <= 0 || int(info.Size()) > opts.MaxSingleImageBytes {
						res.SkippedImageCount++
						continue
					}
					rawImg, err := os.ReadFile(fullPath)
					if err != nil || len(rawImg) == 0 || len(rawImg) > opts.MaxSingleImageBytes {
						res.SkippedImageCount++
						continue
					}
					mime := detectImageMimeFromMagic(rawImg)
					if mime == "" || totalImgBytes+len(rawImg) > opts.MaxTotalImageBytes {
						res.SkippedImageCount++
						continue
					}
					totalImgBytes += len(rawImg)
					sum := sha256.Sum256(rawImg)
					imagesOut = append(imagesOut, map[string]any{
						"name":       name,
						"mime":       mime,
						"size":       len(rawImg),
						"sha256":     hex.EncodeToString(sum[:]),
						"dataBase64": base64.StdEncoding.EncodeToString(rawImg),
					})
				}
			}
		}
		res.ClipboardImageCount = len(imagesOut)
		clipMap = map[string]any{
			"entries": entriesOut,
			"images":  imagesOut,
		}
	}

	cats := SummarizeStrippedCategories(strippedKeys)
	hints := BuildReenterCredentialHints(cleanedSettings, cats)
	checksum := ComputeBackupPayloadChecksum(cleanedSettings, cleanedPrefs, clipMap)

	root := map[string]any{
		"schemaVersion": MigrationSchemaVersion,
		"appVersion":    MigrationAppVersion,
		"exportedAt":    time.Now().UTC().Format("2006-01-02T15:04:05Z"),
		"checksum":      checksum,
		"settings":      cleanedSettings,
		"migrationMetadata": map[string]any{
			"includesClipboard":       opts.IncludeClipboard,
			"includesClipboardImages": opts.IncludeClipboardImages,
			"strippedSensitiveCount":  len(strippedKeys),
			"strippedCategories":      cats,
			"reenterCredentials":      hints,
		},
	}
	if cleanedPrefs != nil {
		root["preferences"] = cleanedPrefs
	}
	if clipMap != nil {
		root["clipboard"] = clipMap
	}

	outBytes, err := json.MarshalIndent(root, "", "  ")
	if err != nil {
		return res, err
	}
	outBytes = append(outBytes, '\n')
	if len(outBytes) > MaxBackupBytes {
		return res, errors.New("导出备份包超过 16 MB 上限")
	}
	if destPath != "" {
		if err := atomicWriteBytes(destPath, outBytes); err != nil {
			return res, err
		}
		res.OutputPath = destPath
	}
	res.JSON = outBytes
	res.Checksum = checksum
	res.StrippedSensitiveCount = len(strippedKeys)
	res.StrippedKeys = strippedKeys
	res.StrippedCategories = cats
	res.ReenterCredentials = hints
	return res, nil
}

// ImportConfigBackupBytes 使用两阶段事务（staging + .bak + committing journal）导入已校验的备份包。
// failAfterFileIndex >= 0 仅用于测试中途崩溃回滚。
func ImportConfigBackupBytes(dataDir string, raw []byte, failAfterFileIndex int) (MigrationImportResult, error) {
	var res MigrationImportResult
	preview, root, err := ValidateBackupBytes(raw)
	if err != nil {
		return res, err
	}
	if strings.TrimSpace(dataDir) == "" {
		return res, errors.New("数据目录路径为空")
	}

	// 导入前若检测到未完成事务，先执行回滚
	_, _ = RecoverPendingBackupTransaction(dataDir)

	var strippedKeys []string
	settingsClean := StripSensitiveFields(root["settings"], "settings", &strippedKeys).(map[string]any)
	var prefsClean map[string]any
	if pv, ok := root["preferences"].(map[string]any); ok {
		prefsClean = StripSensitiveFields(pv, "preferences", &strippedKeys).(map[string]any)
	}
	var clipClean map[string]any
	if cv, ok := root["clipboard"].(map[string]any); ok {
		clipClean = StripSensitiveFields(cv, "clipboard", &strippedKeys).(map[string]any)
	}

	type plannedFile struct {
		relPath string
		bytes   []byte
	}
	var plan []plannedFile
	sBytes, err := json.MarshalIndent(settingsClean, "", "  ")
	if err != nil {
		return res, err
	}
	plan = append(plan, plannedFile{relPath: "settings.json", bytes: append(sBytes, '\n')})
	if prefsClean != nil {
		pBytes, err := json.MarshalIndent(prefsClean, "", "  ")
		if err != nil {
			return res, err
		}
		plan = append(plan, plannedFile{relPath: "preferences.json", bytes: append(pBytes, '\n')})
	}
	if clipClean != nil {
		if entries, ok := clipClean["entries"].([]any); ok {
			cBytes, err := json.MarshalIndent(entries, "", "  ")
			if err != nil {
				return res, err
			}
			plan = append(plan, plannedFile{relPath: "clipboard_history.json", bytes: append(cBytes, '\n')})
			res.ClipboardRestoredCount = len(entries)
		}
		if images, ok := clipClean["images"].([]any); ok {
			for _, item := range images {
				obj, ok := item.(map[string]any)
				if !ok {
					continue
				}
				name, _ := obj["name"].(string)
				b64, _ := obj["dataBase64"].(string)
				decoded, err := base64.StdEncoding.DecodeString(b64)
				if err != nil {
					return res, errors.New("剪贴板图片解码失败")
				}
				plan = append(plan, plannedFile{relPath: "clipboard_images/" + name, bytes: decoded})
				res.ClipboardImageRestoredCount++
			}
		}
	}

	stagingDir := filepath.Join(dataDir, MigrationStagingDirName)
	backupDir := filepath.Join(dataDir, MigrationBackupDirName)
	journalPath := filepath.Join(dataDir, MigrationJournalFileName)
	if err := os.MkdirAll(stagingDir, 0o755); err != nil {
		return res, err
	}
	if err := os.MkdirAll(backupDir, 0o755); err != nil {
		cleanupTransactionArtifacts(dataDir)
		return res, err
	}

	journal := migrationJournal{
		Version:   1,
		State:     "committing",
		StartedAt: time.Now().UTC().Format("2006-01-02T15:04:05Z"),
	}
	for i, pf := range plan {
		targetPath, ok := safeDataSubpath(dataDir, pf.relPath)
		if !ok {
			cleanupTransactionArtifacts(dataDir)
			return res, errors.New("迁移目标路径非法")
		}
		stageName := fmt.Sprintf("stage-%d.bin", i)
		if err := atomicWriteBytes(filepath.Join(stagingDir, stageName), pf.bytes); err != nil {
			cleanupTransactionArtifacts(dataDir)
			return res, err
		}
		jf := migrationJournalFile{
			RelativePath: pf.relPath,
			StagingName:  stageName,
		}
		if prevBytes, err := os.ReadFile(targetPath); err == nil {
			jf.ExistedBefore = true
			jf.BackupName = fmt.Sprintf("bak-%d.bak", i)
			if err := atomicWriteBytes(filepath.Join(backupDir, jf.BackupName), prevBytes); err != nil {
				cleanupTransactionArtifacts(dataDir)
				return res, err
			}
		}
		journal.Files = append(journal.Files, jf)
	}
	jBytes, err := json.MarshalIndent(journal, "", "  ")
	if err != nil {
		cleanupTransactionArtifacts(dataDir)
		return res, err
	}
	if err := atomicWriteBytes(journalPath, append(jBytes, '\n')); err != nil {
		cleanupTransactionArtifacts(dataDir)
		return res, err
	}

	for i, pf := range plan {
		if failAfterFileIndex >= 0 && i == failAfterFileIndex {
			_, _ = RecoverPendingBackupTransaction(dataDir)
			res.TransactionRolledBack = true
			return res, errors.New("配置迁移写入中途发生中断，已自动回滚原配置")
		}
		targetPath, ok := safeDataSubpath(dataDir, pf.relPath)
		if !ok {
			_, _ = RecoverPendingBackupTransaction(dataDir)
			res.TransactionRolledBack = true
			return res, errors.New("迁移目标路径非法，已自动回滚")
		}
		if err := atomicWriteBytes(targetPath, pf.bytes); err != nil {
			_, _ = RecoverPendingBackupTransaction(dataDir)
			res.TransactionRolledBack = true
			return res, err
		}
	}
	cleanupTransactionArtifacts(dataDir)

	mergedCats := append([]StrippedCategorySummary{}, preview.StrippedCategories...)
	mergedCats = append(mergedCats, SummarizeStrippedCategories(strippedKeys)...)
	computedHints := BuildReenterCredentialHints(settingsClean, mergedCats)
	seen := make(map[string]bool)
	var finalHints []CredentialHint
	for _, h := range preview.ReenterCredentials {
		if !seen[h.ID] {
			seen[h.ID] = true
			finalHints = append(finalHints, h)
		}
	}
	for _, h := range computedHints {
		if !seen[h.ID] {
			seen[h.ID] = true
			finalHints = append(finalHints, h)
		}
	}

	res.SchemaVersion = preview.SchemaVersion
	res.AppVersion = preview.AppVersion
	res.ExportedAt = preview.ExportedAt
	res.Checksum = preview.Checksum
	res.StrippedSensitiveCount = len(strippedKeys)
	res.ReenterCredentials = finalHints
	return res, nil
}
