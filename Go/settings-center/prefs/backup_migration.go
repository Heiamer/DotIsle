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
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"
)

const (
	MigrationSchemaVersion       = 1
	MigrationJournalVersion      = 1
	MigrationAppVersion          = "6.0.3"
	MaxBackupBytes               = 16 * 1024 * 1024
	MaxSingleClipboardImageBytes = 2 * 1024 * 1024
	MaxTotalClipboardImagesBytes = 6 * 1024 * 1024
	MaxClipboardImagesCount      = 64
	MigrationJournalFileName     = ".dotisle-migration-journal.json"
	MigrationStagingDirName      = ".dotisle-migration-staging"
	MigrationBackupDirName       = ".dotisle-migration-backup"
)

type MailboxMetadataEntry struct {
	Address string `json:"address"`
	Server  string `json:"server,omitempty"`
}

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
	DataFileCount          int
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
	DataFileCount          int
}

type MigrationImportResult struct {
	SchemaVersion               int
	AppVersion                  string
	ExportedAt                  string
	Checksum                    string
	StrippedSensitiveCount      int
	ClipboardRestoredCount      int
	ClipboardImageRestoredCount int
	DataFilesRestoredCount      int
	ReenterCredentials          []CredentialHint
	TransactionRolledBack       bool
}

type migrationJournalFile struct {
	RelativePath  string `json:"relativePath"`
	ExistedBefore bool   `json:"existedBefore"`
	BackupName    string `json:"backupName"`
	BackupSHA256  string `json:"backupSha256"`
	StagingName   string `json:"stagingName"`
	StagingSHA256 string `json:"stagingSha256"`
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
	if !utf8.Valid(cleaned) {
		return nil, ErrPrefs("配置文件包含非法 UTF-8 字节，原文件已保留")
	}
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

func appendCanonicalString(buf *bytes.Buffer, s string) {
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
	case float32:
		appendCanonicalFloat(buf, float64(x))
	case int:
		buf.WriteString(strconv.Itoa(x))
	case int64:
		buf.WriteString(strconv.FormatInt(x, 10))
	case uint64:
		appendCanonicalFloat(buf, float64(x))
	case string:
		appendCanonicalString(buf, x)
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
		slices.Sort(keys)
		buf.WriteByte('{')
		for i, k := range keys {
			if i > 0 {
				buf.WriteByte(',')
			}
			appendCanonicalString(buf, k)
			buf.WriteByte(':')
			appendCanonicalJSON(buf, x[k])
		}
		buf.WriteByte('}')
	default:
		b, _ := json.Marshal(x)
		if parsed, err := parseJSONStrict(b); err == nil {
			appendCanonicalJSON(buf, parsed)
		} else {
			buf.Write(b)
		}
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
	// Canonical IEEE-754 shortest round-trip decimal (RFC 8785 / ES6 rule),
	// byte-identical with C++ appendNumber.
	sci := strconv.FormatFloat(f, 'e', -1, 64)
	neg := false
	if strings.HasPrefix(sci, "-") {
		neg = true
		sci = sci[1:]
	}
	eIdx := strings.IndexByte(sci, 'e')
	if eIdx < 0 {
		if neg {
			buf.WriteByte('-')
		}
		buf.WriteString(sci)
		return
	}
	mant := sci[:eIdx]
	exp, err := strconv.Atoi(sci[eIdx+1:])
	if err != nil {
		if neg {
			buf.WriteByte('-')
		}
		buf.WriteString(sci)
		return
	}
	var digits []byte
	for i := 0; i < len(mant); i++ {
		if mant[i] >= '0' && mant[i] <= '9' {
			digits = append(digits, mant[i])
		}
	}
	for len(digits) > 1 && digits[len(digits)-1] == '0' {
		digits = digits[:len(digits)-1]
	}
	if len(digits) == 0 {
		buf.WriteByte('0')
		return
	}
	if neg {
		buf.WriteByte('-')
	}
	k := len(digits)
	n := exp + 1
	if exp >= -6 && exp < 21 {
		if k <= n {
			buf.Write(digits)
			for i := 0; i < n-k; i++ {
				buf.WriteByte('0')
			}
		} else if n > 0 {
			buf.Write(digits[:n])
			buf.WriteByte('.')
			buf.Write(digits[n:])
		} else {
			buf.WriteString("0.")
			for i := 0; i < -n; i++ {
				buf.WriteByte('0')
			}
			buf.Write(digits)
		}
	} else {
		buf.WriteByte(digits[0])
		if k > 1 {
			buf.WriteByte('.')
			buf.Write(digits[1:])
		}
		buf.WriteByte('e')
		if exp >= 0 {
			buf.WriteByte('+')
			buf.WriteString(strconv.Itoa(exp))
		} else {
			buf.WriteByte('-')
			buf.WriteString(strconv.Itoa(-exp))
		}
	}
}

func marshalPrettyNoHTML(v any) ([]byte, error) {
	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	enc.SetEscapeHTML(false)
	enc.SetIndent("", "  ")
	if err := enc.Encode(v); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

// ComputeBackupPayloadChecksum 与 C++ config_backup.cpp 的 computePayloadChecksum 保持 1:1 一致。
func ComputeBackupPayloadChecksum(settings map[string]any, preferences map[string]any, clipboard map[string]any, dataFiles ...map[string]any) string {
	payload := map[string]any{
		"settings": settings,
	}
	if preferences != nil {
		payload["preferences"] = preferences
	}
	if clipboard != nil {
		payload["clipboard"] = clipboard
	}
	if len(dataFiles) > 0 && len(dataFiles[0]) > 0 {
		payload["dataFiles"] = dataFiles[0]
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
	norm := strings.ToLower(key)
	norm = strings.ReplaceAll(norm, "-", "_")
	norm = strings.ReplaceAll(norm, ".", "_")
	for _, pat := range sensitiveKeyPatterns {
		if strings.Contains(norm, pat) {
			return true
		}
	}
	for _, suf := range []string{"_key", "_pwd", "_auth", "_sid"} {
		if len(norm) > len(suf) && strings.HasSuffix(norm, suf) {
			return true
		}
	}
	return norm == "auth" || norm == "key" || norm == "keys" || norm == "pwd" || norm == "sid"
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

func isIdentByte(c byte) bool {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		(c >= '0' && c <= '9') || c == '_' || c == '-'
}

func isTokenByte(c byte) bool {
	return isIdentByte(c) || c == '.' || c == '+' || c == '/' || c == '='
}

func hasTokenPrefix(src, prefix string, minTail int) bool {
	pos := 0
	for {
		idx := strings.Index(src[pos:], prefix)
		if idx < 0 {
			return false
		}
		absIdx := pos + idx
		if absIdx == 0 || !isIdentByte(src[absIdx-1]) {
			tail := 0
			for j := absIdx + len(prefix); j < len(src) && isTokenByte(src[j]); j++ {
				tail++
			}
			if tail >= minTail {
				return true
			}
		}
		pos = absIdx + len(prefix)
	}
}

func isAssignIdentByte(c byte) bool {
	return isIdentByte(c) || c == '.'
}

func splitIdentWords(ident string) []string {
	var words []string
	var cur []byte
	for i := 0; i < len(ident); i++ {
		c := ident[i]
		if c == '_' || c == '-' || c == '.' {
			if len(cur) > 0 {
				words = append(words, string(cur))
				cur = cur[:0]
			}
			continue
		}
		if len(cur) > 0 {
			prev := ident[i-1]
			isCurUpper := c >= 'A' && c <= 'Z'
			isPrevLower := prev >= 'a' && prev <= 'z'
			isPrevDigit := prev >= '0' && prev <= '9'
			isPrevUpper := prev >= 'A' && prev <= 'Z'
			isNextLower := i+1 < len(ident) && ident[i+1] >= 'a' && ident[i+1] <= 'z'
			if isCurUpper && (isPrevLower || isPrevDigit || (isPrevUpper && isNextLower)) {
				words = append(words, string(cur))
				cur = cur[:0]
			}
		}
		if c >= 'A' && c <= 'Z' {
			c = c - 'A' + 'a'
		}
		cur = append(cur, c)
	}
	if len(cur) > 0 {
		words = append(words, string(cur))
	}
	return words
}

func stripTrailingDigits(w string) string {
	end := len(w)
	for end > 0 && w[end-1] >= '0' && w[end-1] <= '9' {
		end--
	}
	if end == 0 {
		return w
	}
	return w[:end]
}

func isDlpSpaceByte(c byte) bool {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n'
}

func isQuoteByte(c byte) bool {
	return c == '"' || c == '\'' || c == '`'
}

func isAllDigits(s string) bool {
	if len(s) == 0 {
		return false
	}
	for i := 0; i < len(s); i++ {
		if s[i] < '0' || s[i] > '9' {
			return false
		}
	}
	return true
}

func isPrereleaseStageWord(w string) bool {
	switch w {
	case "alpha", "beta", "gamma", "rc", "final", "preview", "pre",
		"dev", "canary", "nightly", "snapshot", "ga", "lts", "stable":
		return true
	}
	return false
}

func isVersionWord(w string) bool {
	prefixes := []string{
		"version", "revision", "snapshot", "release", "preview", "nightly",
		"hotfix", "canary", "stable", "build", "patch", "alpha", "gamma",
		"final", "beta", "ver", "rev", "rel", "bld", "dev", "pre", "lts",
		"rc", "ga", "v", "r",
	}
	s := w
	for step := 0; step < 3 && len(s) > 0; step++ {
		if step > 0 && isPrereleaseStageWord(s) {
			return true
		}
		matched := false
		for _, pfx := range prefixes {
			if len(s) > len(pfx) && strings.HasPrefix(s, pfx) && s[len(pfx)] >= '0' && s[len(pfx)] <= '9' {
				j := len(pfx)
				for j < len(s) && s[j] >= '0' && s[j] <= '9' {
					j++
				}
				s = s[j:]
				matched = true
				break
			}
		}
		if !matched {
			return false
		}
	}
	return len(s) == 0
}

func isBareVersionLabel(w string) bool {
	switch w {
	case "v", "ver", "version", "rev", "revision", "r",
		"rel", "release", "build", "bld", "patch", "hotfix",
		"rc", "alpha", "beta", "gamma", "dev", "preview",
		"canary", "nightly", "final", "ga", "lts", "stable",
		"snapshot", "pre":
		return true
	}
	return false
}

// stripOneVersionSuffix strips a trailing version token, prerelease stage qualifier,
// or multi-word version group (e.g. "v2", "ver2", "version2", "rev2", "release2",
// "build7", "bld7", "v2"+"0", "v2"+"beta", "v2beta1", "ver2"+"final", "version2"+"patch1") from words[:n].
func stripOneVersionSuffix(words []string, n int) int {
	if n < 2 {
		return n
	}
	if isVersionWord(words[n-1]) {
		return n - 1
	}
	if isPrereleaseStageWord(words[n-1]) && n >= 3 {
		if prev := stripOneVersionSuffix(words, n-1); prev < n-1 {
			return prev
		}
	}
	if isAllDigits(words[n-1]) {
		k := n - 1
		for k > 0 && isAllDigits(words[k-1]) {
			k--
		}
		if k >= 2 && (isVersionWord(words[k-1]) || isBareVersionLabel(words[k-1])) {
			return k - 1
		}
	}
	return n
}

func isValueSuffixWord(raw, base string) bool {
	if raw == "b64" || raw == "base64" {
		return true
	}
	switch base {
	case "value", "values", "val", "vals", "str", "strs", "string", "strings",
		"text", "texts", "data", "raw", "plain", "plaintext", "clear", "cleartext",
		"body", "bodies", "payload", "payloads", "content", "contents",
		"blob", "blobs", "bytes", "hash", "hashes", "hashed", "digest", "digests",
		"encoded", "decoded", "decrypted", "masked", "unmasked",
		"serialized", "deserialized", "salted", "unsalted",
		"hex", "header", "headers", "param", "params",
		"encrypted", "ciphertext", "ciphertexts", "cipher", "ciphers",
		"protected", "unprotected", "sealed", "unsealed", "wrapped", "unwrapped",
		"hmac", "hmacs", "signature", "signatures", "signed", "sig", "sigs",
		"dumped", "exported":
		return true
	}
	return false
}

func isFlagAmbiguousValueSuffix(base string) bool {
	switch base {
	case "protected", "unprotected", "encrypted", "sealed", "unsealed",
		"wrapped", "unwrapped", "encoded", "decoded", "hashed", "signed",
		"salted", "unsalted", "masked", "unmasked", "decrypted",
		"serialized", "deserialized", "dumped", "exported",
		"ciphertext", "ciphertexts", "cipher", "ciphers",
		"hmac", "hmacs", "signature", "signatures", "sig", "sigs",
		"hash", "hashes", "digest", "digests":
		return true
	}
	return false
}

func isChainedValueSuffixes(rest string) bool {
	if len(rest) == 0 {
		return false
	}
	suffixes := []string{
		"deserialized", "ciphertexts", "unprotected", "serialized", "signatures",
		"plaintext", "ciphertext", "cleartext", "encrypted", "protected",
		"decrypted", "signature", "unwrapped", "unmasked", "unsealed",
		"unsalted", "exported", "payloads", "contents", "encoded", "decoded",
		"payload", "content", "wrapped", "strings", "digests", "headers",
		"ciphers", "string", "digest", "base64", "cipher", "header", "sealed",
		"salted", "hashed", "signed", "masked", "dumped", "bodies", "values",
		"hashes", "params", "value", "plain", "clear", "bytes", "param",
		"texts", "blobs", "hmacs", "text", "data", "body", "blob", "hash",
		"hmac", "vals", "strs", "sigs", "val", "str", "raw", "b64", "hex", "sig",
	}
	verPrefixes := []string{
		"version", "revision", "snapshot", "release", "preview", "nightly",
		"hotfix", "canary", "stable", "build", "patch", "alpha", "gamma",
		"final", "beta", "ver", "rev", "rel", "bld", "dev", "pre", "lts",
		"rc", "ga", "v", "r",
	}
	stageWords := []string{
		"snapshot", "preview", "nightly", "canary", "stable", "alpha",
		"gamma", "final", "beta", "dev", "pre", "lts", "rc", "ga",
	}
	matchedSuffix := false
	s := rest
	for len(s) > 0 {
		matched := false
		for _, suf := range suffixes {
			if strings.HasPrefix(s, suf) {
				s = s[len(suf):]
				matchedSuffix = true
				matched = true
				break
			}
		}
		if matched {
			continue
		}
		for _, vp := range verPrefixes {
			if len(s) > len(vp) && strings.HasPrefix(s, vp) && s[len(vp)] >= '0' && s[len(vp)] <= '9' {
				j := len(vp)
				for j < len(s) && s[j] >= '0' && s[j] <= '9' {
					j++
				}
				s = s[j:]
				for _, st := range stageWords {
					if strings.HasPrefix(s, st) {
						s = s[len(st):]
						break
					}
				}
				matched = true
				break
			}
		}
		if matched {
			continue
		}
		if isAllDigits(s) {
			return matchedSuffix
		}
		return false
	}
	return matchedSuffix
}

func isUnseparatedSensitiveCompound(raw string) bool {
	for _, root := range []string{
		"authorizationcode", "verificationcode", "confirmationcode",
		"activationcode", "invitationcode", "enrollmentcode",
		"encryptionkey", "twofactorcode", "challengecode", "recoverycode",
		"securitycode", "refreshtoken", "clientsecret", "sessiontoken",
		"authorization", "accesstoken", "bearertoken", "onetimecode",
		"pairingcode", "passphrase", "signingkey", "privatekey",
		"credential", "oauthtoken", "backupcode", "invitecode",
		"unlockcode", "verifycode", "accesscode", "signincode",
		"redeemcode", "authtoken", "resetcode", "logincode",
		"accesskey", "secretkey", "masterkey", "password", "passcode",
		"authcode", "2facode", "pincode", "session", "idtoken",
		"passwd", "secret", "apikey", "cookie", "bearer", "token",
		"oauth", "auth", "pass", "csrf", "jwt", "pwd",
	} {
		if len(raw) > len(root) && strings.HasPrefix(raw, root) {
			if isChainedValueSuffixes(raw[len(root):]) {
				return true
			}
		}
	}
	return false
}

func isStrictBooleanLiteral(raw string) bool {
	if len(raw) < 2 || len(raw) > 5 {
		return false
	}
	switch strings.ToLower(raw) {
	case "true", "false", "yes", "no", "on", "off":
		return true
	}
	return false
}

func isBoundedParticipleStatusLiteral(raw string) bool {
	n := len(raw)
	if n < 5 || n > 16 {
		return false
	}
	hasUpper := false
	hasLower := false
	var buf [16]byte
	for i := 0; i < n; i++ {
		c := raw[i]
		if c >= 'A' && c <= 'Z' {
			if i > 0 && hasLower {
				return false
			}
			hasUpper = true
			buf[i] = c - 'A' + 'a'
		} else if c >= 'a' && c <= 'z' {
			if i > 1 && hasUpper && !hasLower {
				return false
			}
			hasLower = true
			buf[i] = c
		} else {
			return false
		}
	}
	folded := string(buf[:n])

	stemLen := 0
	isEd := false
	if strings.HasSuffix(folded, "ing") {
		stemLen = n - 3
		if stemLen < 2 {
			return false
		}
	} else if strings.HasSuffix(folded, "ed") {
		stemLen = n - 2
		if stemLen < 3 {
			return false
		}
		isEd = true
	} else {
		return false
	}

	if isEd {
		allHex := true
		for i := 0; i < n; i++ {
			if folded[i] < 'a' || folded[i] > 'f' {
				allHex = false
				break
			}
		}
		if allHex {
			return false
		}
	}

	stemHasVowel := false
	consecSame := 1
	consecCons := 0
	consecVowels := 0
	for i := 0; i < n; i++ {
		c := folded[i]
		if i > 0 {
			if c == folded[i-1] {
				consecSame++
				if consecSame >= 4 {
					return false
				}
			} else {
				consecSame = 1
			}
		}
		isStrictVowel := c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u'
		isVowelOrY := isStrictVowel || c == 'y'
		if i < stemLen && isVowelOrY {
			stemHasVowel = true
		}
		if isVowelOrY {
			consecCons = 0
		} else {
			consecCons++
			if consecCons >= 5 {
				return false
			}
		}
		if isStrictVowel {
			consecVowels++
			if consecVowels >= 5 {
				return false
			}
		} else {
			consecVowels = 0
		}
	}
	if !stemHasVowel {
		return false
	}

	for _, banned := range []string{
		"pass", "pwd", "secret", "token", "apikey", "cookie", "cred",
		"bearer", "priv", "jwt", "key", "cipher", "digest", "hmac",
		"opaque", "hunter", "qwerty",
	} {
		if strings.Contains(folded, banned) {
			return false
		}
	}
	return true
}

func isLowEntropyStatusLiteral(raw string) bool {
	if len(raw) < 2 || len(raw) > 16 {
		return false
	}
	switch strings.ToLower(raw) {
	case "enabled", "disabled", "active", "inactive",
		"true", "false", "yes", "no", "on", "off",
		"none", "auto", "null",
		"required", "optional", "prompt", "default", "inherit",
		"always", "never", "enable", "disable", "manual",
		"unset", "unknown", "nil", "undefined", "empty", "anonymous",
		"guest", "allow", "deny", "forbidden", "exempt", "bypassing", "bypassed",
		"skip", "ignore", "force", "ask",
		"strict", "lax", "idle", "ready",
		"open", "ok",
		"valid", "invalid", "automatic", "custom", "standard", "simple",
		"normal", "basic", "implicit", "explicit", "passive", "silent",
		"interactive", "public", "local", "remote", "static", "dynamic",
		"legacy", "system", "builtin",
		"external", "internal", "readonly", "readwrite",
		"persistent", "ephemeral", "temporary", "permanent",
		"infinite",
		"available", "unavailable",
		"healthy", "unhealthy",
		"complete",
		"busy",
		"fresh", "stale", "current",
		"success", "timeout", "timedout",
		"offline", "online", "bound", "unbound",
		"maintenance", "obsolete",
		"reset", "absent", "present", "found",
		"error", "info", "debug", "verbose", "quiet",
		// Standard auth protocols and schemes
		"negotiate", "ntlm", "ntlmv1", "ntlmv2", "digest", "kerberos", "kerberos5", "krb5",
		"spnego", "gssapi", "oauth", "oauth1", "oauth2", "oidc", "openid", "saml", "saml1", "saml2",
		"ldap", "ldaps", "mtls", "tls", "ssl", "pki", "x509", "jwt", "jws", "jwe",
		"bearer", "apikey", "hmac", "scram", "cram", "plain", "login",
		"sso", "mfa", "2fa", "otp", "totp", "hotp", "fido", "fido2", "webauthn", "passkey", "u2f",
		"radius", "tacacs", "pam", "aws4", "sigv4", "pkce", "form",
		"cookie", "session", "token", "certificate", "cert", "mutual",
		"windows", "ad", "adfs", "azuread",
		"entra", "okta", "auth0", "cognito", "keycloak", "cas", "wsfed",
		"pap", "chap", "eap", "peap", "mschap", "mschapv2", "ssh", "pgp", "gpg",
		"hawk", "dpop", "gnap", "spiffe", "spire",
		// Bounded compound status enums
		"read-only", "read_only", "read-write", "read_write",
		"in-progress", "in_progress", "timed-out", "timed_out",
		"not-found", "not_found", "not-ready", "not_ready",
		"not-set", "not_set", "opt-in", "opt_in", "opt-out", "opt_out",
		"mutual-tls", "mutual_tls", "client-cert", "client_cert",
		"fail-open", "fail_open", "fail-closed", "fail_closed",
		"pre-auth", "pre_auth", "no-auth", "no_auth",
		"non-interactive", "non_interactive":
		return true
	}
	return isBoundedParticipleStatusLiteral(raw)
}

func isLowEntropyNumericLiteral(raw string) bool {
	if len(raw) == 0 {
		return false
	}
	i := 0
	if raw[i] == '+' || raw[i] == '-' {
		i++
	}
	if i >= len(raw) {
		return false
	}
	// Standard radix integers (strictly bounded to prevent hex/binary key leaks; no '%' allowed)
	if i+2 <= len(raw) && raw[i] == '0' &&
		(raw[i+1] == 'x' || raw[i+1] == 'X' || raw[i+1] == 'b' ||
			raw[i+1] == 'B' || raw[i+1] == 'o' || raw[i+1] == 'O') {
		baseChar := raw[i+1]
		i += 2
		if i >= len(raw) {
			return false
		}
		isRadixDigit := func(c byte) bool {
			switch baseChar {
			case 'b', 'B':
				return c == '0' || c == '1'
			case 'o', 'O':
				return c >= '0' && c <= '7'
			default:
				return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')
			}
		}
		maxDigits := 8
		switch baseChar {
		case 'b', 'B':
			maxDigits = 16
		case 'o', 'O':
			maxDigits = 11
		}
		digits := 0
		prevDigit := false
		for i < len(raw) {
			c := raw[i]
			if isRadixDigit(c) {
				digits++
				if digits > maxDigits {
					return false
				}
				prevDigit = true
				i++
			} else if c == '_' && prevDigit && i+1 < len(raw) && isRadixDigit(raw[i+1]) {
				prevDigit = false
				i++
			} else {
				return false
			}
		}
		return digits >= 1 && digits <= maxDigits
	}
	if len(raw) > 20 {
		return false
	}
	end := len(raw)
	if end > i && raw[end-1] == '%' {
		end--
	}
	if i >= end {
		return false
	}
	intDigits := 0
	usedComma := false
	usedUnderscore := false
	prevDigit := false
	for i < end {
		c := raw[i]
		if c >= '0' && c <= '9' {
			intDigits++
			prevDigit = true
			i++
		} else if c == '_' && !usedComma && prevDigit && i+1 < end && raw[i+1] >= '0' && raw[i+1] <= '9' {
			usedUnderscore = true
			prevDigit = false
			i++
		} else if c == ',' && !usedUnderscore && !usedComma && intDigits >= 1 && intDigits <= 3 {
			usedComma = true
			for i < end && raw[i] == ',' {
				i++
				if i+3 > end ||
					raw[i] < '0' || raw[i] > '9' ||
					raw[i+1] < '0' || raw[i+1] > '9' ||
					raw[i+2] < '0' || raw[i+2] > '9' {
					return false
				}
				i += 3
				intDigits += 3
				if i < end && ((raw[i] >= '0' && raw[i] <= '9') || raw[i] == '_') {
					return false
				}
			}
			break
		} else {
			break
		}
	}
	fracDigits := 0
	if i < end && raw[i] == '.' {
		i++
		prevDigit = false
		for i < end {
			c := raw[i]
			if c >= '0' && c <= '9' {
				fracDigits++
				prevDigit = true
				i++
			} else if c == '_' && !usedComma && prevDigit && i+1 < end && raw[i+1] >= '0' && raw[i+1] <= '9' {
				prevDigit = false
				i++
			} else {
				break
			}
		}
	}
	if intDigits+fracDigits == 0 {
		return false
	}
	if i < end && (raw[i] == 'e' || raw[i] == 'E') {
		i++
		if i < end && (raw[i] == '+' || raw[i] == '-') {
			i++
		}
		expDigits := 0
		prevDigit = false
		for i < end {
			c := raw[i]
			if c >= '0' && c <= '9' {
				expDigits++
				prevDigit = true
				i++
			} else if c == '_' && !usedComma && prevDigit && i+1 < end && raw[i+1] >= '0' && raw[i+1] <= '9' {
				prevDigit = false
				i++
			} else {
				break
			}
		}
		if expDigits == 0 || expDigits > 4 {
			return false
		}
	}
	return i == end
}

func isMetricWord(w string) bool {
	switch w {
	case "max", "min", "count", "total", "num", "avg",
		"limit", "size", "budget", "window", "length", "len",
		"quota", "timeout", "retries", "retry":
		return true
	}
	return false
}

func hasMetricPrefix(baseWords []string) bool {
	for i := 0; i+1 < len(baseWords); i++ {
		if isMetricWord(baseWords[i]) {
			return true
		}
	}
	return false
}

func hasPolicyPrefix(baseWords []string) bool {
	for i := 0; i+1 < len(baseWords); i++ {
		if baseWords[i] == "policy" {
			return true
		}
	}
	return false
}

func isSecurityCodePrefix(w string) bool {
	switch w {
	case "auth", "pass", "access", "secret", "oauth", "security",
		"verify", "authorization", "verification", "recovery",
		"otp", "totp", "mfa", "backup", "reset", "confirmation",
		"confirm", "invite", "invitation", "activation", "activate",
		"unlock", "login", "signin", "signup", "redeem", "pin",
		"pairing", "pair", "enroll", "enrollment", "challenge",
		"onetime", "2fa", "twofactor":
		return true
	}
	return false
}

// isSensitiveCoreWords returns:
//
//	0 = not sensitive
//	1 = weak/context-sensitive (*Auth / *Session / flag-ambiguous derived; stripped unless value is a low-entropy status/boolean literal)
//	2 = weak metric-prefixed (*Auth / *Session / *Token / *Cookie with metric/policy prefix, or bare plural "tokens"/"cookies"/"sessions"; stripped unless value is a low-entropy status or numeric literal)
//	3 = strong sensitive credential key (always stripped, even for boolean literals)
//	4 = value-carrier-suffixed sensitive key (stripped unless value is a strict boolean literal true/false/yes/no/on/off)
func isSensitiveCoreWords(rawWords, baseWords []string, allowValueRoot bool) int {
	n := len(baseWords)
	if n == 0 {
		return 0
	}
	last := baseWords[n-1]
	rawLast := rawWords[n-1]

	// Exact single-word roots (e.g. bare auth, session, pat; also authValue/sessionValue after suffix strip).
	if n == 1 {
		switch last {
		case "auth", "session", "pat":
			return 3
		case "sessions":
			if !allowValueRoot {
				return 2
			}
			return 3
		}
	}

	// "pass" root only when carrying a value/hash suffix (e.g. passHash, userPassHash, dbPassValue).
	if allowValueRoot && last == "pass" {
		return 3
	}

	// Rule 1: Sensitive terminal word (with metric/count/policy-prefix guard on "token"/"tokens"/"cookie"/"cookies").
	switch last {
	case "password", "passwords", "passwd", "pwd", "passphrase", "passphrases",
		"passcode", "passcodes", "secret", "secrets", "credential", "credentials",
		"apikey", "apikeys", "privatekey", "privatekeys", "authcode", "sessionid",
		"jsessionid", "csrftoken", "clientsecret", "accesstoken", "refreshtoken",
		"authtoken", "sessiontoken", "bearertoken", "bearerjwt", "idtoken",
		"oauthtoken", "authorization", "bearer", "jwt", "oauth", "csrf", "sid",
		"secretkey", "signingkey", "signingsecret", "masterkey",
		"encryptionkey", "webhooksecret", "privatetoken":
		return 3
	case "token", "tokens", "cookie", "cookies":
		if !allowValueRoot && n == 1 && (last == "tokens" || last == "cookies") {
			return 2
		}
		if n >= 2 && (hasPolicyPrefix(baseWords) || hasMetricPrefix(baseWords)) {
			return 2
		}
		return 3
	}
	if strings.HasSuffix(last, "codes") && len(last) > 5 && isSecurityCodePrefix(last[:len(last)-5]) {
		return 3
	}
	if strings.HasSuffix(last, "code") && len(last) > 4 && isSecurityCodePrefix(last[:len(last)-4]) {
		return 3
	}
	if isUnseparatedSensitiveCompound(rawLast) {
		return 3
	}

	// Rule 2: Sensitive compound "*Key" / "*Keys" (excludes plain "key", "hotkey", "shortcutKey", "primaryKey", etc.).
	if (last == "key" || last == "keys") && n >= 2 {
		switch baseWords[n-2] {
		case "api", "access", "private", "secret", "signing", "master",
			"encryption", "encrypt", "decrypt", "app", "auth", "session",
			"client", "ssh", "gpg", "pgp", "rsa", "tls", "ssl", "license",
			"consumer", "service", "webhook", "oauth", "jwt", "bearer",
			"csrf", "token", "hmac", "aes", "cipher", "recovery", "shared",
			"sdk", "admin", "pass", "mail", "smtp", "imap", "db", "proxy",
			"account":
			return 3
		}
	}

	// Rule 3: Sensitive "*Code"/"*Codes", "*Id", "cf_clearance", and context-sensitive "*Auth"/"*Session"/"*Sessions" compounds.
	if n >= 2 {
		prev := baseWords[n-2]
		switch last {
		case "code", "codes":
			if isSecurityCodePrefix(prev) {
				return 3
			}
			if n >= 3 && ((baseWords[n-3] == "one" && prev == "time") || (baseWords[n-3] == "two" && prev == "factor")) {
				return 3
			}
		case "id":
			switch prev {
			case "session", "jsession":
				return 3
			}
		case "clearance":
			if prev == "cf" {
				return 3
			}
		case "policy":
			switch prev {
			case "cookie", "cookies", "token", "tokens":
				return 2
			}
		case "auth", "session", "sessions":
			if hasMetricPrefix(baseWords) {
				return 2
			}
			if allowValueRoot {
				return 3
			}
			return 1
		}
	}
	return 0
}

func isSensitiveAssignIdent(ident string) int {
	if ident == "" {
		return 0
	}
	words := splitIdentWords(ident)
	if len(words) == 0 {
		return 0
	}
	n := len(words)
	baseWords := make([]string, n)
	for i, w := range words {
		baseWords[i] = stripTrailingDigits(w)
	}

	// Strip trailing version tokens/groups (e.g. accessTokenV2, accessTokenVer2, accessTokenVersion2,
	// accessTokenRev2, accessTokenV2_0, accessTokenRelease2, accessTokenBuild7, accessTokenV2Beta, accessTokenVer2Final).
	for {
		nextN := stripOneVersionSuffix(words, n)
		if nextN == n {
			break
		}
		n = nextN
	}

	if level := isSensitiveCoreWords(words[:n], baseWords[:n], false); level > 0 {
		return level
	}

	// Iteratively strip chained value-carrying suffixes and interleaved version tokens,
	// then reuse core sensitive-root rules (preserving metric/count/policy guards).
	m := n
	strippedValueSuffix := false
	outermostSuffix := ""
	for m >= 2 {
		if nextM := stripOneVersionSuffix(words, m); nextM < m {
			m = nextM
			continue
		}
		if isValueSuffixWord(words[m-1], baseWords[m-1]) {
			if !strippedValueSuffix {
				outermostSuffix = baseWords[m-1]
			}
			m--
			strippedValueSuffix = true
			continue
		}
		break
	}
	if strippedValueSuffix {
		if coreLevel := isSensitiveCoreWords(words[:m], baseWords[:m], true); coreLevel > 0 {
			if coreLevel == 2 {
				return 2
			}
			if isFlagAmbiguousValueSuffix(outermostSuffix) {
				return 1
			}
			return 4
		}
	}
	return 0
}

func IsSensitiveValueString(value string) bool {
	if len(value) < 6 {
		return false
	}
	lower := strings.ToLower(value)

	// 1. DPAPI / PEM / private key markers
	if strings.Contains(lower, "dpapi:") ||
		strings.Contains(value, "AQAAANCMnd8BFdERjHoAwE/Cl+s") ||
		strings.Contains(value, "-----BEGIN ") {
		return true
	}

	// 2. Local log / cache / temp paths
	if isLocalLogOrCachePath(value) {
		return true
	}

	// 3. HTTP Auth / Cookie / API-Key headers anywhere in string
	for _, hdr := range []string{
		"authorization:", "proxy-authorization:", "cookie:",
		"set-cookie:", "x-api-key:", "x-auth-token:", "x-access-token:",
	} {
		pos := 0
		for {
			idx := strings.Index(lower[pos:], hdr)
			if idx < 0 {
				break
			}
			absIdx := pos + idx
			if absIdx == 0 || !isIdentByte(lower[absIdx-1]) {
				j := absIdx + len(hdr)
				for j < len(lower) && (lower[j] == ' ' || lower[j] == '\t') {
					j++
				}
				if j+3 <= len(lower) {
					return true
				}
			}
			pos = absIdx + len(hdr)
		}
	}
	for _, scheme := range []string{"bearer ", "basic "} {
		pos := 0
		for {
			idx := strings.Index(lower[pos:], scheme)
			if idx < 0 {
				break
			}
			absIdx := pos + idx
			if absIdx == 0 || !isIdentByte(lower[absIdx-1]) {
				j := absIdx + len(scheme)
				for j < len(lower) && (lower[j] == ' ' || lower[j] == '\t') {
					j++
				}
				tokLen := 0
				for j+tokLen < len(value) && value[j+tokLen] != ' ' && value[j+tokLen] != '\t' && value[j+tokLen] != '\r' && value[j+tokLen] != '\n' {
					tokLen++
				}
				if tokLen >= 4 {
					return true
				}
			}
			pos = absIdx + len(scheme)
		}
	}

	// 4. Known API / OAuth / Cloud / JWT token formats (prefix or embedded)
	if hasTokenPrefix(value, "sk-", 6) || hasTokenPrefix(value, "ghp_", 6) ||
		hasTokenPrefix(value, "gho_", 6) || hasTokenPrefix(value, "ghu_", 6) ||
		hasTokenPrefix(value, "ghs_", 6) || hasTokenPrefix(value, "ghr_", 6) ||
		hasTokenPrefix(value, "github_pat_", 6) ||
		hasTokenPrefix(value, "xoxb-", 6) || hasTokenPrefix(value, "xoxp-", 6) ||
		hasTokenPrefix(value, "xoxa-", 6) || hasTokenPrefix(value, "xoxr-", 6) ||
		hasTokenPrefix(value, "AIza", 10) || hasTokenPrefix(value, "AKIA", 12) ||
		hasTokenPrefix(value, "ASIA", 12) {
		return true
	}
	for pos := 0; ; {
		idx := strings.Index(value[pos:], "eyJ")
		if idx < 0 {
			break
		}
		absIdx := pos + idx
		if absIdx == 0 || !isIdentByte(value[absIdx-1]) {
			if d1 := strings.IndexByte(value[absIdx+3:], '.'); d1 > 1 {
				d1Abs := absIdx + 3 + d1
				if d2 := strings.IndexByte(value[d1Abs+1:], '.'); d2 > 3 && d1Abs+1+d2+2 < len(value) {
					return true
				}
			}
		}
		pos = absIdx + 3
	}

	// 5. Key=Value / Key:Value / ENV_VAR=Value / camelCase credential assignments anywhere in string
	// Scans original-case value to preserve camelCase / PascalCase word boundaries.
	// Supports '=', ':', ':=', '||=', '+=', '??=', '&&=', optional/escaped quotes around key/value, and '-', '_', '.' separators.
	for i := 0; i < len(value); i++ {
		if value[i] != '=' && value[i] != ':' {
			continue
		}
		if value[i] == ':' && i+2 < len(value) && value[i+1] == '/' && value[i+2] == '/' {
			continue
		}
		assignEnd := i + 1
		if value[i] == ':' && i+1 < len(value) && value[i+1] == '=' {
			assignEnd = i + 2
		}
		endIdent := i
		if value[i] == '=' {
			if endIdent >= 3 && value[endIdent-1] == '>' && value[endIdent-2] == '>' && value[endIdent-3] == '>' {
				endIdent -= 3
			} else if endIdent >= 2 && ((value[endIdent-1] == '|' && value[endIdent-2] == '|') ||
				(value[endIdent-1] == '?' && value[endIdent-2] == '?') ||
				(value[endIdent-1] == '&' && value[endIdent-2] == '&') ||
				(value[endIdent-1] == '<' && value[endIdent-2] == '<') ||
				(value[endIdent-1] == '>' && value[endIdent-2] == '>') ||
				(value[endIdent-1] == '*' && value[endIdent-2] == '*')) {
				endIdent -= 2
			} else if endIdent >= 1 {
				switch value[endIdent-1] {
				case '+', '-', '*', '/', '%', '&', '|', '^':
					endIdent--
				}
			}
		}
		for endIdent > 0 && (value[endIdent-1] == ' ' || value[endIdent-1] == '\t') {
			endIdent--
		}
		if endIdent > 0 && isQuoteByte(value[endIdent-1]) {
			endIdent--
			for endIdent > 0 && value[endIdent-1] == '\\' {
				endIdent--
			}
		}
		startIdent := endIdent
		for startIdent > 0 && isAssignIdentByte(value[startIdent-1]) {
			startIdent--
		}
		ident := value[startIdent:endIdent]
		if sensLevel := isSensitiveAssignIdent(ident); sensLevel > 0 {
			vPos := assignEnd
			for vPos < len(value) && (value[vPos] == ' ' || value[vPos] == '\t') {
				vPos++
			}
			if vPos >= len(value) {
				continue
			}
			bsCount := 0
			for vPos+bsCount < len(value) && value[vPos+bsCount] == '\\' {
				bsCount++
			}
			vLen := 0
			valStart := vPos
			valEnd := vPos
			if vPos+bsCount < len(value) && isQuoteByte(value[vPos+bsCount]) {
				quote := value[vPos+bsCount]
				p := vPos + bsCount + 1
				valStart = p
				for p < len(value) && value[p] != '\r' && value[p] != '\n' {
					if value[p] == '\\' {
						k := 0
						for p+k < len(value) && value[p+k] == '\\' {
							k++
						}
						if p+k < len(value) && value[p+k] == quote {
							if bsCount == 0 {
								if k%2 == 1 {
									p += k + 1
									vLen += k/2 + 1
									continue
								}
								vLen += k / 2
								break
							}
							if k <= bsCount {
								break
							}
							p += k + 1
							vLen++
							continue
						}
						if bsCount == 0 && p+1 < len(value) {
							p += 2
							vLen++
						} else {
							p += k
							vLen += k
						}
						continue
					}
					if value[p] == quote {
						break
					}
					p++
					vLen++
				}
				valEnd = p
			} else {
				for vPos+vLen < len(value) {
					c := value[vPos+vLen]
					if isDlpSpaceByte(c) || isQuoteByte(c) || c == '&' || c == ';' || c == ',' || c == '}' || c == ']' || c == ')' {
						break
					}
					vLen++
				}
				valEnd = vPos + vLen
			}
			if vLen >= 3 {
				rawVal := value[valStart:valEnd]
				if sensLevel == 3 {
					return true
				}
				if sensLevel == 4 {
					if !isStrictBooleanLiteral(rawVal) {
						return true
					}
				} else if sensLevel == 2 {
					if !isLowEntropyStatusLiteral(rawVal) && !isLowEntropyNumericLiteral(rawVal) {
						return true
					}
				} else if !isLowEntropyStatusLiteral(rawVal) {
					return true
				}
			}
		}
	}

	// 6. URL embedded credentials (://user:pass@) or private/auth query params
	if idx := strings.Index(lower, "://"); idx >= 0 {
		rest := lower[idx+3:]
		slash := strings.IndexByte(rest, '/')
		at := strings.IndexByte(rest, '@')
		if at >= 0 && (slash < 0 || at < slash) {
			if colon := strings.IndexByte(rest, ':'); colon >= 0 && colon < at {
				return true
			}
		}
		for _, q := range []string{
			"/private-", "?token=", "&token=", "#token=",
			"?access_token=", "&access_token=", "#access_token=",
			"?refresh_token=", "&refresh_token=", "?id_token=", "&id_token=",
			"?auth_token=", "&auth_token=", "?key=", "&key=",
			"?apikey=", "&apikey=", "?api_key=", "&api_key=",
			"?secret=", "&secret=", "?password=", "&password=",
			"?passwd=", "&passwd=", "?auth=", "&auth=",
			"?auth_code=", "&auth_code=", "?sig=", "&sig=",
			"?signature=", "&signature=", "?session=", "&session=",
			"?sid=", "&sid=", "?cookie=", "&cookie=",
		} {
			if strings.Contains(lower, q) {
				return true
			}
		}
	}
	return false
}

func containsSensitiveTextInAny(v any) bool {
	switch x := v.(type) {
	case string:
		return IsSensitiveValueString(x)
	case []any:
		for _, el := range x {
			if containsSensitiveTextInAny(el) {
				return true
			}
		}
	case map[string]any:
		for k, val := range x {
			if IsSensitiveKeyName(k) || containsSensitiveTextInAny(val) {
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
		case "id", "name", "label", "provider", "site", "agent", "enabled", "endpoint", "baseurl", "url", "currency", "model", "fivehour", "weekly", "refreshminutes":
			return true
		}
		return false
	case "calendarsources":
		switch k {
		case "id", "name", "label", "provider", "kind", "username", "enabled", "url", "color", "refreshminutes", "leadminutes":
			return true
		}
		return false
	case "mailaccounts":
		switch k {
		case "id", "name", "label", "provider", "enabled", "host", "imaphost", "server", "port", "imapport", "usetls", "folder", "mailbox", "address", "email", "username":
			return true
		}
		return false
	default:
		return true
	}
}

func isDeclarativeSpecSchemaKeyPath(prefix, key string) bool {
	if key != "key" {
		return false
	}
	const needle = "declarativeSpec."
	var tail string
	if strings.HasPrefix(prefix, needle) {
		tail = prefix[len(needle):]
	} else if idx := strings.LastIndex(prefix, "."+needle); idx >= 0 {
		tail = prefix[idx+1+len(needle):]
	} else {
		return false
	}
	isBracketedIndex := func(s string) bool {
		if len(s) < 3 || s[0] != '[' || s[len(s)-1] != ']' {
			return false
		}
		for i := 1; i+1 < len(s); i++ {
			if s[i] < '0' || s[i] > '9' {
				return false
			}
		}
		return true
	}
	if strings.HasPrefix(tail, "settings") && isBracketedIndex(tail[len("settings"):]) {
		return true
	}
	if strings.HasPrefix(tail, "actions") {
		rest := tail[len("actions"):]
		if isBracketedIndex(rest) {
			return true
		}
		if len(rest) >= 2 && rest[0] == '.' {
			actionID := rest[1:]
			if !strings.ContainsAny(actionID, ".[]") {
				return true
			}
		}
	}
	return false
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
		slices.Sort(keys)
		for _, k := range keys {
			val := x[k]
			fullPath := k
			if prefix != "" {
				fullPath = prefix + "." + k
			}
			valStr, isStr := val.(string)
			keyExempt := isDeclarativeSpecSchemaKeyPath(prefix, k)
			if (!keyExempt && IsSensitiveKeyName(k)) || (isStr && IsSensitiveValueString(valStr)) {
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
					slices.Sort(ekeys)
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
	slices.Sort(cats)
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

func isResolvedPathContained(baseResolved, targetResolved string) bool {
	if targetResolved == baseResolved {
		return true
	}
	if len(targetResolved) <= len(baseResolved) {
		return false
	}
	if !strings.HasPrefix(targetResolved, baseResolved) {
		return false
	}
	return strings.HasSuffix(baseResolved, "/") || targetResolved[len(baseResolved)] == '/'
}

func safeDataSubpath(dataDir, rel string) (string, bool) {
	if strings.TrimSpace(dataDir) == "" || !isSafeRelativeSubpath(rel) {
		return "", false
	}
	base := filepath.Clean(dataDir)
	if isSymlinkOrReparsePath(base) {
		return "", false
	}
	normRel := strings.ReplaceAll(rel, `\`, "/")
	cand := filepath.Clean(filepath.Join(base, filepath.FromSlash(normRel)))
	relOut, err := filepath.Rel(base, cand)
	if err != nil || relOut == "." || strings.HasPrefix(relOut, "..") {
		return "", false
	}

	// Walk every path component under dataDir and reject symlinks, junctions/reparse points, or hardlinked files.
	segs := strings.Split(normRel, "/")
	cur := base
	deepestExisting := base
	for i, seg := range segs {
		cur = filepath.Join(cur, seg)
		if isSymlinkOrReparsePath(cur) {
			return "", false
		}
		info, lErr := os.Lstat(cur)
		if lErr == nil {
			isLast := i == len(segs)-1
			if !isLast {
				if !info.IsDir() {
					return "", false
				}
			} else if info.Mode().IsRegular() && isHardlinkedRegularFile(cur) {
				return "", false
			}
			deepestExisting = cur
		}
	}

	if _, statErr := os.Stat(base); statErr == nil {
		baseRes, bErr := resolveFinalPathForContainment(base)
		deepRes, dErr := resolveFinalPathForContainment(deepestExisting)
		if bErr != nil || dErr != nil || !isResolvedPathContained(baseRes, deepRes) {
			return "", false
		}
	}
	return cand, true
}

func isDigitsOnly(s string) bool {
	if len(s) == 0 || len(s) > 10 {
		return false
	}
	for i := 0; i < len(s); i++ {
		if s[i] < '0' || s[i] > '9' {
			return false
		}
	}
	return true
}

func isValidStagingName(name string) bool {
	if !strings.HasPrefix(name, "stage-") || !strings.HasSuffix(name, ".bin") {
		return false
	}
	return isDigitsOnly(name[6 : len(name)-4])
}

func isValidBackupName(name string) bool {
	if !strings.HasPrefix(name, "bak-") || !strings.HasSuffix(name, ".bak") {
		return false
	}
	return isDigitsOnly(name[4 : len(name)-4])
}

// AllowedSubsystemDataFiles 与 C++ config_backup.h kAllowedSubsystemDataFiles 保持 1:1 一致。
var AllowedSubsystemDataFiles = []string{
	"todos.json",
	"timers.json",
	"workflows.json",
	"focus-stats.json",
	"screen-time.json",
	"rules.json",
	"usage.json",
	"extensions-v1.json",
	"history.json",
	"notification_inbox.json",
	"WidgetStudio/drafts.json",
}

func IsAllowedSubsystemDataFile(name string) bool {
	for _, allowed := range AllowedSubsystemDataFiles {
		if name == allowed {
			return true
		}
	}
	return false
}

func isAllowedMigrationTarget(rel string) bool {
	norm := strings.ReplaceAll(rel, `\`, "/")
	switch norm {
	case "settings.json", "preferences.json", "clipboard_history.json":
		return true
	}
	if IsAllowedSubsystemDataFile(norm) {
		return true
	}
	const imgPrefix = "clipboard_images/"
	if strings.HasPrefix(norm, imgPrefix) {
		fileName := norm[len(imgPrefix):]
		if !isSafeRelativeSubpath(fileName) || strings.Contains(fileName, "/") || strings.Contains(fileName, `\`) {
			return false
		}
		return isAllowedImageExtension(fileName)
	}
	return false
}

func readFileLimited(path string, maxBytes int) ([]byte, error) {
	if isSymlinkOrReparsePath(path) {
		return nil, errors.New("目标文件为符号链接或重解析点，拒绝读取")
	}
	if isHardlinkedRegularFile(path) {
		return nil, errors.New("目标文件为硬链接，拒绝读取")
	}
	info, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() {
		return nil, errors.New("目标不是普通文件")
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	data, err := io.ReadAll(io.LimitReader(f, int64(maxBytes)+1))
	if err != nil {
		return nil, err
	}
	if len(data) > maxBytes {
		return nil, fmt.Errorf("文件大小超过 %d 字节上限", maxBytes)
	}
	return data, nil
}

func readExternalBackupFileLimited(path string, maxBytes int) ([]byte, error) {
	if isSymlinkOrReparsePath(path) {
		return nil, errors.New("禁止读取符号链接或重解析点备份文件")
	}
	info, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() {
		return nil, errors.New("备份文件不是普通文件")
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	data, err := io.ReadAll(io.LimitReader(f, int64(maxBytes)+1))
	if err != nil {
		return nil, err
	}
	if len(data) > maxBytes {
		return nil, errors.New("备份文件超过 16 MB 上限")
	}
	return data, nil
}

func atomicWriteBytes(path string, data []byte) error {
	if len(data) > MaxBackupBytes {
		return errors.New("写入数据超过 16 MB 上限")
	}
	dir := filepath.Dir(path)
	if _, err := os.Lstat(dir); err == nil && isSymlinkOrReparsePath(dir) {
		return errors.New("目标父目录为符号链接或重解析点，拒绝写入")
	}
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	if isSymlinkOrReparsePath(dir) {
		return errors.New("目标父目录为符号链接或重解析点，拒绝写入")
	}
	if isSymlinkOrReparsePath(path) {
		return errors.New("目标文件为符号链接或重解析点，拒绝覆盖")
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

// RecoverPendingBackupTransaction 在启动或加载配置前严格校验并回滚上次崩溃遗留的未提交迁移事务。
// 任何版本/状态/路径/校验错误或 I/O 失败都会保留现场（绝不清空 backupDir/journal）并返回错误。
func RecoverPendingBackupTransaction(dataDir string) (MigrationRecoveryResult, error) {
	var res MigrationRecoveryResult
	if strings.TrimSpace(dataDir) == "" {
		return res, nil
	}
	if isSymlinkOrReparsePath(dataDir) {
		res.HadPendingTransaction = true
		return res, errors.New("数据目录为符号链接或重解析点，拒绝执行事务恢复")
	}
	journalPath := filepath.Join(dataDir, MigrationJournalFileName)
	stagingDir := filepath.Join(dataDir, MigrationStagingDirName)
	backupDir := filepath.Join(dataDir, MigrationBackupDirName)

	_, jErr := os.Lstat(journalPath)
	_, sErr := os.Lstat(stagingDir)
	_, bErr := os.Lstat(backupDir)
	hasJournal := jErr == nil
	hasStaging := sErr == nil
	hasBackup := bErr == nil
	if !hasJournal && !hasStaging && !hasBackup {
		return res, nil
	}

	res.HadPendingTransaction = true
	if (hasJournal && isSymlinkOrReparsePath(journalPath)) ||
		(hasStaging && isSymlinkOrReparsePath(stagingDir)) ||
		(hasBackup && isSymlinkOrReparsePath(backupDir)) {
		err := errors.New("迁移事务目录或日志为符号链接/重解析点，已保留现场并中止恢复")
		res.MessageZh = err.Error()
		return res, err
	}

	if !hasJournal {
		hasBackupFiles := false
		if hasBackup {
			if entries, err := os.ReadDir(backupDir); err == nil && len(entries) > 0 {
				hasBackupFiles = true
			}
		}
		if hasBackupFiles {
			err := errors.New("缺少迁移事务日志但检测到备份文件，已保留备份目录以便人工恢复")
			res.MessageZh = err.Error()
			return res, err
		}
		cleanupTransactionArtifacts(dataDir)
		res.Recovered = true
		res.MessageZh = "已清理空的迁移事务暂存目录"
		return res, nil
	}

	rawJournal, err := readFileLimited(journalPath, MaxBackupBytes)
	if err != nil {
		rErr := errors.New("迁移事务日志无法读取或已损坏，已保留备份现场以免丢失配置")
		res.MessageZh = rErr.Error()
		return res, rErr
	}
	parsed, pErr := parseJSONStrict(rawJournal)
	if pErr != nil {
		rErr := errors.New("迁移事务日志已损坏或截断，已保留备份现场以免丢失配置")
		res.MessageZh = rErr.Error()
		return res, rErr
	}
	jObj, ok := parsed.(map[string]any)
	if !ok {
		rErr := errors.New("迁移事务日志格式非法，已保留备份现场")
		res.MessageZh = rErr.Error()
		return res, rErr
	}

	verNum, ok := jObj["version"].(json.Number)
	if !ok {
		rErr := errors.New("迁移事务日志缺少合法版本号，已保留备份现场")
		res.MessageZh = rErr.Error()
		return res, rErr
	}
	verFloat, vErr := verNum.Float64()
	if vErr != nil || verFloat != float64(MigrationJournalVersion) {
		rErr := errors.New("迁移事务日志版本不受支持，已保留备份现场并拒绝执行恢复")
		res.MessageZh = rErr.Error()
		return res, rErr
	}

	state, ok := jObj["state"].(string)
	if !ok || (state != "committing" && state != "committed") {
		rErr := errors.New("迁移事务日志包含未识别的状态，已保留备份现场并拒绝执行恢复")
		res.MessageZh = rErr.Error()
		return res, rErr
	}

	filesRaw, ok := jObj["files"].([]any)
	if !ok || len(filesRaw) == 0 || len(filesRaw) > 128 {
		rErr := errors.New("迁移事务日志文件列表无效，已保留备份现场")
		res.MessageZh = rErr.Error()
		return res, rErr
	}

	isHexSHA256 := func(s string) bool {
		if len(s) != 64 {
			return false
		}
		for i := 0; i < len(s); i++ {
			c := s[i]
			if !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
				return false
			}
		}
		return true
	}

	type validatedEntry struct {
		rel                 string
		targetPath          string
		existedBefore       bool
		backupName          string
		backupPath          string
		backupBytes         []byte
		shouldRemovePartial bool
	}
	entries := make([]validatedEntry, 0, len(filesRaw))
	seenRels := make(map[string]bool, len(filesRaw))
	for idx, item := range filesRaw {
		fObj, ok := item.(map[string]any)
		if !ok {
			rErr := errors.New("迁移事务日志条目格式非法，已保留备份现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		relRaw, ok1 := fObj["relativePath"].(string)
		existedBefore, ok2 := fObj["existedBefore"].(bool)
		stgName, ok3 := fObj["stagingName"].(string)
		bakName, ok4 := fObj["backupName"].(string)
		stgHashRaw, ok5 := fObj["stagingSha256"].(string)
		bakHashRaw, _ := fObj["backupSha256"].(string)
		if !ok1 || !ok2 || !ok3 || !ok4 || !ok5 {
			rErr := errors.New("迁移事务日志条目缺少必填字段（含内容哈希校验），已保留备份现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		rel := strings.ReplaceAll(relRaw, `\`, "/")
		if !isAllowedMigrationTarget(rel) {
			rErr := errors.New("迁移事务日志包含不允许的目标路径，已拒绝恢复并保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		if seenRels[rel] {
			rErr := errors.New("迁移事务日志包含重复目标路径，已保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		seenRels[rel] = true

		expectedStageName := fmt.Sprintf("stage-%d.bin", idx)
		if !isValidStagingName(stgName) || stgName != expectedStageName {
			rErr := errors.New("迁移事务日志暂存文件名与条目编号不匹配，已保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		expectedStgHash := strings.ToLower(stgHashRaw)
		if !isHexSHA256(expectedStgHash) {
			rErr := errors.New("迁移事务日志暂存文件哈希格式非法，已保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}

		expectedBakName := fmt.Sprintf("bak-%d.bak", idx)
		var expectedBakHash string
		if existedBefore {
			if !isValidBackupName(bakName) || bakName != expectedBakName {
				rErr := errors.New("迁移事务日志备份文件名与条目编号不匹配，已保留现场")
				res.MessageZh = rErr.Error()
				return res, rErr
			}
			if !isHexSHA256(bakHashRaw) {
				rErr := errors.New("迁移事务日志缺少合法备份文件哈希，已保留现场")
				res.MessageZh = rErr.Error()
				return res, rErr
			}
			expectedBakHash = strings.ToLower(bakHashRaw)
		} else if bakName != "" || bakHashRaw != "" {
			rErr := errors.New("迁移事务日志备份字段与存在标志冲突，已保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		targetPath, ok := safeDataSubpath(dataDir, rel)
		if !ok {
			rErr := errors.New("迁移目标路径存在符号链接或越界风险，已拒绝恢复并保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}
		stagePath, ok := safeDataSubpath(dataDir, MigrationStagingDirName+"/"+stgName)
		if !ok {
			rErr := errors.New("迁移暂存路径存在符号链接或越界风险，已保留现场")
			res.MessageZh = rErr.Error()
			return res, rErr
		}

		var bakPath string
		var bakBytes []byte
		shouldRemovePartial := false

		if state == "committing" {
			stageBytes, err := readFileLimited(stagePath, MaxBackupBytes)
			if err != nil {
				rErr := fmt.Errorf("迁移暂存文件 %s 缺失或无法读取，拒绝执行恢复并保留现场：%w", stgName, err)
				res.MessageZh = rErr.Error()
				return res, rErr
			}
			stgSum := sha256.Sum256(stageBytes)
			if hex.EncodeToString(stgSum[:]) != expectedStgHash {
				rErr := fmt.Errorf("迁移暂存文件 %s 内容哈希与日志不符，拒绝执行恢复并保留现场", stgName)
				res.MessageZh = rErr.Error()
				return res, rErr
			}

			if existedBefore {
				bp, ok := safeDataSubpath(dataDir, MigrationBackupDirName+"/"+bakName)
				if !ok {
					rErr := errors.New("迁移备份路径存在符号链接或越界风险，已保留现场")
					res.MessageZh = rErr.Error()
					return res, rErr
				}
				bakPath = bp
				bb, err := readFileLimited(bakPath, MaxBackupBytes)
				if err != nil {
					rErr := fmt.Errorf("无法读取事务备份文件 %s，已保留备份现场以免丢失配置：%w", bakName, err)
					res.MessageZh = rErr.Error()
					return res, rErr
				}
				bakSum := sha256.Sum256(bb)
				if hex.EncodeToString(bakSum[:]) != expectedBakHash {
					rErr := fmt.Errorf("事务备份文件 %s 内容哈希与日志不符，已保留现场以免覆盖配置", bakName)
					res.MessageZh = rErr.Error()
					return res, rErr
				}
				bakBytes = bb
			} else {
				if _, err := os.Lstat(filepath.Join(backupDir, expectedBakName)); err == nil {
					rErr := errors.New("日志声明目标原本不存在但检测到对应备份文件，已保留现场")
					res.MessageZh = rErr.Error()
					return res, rErr
				}
				if _, err := os.Lstat(targetPath); err == nil {
					if isSymlinkOrReparsePath(targetPath) {
						rErr := errors.New("待清理目标为符号链接/重解析点，已中止恢复并保留现场")
						res.MessageZh = rErr.Error()
						return res, rErr
					}
					curTargetBytes, rErr := readFileLimited(targetPath, MaxBackupBytes)
					if rErr != nil {
						errOut := fmt.Errorf("无法校验待清理目标文件内容，拒绝删除并保留现场：%w", rErr)
						res.MessageZh = errOut.Error()
						return res, errOut
					}
					curSum := sha256.Sum256(curTargetBytes)
					if hex.EncodeToString(curSum[:]) != expectedStgHash {
						errOut := fmt.Errorf("目标文件 %s 内容与事务暂存文件哈希不符，拒绝删除真实配置并保留现场", rel)
						res.MessageZh = errOut.Error()
						return res, errOut
					}
					shouldRemovePartial = true
				} else if !os.IsNotExist(err) {
					errOut := fmt.Errorf("无法检查目标文件状态，已中止恢复并保留现场：%w", err)
					res.MessageZh = errOut.Error()
					return res, errOut
				}
			}
		}

		entries = append(entries, validatedEntry{
			rel:                 rel,
			targetPath:          targetPath,
			existedBefore:       existedBefore,
			backupName:          bakName,
			backupPath:          bakPath,
			backupBytes:         bakBytes,
			shouldRemovePartial: shouldRemovePartial,
		})
	}

	if state == "committed" {
		cleanupTransactionArtifacts(dataDir)
		res.Recovered = true
		res.MessageZh = "已清理上次迁移残留的临时事务文件"
		return res, nil
	}

	for _, ve := range entries {
		if ve.existedBefore {
			if err := atomicWriteBytes(ve.targetPath, ve.backupBytes); err != nil {
				rErr := fmt.Errorf("恢复原文件 %s 失败，已保留备份现场：%w", ve.rel, err)
				res.MessageZh = rErr.Error()
				return res, rErr
			}
			res.RestoredFiles = append(res.RestoredFiles, ve.rel)
		} else if ve.shouldRemovePartial {
			if isSymlinkOrReparsePath(ve.targetPath) {
				rErr := errors.New("待清理目标为符号链接/重解析点，已中止恢复并保留现场")
				res.MessageZh = rErr.Error()
				return res, rErr
			}
			if err := os.Remove(ve.targetPath); err != nil {
				rErr := fmt.Errorf("清理未完成迁移产生的文件 %s 失败，已保留备份现场：%w", ve.rel, err)
				res.MessageZh = rErr.Error()
				return res, rErr
			}
			res.RemovedPartialFiles = append(res.RemovedPartialFiles, ve.rel)
		}
	}

	cleanupTransactionArtifacts(dataDir)
	res.Recovered = true
	res.MessageZh = "检测到上次配置迁移未完成，已自动回滚并恢复原有配置与数据"
	return res, nil
}

// coreDefaultsJSON 与 C++ settings_merge.h canonicalCoreDefaultsJson() 保持同源一致。
const coreDefaultsJSON = `{
	"Language":"zh-CN",
	"Animation":true,"HoverExpand":false,"AlwaysOnTop":true,"HideWhenPaused":true,
	"ClickAnywhereExpand":true,"CompactTranslation":true,"ChineseTwoLine":true,
	"AutoCompactWidth":true,"CompactWidth":260,"AutoCompactMaxWidth":420,
	"PlayerResponseMode":"All","IgnoredSources":["Browser"],"LocalFolders":[],
	"SelectedSources":["Netease","QQMusic","Kugou","Kuwo","SodaMusic","Spotify","AppleMusic","YouTubeMusic","PotPlayer","Foobar2000","MusicBee","AIMP","SaltPlayer","LXMusic","MusicFree","Cider","YesPlayMusic"],
	"Display":"","Floating":false,"SwipeActivities":true,"TopFraction":0.015,
	"MultiMonitor":{"enabled":false,"routingMode":"Mirror","perMonitorFullscreenHide":true,"enabledDisplays":[]},
	"PluginCards":{"enabled":true,"directory":"","maxCards":8,"refreshIntervalMs":2000},
	"dockMode":"Top","dragToSideDock":true,
	"sideDock":{"edge":"Left","yRatio":0.45,"expandTrigger":"Click","coverProgressStyle":"Stroke","englishRotate90":true},
	"taskbar":{"autoAvoidIcons":true,"alignMode":"Auto","positionPct":0,"expandTrigger":"Click","showPlayerBadge":true,"coverProgressStyle":"Stroke","noLyricDisplay":{"searching":"Title","instrumental":"Title","notFound":"Title","customText":"","hideSearchingHint":false}},
	"idleFallback":{"mode":"FallbackChain","pauseGraceSeconds":15,"sessionDebounceMs":1800,"aiFailureTolerance":2,"allowWheelSwitch":true},
	"TaskbarModeEnabled":false,"TaskbarAlwaysShow":true,"TaskbarStyle":"Transparent","TaskbarDockAlign":"Auto","TaskbarPosition":0,"TaskbarWidth":340,
	"HiddenDisplay":"Strip","EdgeHoverRevealEnabled":false,"CapsuleCornerRadius":21,"AutoStart":false,
	"MusicClickOpenApp":false,"TranslationButton":true,"TimerMonoDigits":true,"NotificationClickOpenApp":true,
	"IslandResidentShowSystem":false,"IslandResidentShowDevices":false,
	"ReduceMotionEnabled":false,"ExpandedTextColor":"#FFFFFF","ExpandedComponentColor":"#A9E6CD",
	"IslandColorSource":"Content","IslandDynamicSeedColor":"#A9E6CD","IslandFontFamily":"",
	"CoverBackground":false,"ExpandedMonetEnabled":true,"LyricColorFromCover":false,"ExpandedCoverOverlay":false,
	"ClassicCapsuleMaterial":"LiquidGlass","IslandMaterial":"LiquidGlass","MiniMaterial":"LiquidGlass","MiniExpandedMaterial":"LiquidGlass","PopupMaterial":"LiquidGlass",
	"AcrylicCardFrost":40,"AcrylicCardOpacity":60,"AcrylicCapsuleFrost":40,"AcrylicCapsuleOpacity":0,
	"MusicGlowEnabled":false,"TimerGlowEnabled":false,"UpdateGlowEnabled":false,"MusicGlowMode":"Breath","MusicLyricGlow":true,
	"MailExtensionEnabled":true,"WidgetSystemEnabled":true,"WeatherAlertsEnabled":true,"WeatherCity":"",
	"StartupSignatureEnabled":true,"StartupGreetingEnabled":true,"HiddenEdgeStripEnabled":true,"DynamicColorHighContrast":false,
	"AcrylicAdjustTarget":"Card","NeteaseCdpPort":"9223","GestureTutorialSeen":false,"GesturePracticeSeen":false,
	"AutoCheckUpdatesEnabled":true,"UpdateChannel":"stable","UpdateSource":"gitcode","WeChatTaskbarWarningAccepted":false,"LocalFoldersConfigured":false,
	"ReminderPlugins":{"hydration":{"enabled":false,"minutes":60,"goalMl":2000,"dailyGoalMl":2000,"servingMl":250},"sedentary":{"enabled":false,"minutes":45}},
	"AiQuotaMonitor":{"enabled":false,"codex":false,"claude":false,"antigravity":false,"cursor":false,"codexQuestions":false,"fiveHour":20,"weekly":10,"relayCurrency":"USD"},
	"AiQuotaSources":[],
	"CalendarSync":{"enabled":false,"refreshMinutes":15,"leadMinutes":15},
	"CalendarSources":[],
	"AiSessionMonitor":{"enabled":false,"claude":true,"codex":true,"gemini":true,"activeWindowSec":600,"staleThresholdSec":600,"staleRetentionSec":1800,"approvalTimeoutSec":300,"allowApproval":true,"jumpToWindow":true},
	"DesktopWidgets":[],"DesktopWidgetSizes":{},
	"DesktopWidgetGlass":{"backdropMode":"wallpaper","refraction":0.65,"dispersion":0.35,"blur":0.55,"saturation":1.35,"specularAngle":135,"borderEnabled":true,"tintStrength":0.32,"pauseOnOccluded":true,"liveCaptureFps":30,"cornerPreset":"medium","widgetTheme":"default","marginLeft":16,"marginTop":16,"marginRight":16,"marginBottom":16,"customFontFamily":""},
	"ImAggregator":{"enabled":true,"uiaReadBody":true,"wechat":false,"qq":true,"discord":true,"telegram":true,"dingtalk":true,"feishu":true,"wecom":true,"dedupeWindowSeconds":8,"uiaTimeoutMs":350,"uiaThrottleMs":1200,"maxConversations":24},
	"WeChatMessageHintsEnabled":false,"WeComMessageHintsEnabled":true,"FeishuMessageHintsEnabled":true,"DingTalkMessageHintsEnabled":true,
	"AppEntryRemindersEnabled":false,"AppUsageRemindersEnabled":false,
	"IslandSizeMode":"Classic","IslandModuleOrder":null,"VerificationCodeEnabled":true,
	"TransportTheme":"Layered","MusicExpandedLayout":"Console","MusicCardMode":"Split","ProgressBarStyle":"Normal","ProgressBarThumb":"Pill","ProgressBarThumbEnabled":false,"ProgressBarThumbSpin":false,
	"LyricEmojiEnabled":false,"LyricSnowEnabled":false,"LyricPetalsEnabled":false,"LyricStarsEnabled":false,
	"Translation":true,"WordHighlight":true,"LyricTransition":"Slide","LyricWordMotion":"None","LyricProgressColor":"#DDF6FF","FontSize":14,
	"HideIslandWhenFullscreen":true,"IslandKeepVisibleEnabled":false,"IslandResidentShowTime":true,
	"IslandOpacity":100,"CenterX":0.5,"ProgressBarGlow":true,"BrowserMediaEnabled":false,"OnlineSongInfo":true,"OffsetMilliseconds":0,
	"TodoIslandEnabled":true,"TodoRemindersEnabled":true,"TodoDefaultColor":"#F3D79B",
	"QuickReminderHotkey":"",
	"IslandHotkeys":{"toggleTier":"Ctrl+Alt+F7","toggleVisibility":"Ctrl+Alt+F9","cycleActivity":"Ctrl+Alt+F10","exitApp":"Ctrl+Alt+F11","openClipboard":"","openFileShelf":"","approveAiSession":"","rejectAiSession":"","toggleFocusTimer":"","joinActiveMeeting":"","toggleWidgetPeek":""},
	"FocusPauseOnLock":false,"FocusCountUp":false,"SettingsTheme":"System","ControlCenterStartPage":"overview",
	"SettingsLightAccentColor":"#2563EB","SettingsDarkAccentColor":"#6EA8FF","ControlCenterMonetEnabled":true,
	"ControlCenterDynamicColorEnabled":false,"ControlCenterColorSource":"Content","ControlCenterCustomColor":"#9ABFE8",
	"NotificationsEnabled":true,"PauseNotifications":false,"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
	"SoundLibraryVersion":2,
	"NotificationSoundEnabled":true,"NotificationSound":"Soft","NotificationSoundPath":"","NotificationSoundSource":"Builtin","NotificationVolume":35,
	"TodoSoundEnabled":true,"TodoSound":"Bell","TodoSoundPath":"","TodoSoundSource":"Builtin","TodoVolume":45,
	"DeviceSoundEnabled":true,"DeviceSound":"Connect","DeviceSoundPath":"","DeviceSoundSource":"Builtin","DeviceVolume":55,
	"TimerSoundEnabled":true,"TimerSound":"Finish","TimerSoundPath":"","TimerSoundSource":"Builtin","TimerVolume":55,
	"HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
	"MouseConnectionRemindersEnabled":false,"KeyboardConnectionRemindersEnabled":false,
	"NotificationHistoryEnabled":true,"NotificationHistoryDays":7,"NotificationWhitelistEnabled":false,"NotificationBlacklistEnabled":false,
	"NotificationAllowedApps":["QQNT","QQ"],"NotificationBlockedApps":[],
	"FileShelfEnabled":true,"FileShelfMaxItems":24,"FileShelfTtlHours":0,"FileShelfAutoClearAfterDrag":false,
	"ClipboardHistoryEnabled":false,"ClipboardMaxItems":50,"ClipboardMaxItemBytes":65536,"ClipboardExcludeSensitive":true,"ClipboardIgnoredProcesses":[],
	"NotificationInboxEnabled":true,"NotificationInboxMaxItems":80,
	"IslandTopGap":3,"IslandDualSatellite":true,"Motion":{"Radius":30,"Duration":480,"CollapseDuration":440,"Gap":8,"Lock":false,"Spring":{"Stiffness":380,"Damping":28,"Mass":0.8}},
	"MusicCustomLayout":{"version":1,"enabled":false,"alignment":0,"gap":8,"coverSize":56,"showCover":true,"modules":[{"kind":"header","visible":true},{"kind":"lyrics","visible":true},{"kind":"translation","visible":true},{"kind":"status","visible":true},{"kind":"progress","visible":true},{"kind":"controls","visible":true}],"controls":[9,16,3,4,5,6,7],"transportTheme":"Layered","barStyle":"Normal","thumbStyle":"Pill","thumbEnabled":false,"thumbSpin":false},
	"SystemStateHintPlacement":"Island","SystemStateHintsEnabled":true,"CapsLockHintEnabled":true,"NumLockHintEnabled":true,"MicrophoneMuteHintEnabled":true,"TouchpadHintEnabled":true,
	"WorkflowModules":[{"id":"builtin-thinking","name":"整理思路","minutes":5,"kind":0},{"id":"builtin-focus","name":"专注","minutes":25,"kind":1},
	{"id":"builtin-rest","name":"休息","minutes":5,"kind":2},{"id":"builtin-review","name":"复盘","minutes":10,"kind":3},
	{"id":"builtin-move","name":"活动一下","minutes":3,"kind":4},{"id":"builtin-custom","name":"自定义","minutes":10,"kind":5}]
}`

// DefaultIslandSettingsMap 返回与 C++ defaultSettingsObject() 1:1 对齐的默认配置副本。
func DefaultIslandSettingsMap() map[string]any {
	parsed, err := parseJSONStrict([]byte(coreDefaultsJSON))
	if err != nil {
		return map[string]any{}
	}
	m, _ := parsed.(map[string]any)
	return m
}

func jsonValueKind(v any) string {
	switch v.(type) {
	case nil:
		return "null"
	case bool:
		return "bool"
	case json.Number, float64, float32, int, int64, uint64:
		return "number"
	case string:
		return "string"
	case []any, []string, [4]float64:
		return "array"
	case map[string]any:
		return "object"
	default:
		return "unknown"
	}
}

func toFloat64Value(v any) (float64, bool) {
	switch x := v.(type) {
	case json.Number:
		f, err := x.Float64()
		if err != nil || math.IsNaN(f) || math.IsInf(f, 0) {
			return 0, false
		}
		return f, true
	case float64:
		if math.IsNaN(x) || math.IsInf(x, 0) {
			return 0, false
		}
		return x, true
	case int:
		return float64(x), true
	case int64:
		return float64(x), true
	default:
		return 0, false
	}
}

func validateSettingsFieldTypes(settingsMap map[string]any) error {
	defaults := DefaultIslandSettingsMap()
	for k, v := range settingsMap {
		defVal, exists := defaults[k]
		if !exists {
			continue
		}
		if k == "IslandModuleOrder" && (v == nil || jsonValueKind(v) == "array") {
			continue
		}
		if jsonValueKind(defVal) != jsonValueKind(v) {
			return fmt.Errorf("备份文件字段 %s 类型非法", k)
		}
		if jsonValueKind(v) == "number" {
			if _, ok := toFloat64Value(v); !ok {
				return fmt.Errorf("备份文件字段 %s 数值非法", k)
			}
		}
	}
	return nil
}

func normalizeLanguageCode(lang string) string {
	switch strings.ToLower(lang) {
	case "", "zh", "zh-cn", "zh_cn", "zh-hans":
		return "zh-CN"
	case "zh-tw", "zh_tw", "zh-hk", "zh-hant":
		return "zh-TW"
	case "en", "en-us", "en_us", "en-gb":
		return "en-US"
	case "ja", "ja-jp", "ja_jp":
		return "ja-JP"
	default:
		return "zh-CN"
	}
}

// NormalizeSettingsMap 执行 Go 侧有界递归深合并、类型守卫、钳制数值范围、归一化枚举与敏感剥离，
// 语义与 C++ settings_merge::deepMergeObject 对齐。
func NormalizeSettingsMap(input map[string]any) map[string]any {
	dst := DefaultIslandSettingsMap()
	if input != nil {
		mergePartialSettingsDepth(dst, input, 0)
	}

	clampField := func(key string, lo, hi, fallback float64) {
		v, ok := toFloat64Value(dst[key])
		if !ok {
			v = fallback
		}
		if v < lo {
			v = lo
		}
		if v > hi {
			v = hi
		}
		if v == math.Trunc(v) && math.Abs(v) < 9007199254740992.0 {
			dst[key] = json.Number(strconv.FormatInt(int64(v), 10))
		} else {
			var b bytes.Buffer
			appendCanonicalFloat(&b, v)
			dst[key] = json.Number(b.String())
		}
	}

	for _, key := range canonicalNumericBoundKeys {
		b := CanonicalNumericBounds[key]
		clampField(key, b.Min, b.Max, b.Fallback)
	}
	normalizeSoundSources(dst, input)

	clampNested := func(target map[string]any, key string, b NumericBound) {
		v, ok := toFloat64Value(target[key])
		if !ok {
			v = b.Fallback
		}
		if v < b.Min {
			v = b.Min
		}
		if v > b.Max {
			v = b.Max
		}
		if v == math.Trunc(v) && math.Abs(v) < 9007199254740992.0 {
			target[key] = json.Number(strconv.FormatInt(int64(v), 10))
		} else {
			var buf bytes.Buffer
			appendCanonicalFloat(&buf, v)
			target[key] = json.Number(buf.String())
		}
	}
	if rawMotion, ok := dst["Motion"].(map[string]any); ok {
		motionObj := make(map[string]any, len(rawMotion)+1)
		for k, v := range rawMotion {
			motionObj[k] = v
		}
		for _, key := range []string{"Radius", "Duration", "CollapseDuration", "Gap"} {
			clampNested(motionObj, key, CanonicalMotionBounds[key])
		}
		if rawSpring, ok := motionObj["Spring"].(map[string]any); ok {
			springObj := make(map[string]any, len(rawSpring)+3)
			for k, v := range rawSpring {
				springObj[k] = v
			}
			for _, key := range []string{"Stiffness", "Damping", "Mass"} {
				clampNested(springObj, key, CanonicalSpringBounds[key])
			}
			motionObj["Spring"] = springObj
		} else {
			motionObj["Spring"] = map[string]any{
				"Stiffness": json.Number("380"),
				"Damping":   json.Number("28"),
				"Mass":      json.Number("0.8"),
			}
		}
		dst["Motion"] = motionObj
	}

	capBound := CanonicalNumericBounds["CapsuleCornerRadius"]
	if r, ok := toFloat64Value(dst["CapsuleCornerRadius"]); !ok || r <= 0 {
		dst["CapsuleCornerRadius"] = json.Number(strconv.FormatInt(int64(capBound.Fallback), 10))
	} else {
		if r < capBound.Min {
			r = capBound.Min
		}
		if r > capBound.Max {
			r = capBound.Max
		}
		if r == math.Trunc(r) {
			dst["CapsuleCornerRadius"] = json.Number(strconv.FormatInt(int64(r), 10))
		} else {
			var b bytes.Buffer
			appendCanonicalFloat(&b, r)
			dst["CapsuleCornerRadius"] = json.Number(b.String())
		}
	}

	if lang, ok := dst["Language"].(string); ok {
		dst["Language"] = normalizeLanguageCode(lang)
	} else {
		dst["Language"] = "zh-CN"
	}
	if ts, ok := dst["TaskbarStyle"].(string); !ok || (ts != "Transparent" && ts != "Pill") {
		dst["TaskbarStyle"] = "Transparent"
	}
	if ta, ok := dst["TaskbarDockAlign"].(string); !ok || (ta != "Free" && ta != "Auto" && ta != "Left" && ta != "Right") {
		dst["TaskbarDockAlign"] = "Auto"
	}
	// 迁移层统一收敛已移除的 Mini 枚举：HiddenDisplay=="Mini" -> "Strip"，非 "Classic" 的 IslandSizeMode -> "Classic"
	if hd, ok := dst["HiddenDisplay"].(string); !ok || (hd != "None" && hd != "Strip") {
		dst["HiddenDisplay"] = "Strip"
	}
	if sm, ok := dst["IslandSizeMode"].(string); !ok || sm != "Classic" {
		dst["IslandSizeMode"] = "Classic"
	}
	if st, ok := dst["SettingsTheme"].(string); !ok || (st != "System" && st != "Light" && st != "Dark") {
		dst["SettingsTheme"] = "System"
	}
	if mode, ok := dst["MusicCardMode"].(string); ok {
		norm, _ := NormalizeMusicCardMode(mode)
		dst["MusicCardMode"] = norm
	} else {
		dst["MusicCardMode"] = "Split"
	}
	for _, key := range IslandMaterialKeys {
		if raw, ok := dst[key].(string); ok {
			norm, _ := NormalizeIslandMaterial(raw)
			dst[key] = norm
		} else {
			dst[key] = "LiquidGlass"
		}
	}

	return StripSensitiveFields(dst, "settings", nil).(map[string]any)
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
	if err := validateSettingsFieldTypes(settingsMap); err != nil {
		return preview, nil, err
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
	var dataFilesMap map[string]any
	if dfv, exists := root["dataFiles"]; exists && dfv != nil {
		dfm, ok := dfv.(map[string]any)
		if !ok {
			return preview, nil, errors.New("备份文件 dataFiles 字段必须是 JSON 对象")
		}
		for fileName, fileVal := range dfm {
			if !IsAllowedSubsystemDataFile(fileName) {
				return preview, nil, fmt.Errorf("备份文件包含不允许迁移的数据文件：%s", fileName)
			}
			switch fileVal.(type) {
			case map[string]any, []any:
			default:
				return preview, nil, fmt.Errorf("备份数据文件 %s 内容必须是 JSON 对象或数组", fileName)
			}
		}
		if len(dfm) > 0 {
			dataFilesMap = dfm
		}
	}
	checksum, _ := root["checksum"].(string)
	if len(checksum) != 64 {
		return preview, nil, errors.New("备份文件缺少有效的 SHA-256 校验和")
	}
	expected := ComputeBackupPayloadChecksum(settingsMap, prefsMap, clipMap, dataFilesMap)
	if strings.ToLower(checksum) != expected {
		return preview, nil, errors.New("备份文件校验和不匹配，文件可能已损坏或被篡改")
	}

	preview.SchemaVersion = int(svFloat)
	preview.AppVersion = appVer
	preview.ExportedAt = exportedAt
	preview.Checksum = expected
	preview.DataFileCount = len(dataFilesMap)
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

// InspectBackupFile 限长读取并校验外部备份文件，供控制中心导入确认弹窗展示摘要。
func InspectBackupFile(srcPath string) (BackupPreview, error) {
	if strings.TrimSpace(srcPath) == "" {
		return BackupPreview{}, errors.New("备份文件路径为空")
	}
	raw, err := readExternalBackupFileLimited(srcPath, MaxBackupBytes)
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
			decoded, err := base64.StdEncoding.Strict().DecodeString(b64)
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

	if dataDir != "" && isSymlinkOrReparsePath(dataDir) {
		return res, errors.New("数据目录为符号链接或重解析点，拒绝导出")
	}

	settingsMap := DefaultIslandSettingsMap()
	if dataDir != "" {
		settingsPath, ok := safeDataSubpath(dataDir, "settings.json")
		if !ok {
			return res, errors.New("settings.json 路径不安全或为符号链接")
		}
		if raw, err := readFileLimited(settingsPath, MaxBackupBytes); err == nil {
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
		if prefsPath, ok := safeDataSubpath(dataDir, "preferences.json"); ok {
			if raw, err := readFileLimited(prefsPath, MaxBackupBytes); err == nil {
				if parsed, pErr := parseJSONStrict(raw); pErr == nil {
					if m, ok := parsed.(map[string]any); ok {
						prefsMap = m
					}
				}
			}
		}
	}

	var strippedKeys []string
	// 检测真实邮箱 DPAPI 存储（mail-account.dpapi）：绝不导出密文，仅提取非敏感元数据并生成重填提示
	hasMailboxDpapi, mailboxMeta := inspectMailboxDpapiMetadata(dataDir)
	if hasMailboxDpapi {
		strippedKeys = append(strippedKeys, "mail-account.dpapi")
	}

	cleanedSettings := StripSensitiveFields(settingsMap, "settings", &strippedKeys).(map[string]any)
	var cleanedPrefs map[string]any
	if prefsMap != nil {
		cleanedPrefs = StripSensitiveFields(prefsMap, "preferences", &strippedKeys).(map[string]any)
	}

	var clipMap map[string]any
	if opts.IncludeClipboard && dataDir != "" {
		entriesOut := make([]any, 0)
		if clipPath, ok := safeDataSubpath(dataDir, "clipboard_history.json"); ok {
			if raw, err := readFileLimited(clipPath, MaxBackupBytes); err == nil {
				if parsed, pErr := parseJSONStrict(raw); pErr == nil {
					if arr, ok := parsed.([]any); ok {
						for i, item := range arr {
							obj, ok := item.(map[string]any)
							if !ok {
								continue
							}
							if containsSensitiveTextInAny(obj) {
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
		}
		res.ClipboardEntryCount = len(entriesOut)

		imagesOut := make([]any, 0)
		if opts.IncludeClipboardImages {
			if imgDir, ok := safeDataSubpath(dataDir, "clipboard_images"); ok {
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
						fullPath, ok := safeDataSubpath(dataDir, "clipboard_images/"+name)
						if !ok {
							res.SkippedImageCount++
							continue
						}
						rawImg, err := readFileLimited(fullPath, opts.MaxSingleImageBytes)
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
		}
		res.ClipboardImageCount = len(imagesOut)
		clipMap = map[string]any{
			"entries": entriesOut,
			"images":  imagesOut,
		}
	}

	var dataFilesMap map[string]any
	if dataDir != "" {
		collected := make(map[string]any)
		for _, fileName := range AllowedSubsystemDataFiles {
			dfPath, ok := safeDataSubpath(dataDir, fileName)
			if !ok {
				continue
			}
			rawDf, err := readFileLimited(dfPath, MaxBackupBytes)
			if err != nil {
				continue
			}
			parsedDf, pErr := parseJSONStrict(rawDf)
			if pErr != nil {
				continue
			}
			switch parsedDf.(type) {
			case map[string]any, []any:
				cleanedDf := StripSensitiveFields(parsedDf, "dataFiles."+fileName, &strippedKeys)
				collected[fileName] = cleanedDf
			}
		}
		if len(collected) > 0 {
			dataFilesMap = collected
			res.DataFileCount = len(collected)
		}
	}

	cats := SummarizeStrippedCategories(strippedKeys)
	hints := BuildReenterCredentialHints(cleanedSettings, cats)
	checksum := ComputeBackupPayloadChecksum(cleanedSettings, cleanedPrefs, clipMap, dataFilesMap)

	meta := map[string]any{
		"includesClipboard":       opts.IncludeClipboard,
		"includesClipboardImages": opts.IncludeClipboardImages,
		"strippedSensitiveCount":  len(strippedKeys),
		"strippedCategories":      cats,
		"reenterCredentials":      hints,
	}
	if len(mailboxMeta) > 0 {
		meta["mailAccounts"] = mailboxMeta
	}
	root := map[string]any{
		"schemaVersion":     MigrationSchemaVersion,
		"appVersion":        MigrationAppVersion,
		"exportedAt":        time.Now().UTC().Format("2006-01-02T15:04:05Z"),
		"checksum":          checksum,
		"settings":          cleanedSettings,
		"migrationMetadata": meta,
	}
	if cleanedPrefs != nil {
		root["preferences"] = cleanedPrefs
	}
	if clipMap != nil {
		root["clipboard"] = clipMap
	}
	if dataFilesMap != nil {
		root["dataFiles"] = dataFilesMap
	}

	outBytes, err := marshalPrettyNoHTML(root)
	if err != nil {
		return res, err
	}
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
	if isSymlinkOrReparsePath(dataDir) {
		return res, errors.New("数据目录为符号链接或重解析点，拒绝导入")
	}

	// 导入前若检测到未完成事务，先执行回滚；若恢复失败则中止导入并保留现场
	if preRec, preErr := RecoverPendingBackupTransaction(dataDir); preErr != nil || (preRec.HadPendingTransaction && !preRec.Recovered) {
		if preErr != nil {
			return res, preErr
		}
		return res, errors.New("检测到未完成迁移事务且无法安全恢复，已中止本次导入")
	}

	var strippedKeys []string
	settingsClean := StripSensitiveFields(root["settings"], "settings", &strippedKeys).(map[string]any)
	settingsNormalized := NormalizeSettingsMap(settingsClean)
	var prefsClean map[string]any
	if pv, ok := root["preferences"].(map[string]any); ok {
		prefsClean = StripSensitiveFields(pv, "preferences", &strippedKeys).(map[string]any)
	}
	var clipClean map[string]any
	if cv, ok := root["clipboard"].(map[string]any); ok {
		clipClean = StripSensitiveFields(cv, "clipboard", &strippedKeys).(map[string]any)
	}
	var dataFilesClean map[string]any
	if dfv, ok := root["dataFiles"].(map[string]any); ok && len(dfv) > 0 {
		dataFilesClean = StripSensitiveFields(dfv, "dataFiles", &strippedKeys).(map[string]any)
	}

	type plannedFile struct {
		relPath string
		bytes   []byte
	}
	var plan []plannedFile
	sBytes, err := marshalPrettyNoHTML(settingsNormalized)
	if err != nil {
		return res, err
	}
	plan = append(plan, plannedFile{relPath: "settings.json", bytes: sBytes})
	if prefsClean != nil {
		pBytes, err := marshalPrettyNoHTML(prefsClean)
		if err != nil {
			return res, err
		}
		plan = append(plan, plannedFile{relPath: "preferences.json", bytes: pBytes})
	}
	if clipClean != nil {
		if entries, ok := clipClean["entries"].([]any); ok {
			cBytes, err := marshalPrettyNoHTML(entries)
			if err != nil {
				return res, err
			}
			plan = append(plan, plannedFile{relPath: "clipboard_history.json", bytes: cBytes})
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
				decoded, err := base64.StdEncoding.Strict().DecodeString(b64)
				if err != nil {
					return res, errors.New("剪贴板图片解码失败")
				}
				plan = append(plan, plannedFile{relPath: "clipboard_images/" + name, bytes: decoded})
				res.ClipboardImageRestoredCount++
			}
		}
	}
	if len(dataFilesClean) > 0 {
		names := make([]string, 0, len(dataFilesClean))
		for k := range dataFilesClean {
			names = append(names, k)
		}
		slices.Sort(names)
		for _, fileName := range names {
			if !IsAllowedSubsystemDataFile(fileName) {
				return res, fmt.Errorf("备份文件包含不允许迁移的数据文件：%s", fileName)
			}
			dfBytes, err := marshalPrettyNoHTML(dataFilesClean[fileName])
			if err != nil {
				return res, err
			}
			plan = append(plan, plannedFile{relPath: fileName, bytes: dfBytes})
			res.DataFilesRestoredCount++
		}
	}

	stagingDir, ok1 := safeDataSubpath(dataDir, MigrationStagingDirName)
	backupDir, ok2 := safeDataSubpath(dataDir, MigrationBackupDirName)
	journalPath, ok3 := safeDataSubpath(dataDir, MigrationJournalFileName)
	if !ok1 || !ok2 || !ok3 {
		return res, errors.New("迁移事务目录或日志路径不安全（检测到符号链接/重解析点）")
	}
	for _, pf := range plan {
		if !isAllowedMigrationTarget(pf.relPath) {
			return res, errors.New("迁移目标路径非法")
		}
		if _, ok := safeDataSubpath(dataDir, pf.relPath); !ok {
			return res, errors.New("迁移目标路径非法或指向符号链接/重解析点，原配置完整保留")
		}
	}
	if err := os.MkdirAll(stagingDir, 0o755); err != nil {
		return res, err
	}
	if err := os.MkdirAll(backupDir, 0o755); err != nil {
		cleanupTransactionArtifacts(dataDir)
		return res, err
	}
	if isSymlinkOrReparsePath(stagingDir) || isSymlinkOrReparsePath(backupDir) {
		cleanupTransactionArtifacts(dataDir)
		return res, errors.New("迁移事务暂存目录为符号链接/重解析点")
	}

	journal := migrationJournal{
		Version:   MigrationJournalVersion,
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
		stageSum := sha256.Sum256(pf.bytes)
		if err := atomicWriteBytes(filepath.Join(stagingDir, stageName), pf.bytes); err != nil {
			cleanupTransactionArtifacts(dataDir)
			return res, err
		}
		jf := migrationJournalFile{
			RelativePath:  pf.relPath,
			StagingName:   stageName,
			StagingSHA256: hex.EncodeToString(stageSum[:]),
		}
		if prevBytes, err := readFileLimited(targetPath, MaxBackupBytes); err == nil {
			jf.ExistedBefore = true
			jf.BackupName = fmt.Sprintf("bak-%d.bak", i)
			bakSum := sha256.Sum256(prevBytes)
			jf.BackupSHA256 = hex.EncodeToString(bakSum[:])
			if err := atomicWriteBytes(filepath.Join(backupDir, jf.BackupName), prevBytes); err != nil {
				cleanupTransactionArtifacts(dataDir)
				return res, err
			}
		} else if !errors.Is(err, os.ErrNotExist) {
			cleanupTransactionArtifacts(dataDir)
			return res, err
		}
		journal.Files = append(journal.Files, jf)
	}
	jBytes, err := marshalPrettyNoHTML(journal)
	if err != nil {
		cleanupTransactionArtifacts(dataDir)
		return res, err
	}
	if err := atomicWriteBytes(journalPath, jBytes); err != nil {
		cleanupTransactionArtifacts(dataDir)
		return res, err
	}

	for i, pf := range plan {
		if failAfterFileIndex >= 0 && i == failAfterFileIndex {
			rec, recErr := RecoverPendingBackupTransaction(dataDir)
			if recErr != nil || !rec.Recovered {
				res.TransactionRolledBack = false
				if recErr != nil {
					return res, fmt.Errorf("配置迁移中断且回滚失败，已保留事务日志与备份现场：%w", recErr)
				}
				return res, errors.New("配置迁移中断且回滚失败，已保留事务日志与备份现场")
			}
			res.TransactionRolledBack = true
			return res, errors.New("配置迁移写入中途发生中断，已自动回滚原配置")
		}
		targetPath, ok := safeDataSubpath(dataDir, pf.relPath)
		if !ok {
			rec, recErr := RecoverPendingBackupTransaction(dataDir)
			if recErr != nil || !rec.Recovered {
				res.TransactionRolledBack = false
				if recErr != nil {
					return res, fmt.Errorf("迁移目标路径非法且回滚失败，已保留现场：%w", recErr)
				}
				return res, errors.New("迁移目标路径非法且回滚失败，已保留现场")
			}
			res.TransactionRolledBack = true
			return res, errors.New("迁移目标路径非法，已自动回滚")
		}
		if err := atomicWriteBytes(targetPath, pf.bytes); err != nil {
			rec, recErr := RecoverPendingBackupTransaction(dataDir)
			if recErr != nil || !rec.Recovered {
				res.TransactionRolledBack = false
				if recErr != nil {
					return res, fmt.Errorf("配置迁移写入失败（%v）且回滚失败，已保留现场：%w", err, recErr)
				}
				return res, fmt.Errorf("配置迁移写入失败（%v）且回滚失败，已保留现场", err)
			}
			res.TransactionRolledBack = true
			return res, err
		}
	}
	cleanupTransactionArtifacts(dataDir)

	// 事务提交并清理临时产物后，逐一校验落盘的受保护配置文件；
	// 仅当磁盘文件可合法解析为 JSON 对象时才调用 ClearCorrupt 解除只读保护锁（回滚分支严禁提前解锁）。
	for _, pf := range plan {
		if pf.relPath != "settings.json" && pf.relPath != "preferences.json" {
			continue
		}
		targetPath, ok := safeDataSubpath(dataDir, pf.relPath)
		if !ok {
			continue
		}
		diskBytes, readErr := os.ReadFile(targetPath)
		if readErr != nil {
			continue
		}
		checkObj := make(map[string]any)
		if _, parseErr := UnmarshalJSONObject(diskBytes, &checkObj); parseErr == nil {
			ClearCorrupt(targetPath)
		}
	}

	mergedCats := append([]StrippedCategorySummary{}, preview.StrippedCategories...)
	mergedCats = append(mergedCats, SummarizeStrippedCategories(strippedKeys)...)
	computedHints := BuildReenterCredentialHints(settingsNormalized, mergedCats)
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
