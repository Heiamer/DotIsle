// Package diagnostics builds local-only, secret-redacted troubleshooting zip
// archives from island-core snapshots, rotated logs, panic files, and UI error
// history.
package diagnostics

import (
	"archive/zip"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"time"

	"dotisle/settings/applog"
)

// ErrorEntry records one surfaced runtime error in the Control Center drawer.
type ErrorEntry struct {
	ID        int       `json:"id"`
	Timestamp time.Time `json:"timestamp"`
	Source    string    `json:"source"`
	Message   string    `json:"message"`
	Detail    string    `json:"detail,omitempty"`
}

// BundleInput carries everything needed to assemble a local diagnostics archive.
type BundleInput struct {
	DataDir          string
	TempDir          string
	AppVersion       string
	Connected        bool
	ConnErr          string
	LastError        string
	CollectLogsReply map[string]any
	CollectLogsErr   error
	DrawerErrors     []ErrorEntry
	Now              time.Time
}

const maxLogEntryBytes = 1 << 20 // 1 MiB cap per bundled log file

var sensitiveKeyTokens = []string{
	"password",
	"passwd",
	"secret",
	"token",
	"apikey",
	"api_key",
	"authorization",
	"cookie",
	"credential",
	"mailaccount",
	"mailaccounts",
	"imap",
	"smtp",
	"aiquota",
	"quotatoken",
	"session",
	"notificationhistory",
	"notifications",
	"messagebody",
	"body",
	"otp",
	"verificationcode",
}

var textSecretPatterns = []*regexp.Regexp{
	regexp.MustCompile(`(?i)(authorization\s*[:=]\s*)(bearer\s+)?[^\s"']+`),
	regexp.MustCompile(`(?i)(bearer\s+)[A-Za-z0-9._\-+/=]{8,}`),
	regexp.MustCompile(`(?i)((?:password|passwd|secret|token|api[_-]?key|cookie|credential)\s*[:=]\s*)("[^"]*"|'[^']*'|[^\s,;]+)`),
	regexp.MustCompile(`\b(sk-[A-Za-z0-9_\-]{12,}|ghp_[A-Za-z0-9]{12,}|github_pat_[A-Za-z0-9_]{12,})\b`),
}

func isSensitiveKey(key string) bool {
	norm := strings.ToLower(strings.TrimSpace(key))
	if norm == "" {
		return false
	}
	for _, tok := range sensitiveKeyTokens {
		if strings.Contains(norm, tok) {
			return true
		}
	}
	return false
}

// SanitizeValue recursively removes sensitive keys (secrets, mail credentials,
// AI quota tokens, and notification message bodies) and redacts secret tokens
// inside string values.
func SanitizeValue(v any) any {
	switch val := v.(type) {
	case map[string]any:
		out := make(map[string]any, len(val))
		for k, item := range val {
			if isSensitiveKey(k) {
				continue
			}
			out[k] = SanitizeValue(item)
		}
		return out
	case []any:
		out := make([]any, 0, len(val))
		for _, item := range val {
			out = append(out, SanitizeValue(item))
		}
		return out
	case string:
		return SanitizeText(val)
	default:
		return v
	}
}

// SanitizeText redacts common bearer tokens, API keys, and credential assignments
// from free-form log or error strings.
func SanitizeText(text string) string {
	if text == "" {
		return ""
	}
	out := text
	for _, re := range textSecretPatterns {
		out = re.ReplaceAllStringFunc(out, func(match string) string {
			sub := re.FindStringSubmatchIndex(match)
			if len(sub) >= 4 && sub[2] >= 0 && sub[3] >= 0 && sub[3] <= len(match) {
				prefix := match[sub[2]:sub[3]]
				if strings.HasPrefix(prefix, "sk-") || strings.HasPrefix(prefix, "ghp_") || strings.HasPrefix(prefix, "github_pat_") {
					return "[REDACTED]"
				}
				return prefix + "[REDACTED]"
			}
			return "[REDACTED]"
		})
	}
	return out
}

// ExportBundle writes a timestamped .zip archive containing sanitized
// dotisle-diagnostics.json, rotated logs, view-panic.txt (if present), and
// recent error drawer entries.
func ExportBundle(in BundleInput) (string, error) {
	now := in.Now
	if now.IsZero() {
		now = time.Now()
	}
	baseDir := in.DataDir
	if baseDir == "" {
		baseDir = filepath.Join(os.TempDir(), "DotIsle")
	}
	outDir := filepath.Join(baseDir, "diagnostics")
	if err := os.MkdirAll(outDir, 0o700); err != nil {
		return "", fmt.Errorf("create diagnostics directory: %w", err)
	}
	zipPath := filepath.Join(outDir, fmt.Sprintf("dotisle-diagnostics-%s.zip", now.Format("20060102-150405")))
	tmpPath := zipPath + ".tmp"

	f, err := os.OpenFile(tmpPath, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0o600)
	if err != nil {
		return "", fmt.Errorf("create diagnostics archive: %w", err)
	}
	zw := zip.NewWriter(f)

	writeEntry := func(name string, data []byte) error {
		w, err := zw.Create(name)
		if err != nil {
			return err
		}
		_, err = w.Write(data)
		return err
	}

	// 1. dotisle-diagnostics.json
	snapshot := buildDiagnosticsSnapshot(in, now)
	snapRaw, err := json.MarshalIndent(snapshot, "", "  ")
	if err != nil {
		_ = zw.Close()
		_ = f.Close()
		_ = os.Remove(tmpPath)
		return "", fmt.Errorf("marshal diagnostics snapshot: %w", err)
	}
	if err := writeEntry("dotisle-diagnostics.json", append(snapRaw, '\n')); err != nil {
		_ = zw.Close()
		_ = f.Close()
		_ = os.Remove(tmpPath)
		return "", err
	}

	// 2. Rotated desktop-host.log, settings-center.log, and island-render.log files
	for _, component := range []string{"desktop-host.log", "settings-center.log", "island-render.log"} {
		for _, logPath := range applog.RotatedPaths(in.DataDir, component, applog.DefaultMaxBackups) {
			raw, readErr := readTail(logPath, maxLogEntryBytes)
			if readErr != nil {
				continue
			}
			sanitized := SanitizeText(string(raw))
			if err := writeEntry("logs/"+filepath.Base(logPath), []byte(sanitized)); err != nil {
				_ = zw.Close()
				_ = f.Close()
				_ = os.Remove(tmpPath)
				return "", err
			}
		}
	}

	// 3. %TEMP%\view-panic.txt if present
	tempDir := in.TempDir
	if tempDir == "" {
		tempDir = os.TempDir()
	}
	if tempDir != "" {
		panicPath := filepath.Join(tempDir, "view-panic.txt")
		if raw, readErr := readTail(panicPath, maxLogEntryBytes); readErr == nil && len(raw) > 0 {
			if err := writeEntry("view-panic.txt", []byte(SanitizeText(string(raw)))); err != nil {
				_ = zw.Close()
				_ = f.Close()
				_ = os.Remove(tmpPath)
				return "", err
			}
		}
	}

	// 4. Recent drawer errors
	sanitizedErrors := make([]ErrorEntry, 0, len(in.DrawerErrors))
	for _, entry := range in.DrawerErrors {
		sanitizedErrors = append(sanitizedErrors, ErrorEntry{
			ID:        entry.ID,
			Timestamp: entry.Timestamp,
			Source:    SanitizeText(entry.Source),
			Message:   SanitizeText(entry.Message),
		})
	}
	errRaw, err := json.MarshalIndent(sanitizedErrors, "", "  ")
	if err != nil {
		_ = zw.Close()
		_ = f.Close()
		_ = os.Remove(tmpPath)
		return "", fmt.Errorf("marshal drawer errors: %w", err)
	}
	if err := writeEntry("drawer-errors.json", append(errRaw, '\n')); err != nil {
		_ = zw.Close()
		_ = f.Close()
		_ = os.Remove(tmpPath)
		return "", err
	}

	if err := zw.Close(); err != nil {
		_ = f.Close()
		_ = os.Remove(tmpPath)
		return "", fmt.Errorf("finalize diagnostics archive: %w", err)
	}
	if err := f.Close(); err != nil {
		_ = os.Remove(tmpPath)
		return "", fmt.Errorf("close diagnostics archive: %w", err)
	}
	if err := os.Rename(tmpPath, zipPath); err != nil {
		_ = os.Remove(tmpPath)
		return "", fmt.Errorf("save diagnostics archive: %w", err)
	}
	return zipPath, nil
}

func buildDiagnosticsSnapshot(in BundleInput, now time.Time) map[string]any {
	var diag map[string]any
	if in.CollectLogsReply != nil {
		if rawDiag, ok := in.CollectLogsReply["diagnostics"].(map[string]any); ok {
			if clean, ok := SanitizeValue(rawDiag).(map[string]any); ok {
				diag = clean
			}
		}
	}
	if diag == nil {
		diag = map[string]any{}
	}
	if v, _ := diag["version"].(string); v == "" && in.AppVersion != "" {
		diag["version"] = in.AppVersion
	}
	if _, ok := diag["dataDirectory"]; !ok && in.DataDir != "" {
		diag["dataDirectory"] = in.DataDir
	}
	if _, ok := diag["lastError"]; !ok && in.LastError != "" {
		diag["lastError"] = SanitizeText(in.LastError)
	}
	diag["exportedAt"] = now.Format(time.RFC3339)
	diag["connected"] = in.Connected
	if in.ConnErr != "" {
		diag["connErr"] = SanitizeText(in.ConnErr)
	}
	if in.CollectLogsErr != nil {
		diag["collectLogsError"] = SanitizeText(in.CollectLogsErr.Error())
	}
	return diag
}

func readTail(path string, maxBytes int64) ([]byte, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		return nil, err
	}
	if maxBytes > 0 && info.Size() > maxBytes {
		if _, err := f.Seek(info.Size()-maxBytes, io.SeekStart); err != nil {
			return nil, err
		}
		return io.ReadAll(io.LimitReader(f, maxBytes))
	}
	return io.ReadAll(f)
}
