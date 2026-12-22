package ui

import (
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
)

const (
	asyncPanicLogMaxBytes   int64 = 256 * 1024
	asyncPanicEntryMaxBytes       = 4096
	asyncPanicValueMaxRunes       = 256
	asyncPanicStackMaxLines       = 12
)

var (
	asyncPanicLogMu sync.Mutex

	rePanicURLCreds    = regexp.MustCompile(`([A-Za-z][A-Za-z0-9+.-]*://)([^/\s@:]+):([^/\s@]+)@`)
	rePanicBearer      = regexp.MustCompile(`(?i)\bBearer\s+[A-Za-z0-9._~+/=-]{4,}`)
	rePanicKVSecret    = regexp.MustCompile(`(?i)\b(access[_-]?token|refresh[_-]?token|id[_-]?token|api[_-]?key|access[_-]?key|secret[_-]?key|client[_-]?secret|authorization|password|passwd|secret|token|apikey|pwd|auth)\s*([:=])\s*([^\s,;'"&}\]]+)`)
	rePanicTokenPrefix = regexp.MustCompile(`\b(?:sk-[A-Za-z0-9_-]{8,}|gh[pousr]_[A-Za-z0-9]{8,}|glpat-[A-Za-z0-9_-]{8,}|AIza[0-9A-Za-z_-]{16,}|xox[baprs]-[A-Za-z0-9-]{8,})\b`)
	rePanicWinPath     = regexp.MustCompile(`[A-Za-z]:[\\/][^\s'"` + "`" + `,;)\]}]+`)
	rePanicUNCPath     = regexp.MustCompile(`\\\\[^\s\\'"` + "`" + `]+\\[^\s'"` + "`" + `,;)\]}]+`)
	rePanicUnixPath    = regexp.MustCompile(`/(?:Users|home|tmp|var|etc|root|private)/[^\s'"` + "`" + `,;)\]}]+`)
	rePanicHomeDir     = regexp.MustCompile(`(?i)(?:[A-Za-z]:[\\/]Users[\\/][^\\/\s]+|/(?:Users|home)/[^/\s]+)`)
)

// sanitizeAsyncPanicValue removes sensitive tokens, credentials, local paths, and
// control characters from a recovered panic value before logging.
func sanitizeAsyncPanicValue(r any) string {
	raw := fmt.Sprintf("%v", r)
	raw = strings.Map(func(ch rune) rune {
		if ch < 0x20 || ch == 0x7f {
			return ' '
		}
		return ch
	}, raw)
	raw = strings.Join(strings.Fields(raw), " ")
	raw = rePanicURLCreds.ReplaceAllString(raw, "${1}[REDACTED]@")
	raw = rePanicBearer.ReplaceAllString(raw, "Bearer [REDACTED]")
	raw = rePanicKVSecret.ReplaceAllString(raw, "${1}${2}[REDACTED]")
	raw = rePanicTokenPrefix.ReplaceAllString(raw, "[REDACTED]")
	raw = rePanicWinPath.ReplaceAllString(raw, "[REDACTED_PATH]")
	raw = rePanicUNCPath.ReplaceAllString(raw, "[REDACTED_PATH]")
	raw = rePanicUnixPath.ReplaceAllString(raw, "[REDACTED_PATH]")

	runes := []rune(raw)
	if len(runes) > asyncPanicValueMaxRunes {
		raw = string(runes[:asyncPanicValueMaxRunes]) + "...(truncated)"
	}
	return raw
}

// sanitizeAsyncPanicStack redacts user home directories and bounds stack line count.
func sanitizeAsyncPanicStack(stack []byte) string {
	trimmed := strings.TrimSpace(string(stack))
	if trimmed == "" {
		return ""
	}
	lines := strings.Split(trimmed, "\n")
	if len(lines) > asyncPanicStackMaxLines {
		lines = append(lines[:asyncPanicStackMaxLines], "... (truncated)")
	}
	for i, line := range lines {
		lines[i] = rePanicHomeDir.ReplaceAllString(line, "<HOME>")
	}
	return strings.Join(lines, "\n")
}

// formatAsyncPanicSummary formats a sanitized recovered async goroutine panic with
// a bounded stack summary and bounded total byte length.
func formatAsyncPanicSummary(r any, stack []byte) string {
	val := sanitizeAsyncPanicValue(r)
	st := sanitizeAsyncPanicStack(stack)
	var msg string
	if st == "" {
		msg = fmt.Sprintf("[%s] async panic: %s\n", time.Now().Format(time.RFC3339), val)
	} else {
		msg = fmt.Sprintf("[%s] async panic: %s\n%s\n", time.Now().Format(time.RFC3339), val, st)
	}
	if len(msg) > asyncPanicEntryMaxBytes {
		const suffix = "\n... (truncated)\n"
		cutoff := asyncPanicEntryMaxBytes - len(suffix)
		if cutoff < 0 {
			cutoff = 0
		}
		// Keep valid UTF-8 boundary when truncating.
		for cutoff > 0 && (msg[cutoff]&0xc0) == 0x80 {
			cutoff--
		}
		msg = msg[:cutoff] + suffix
	}
	return msg
}

// asyncPanicLogPath resolves the per-user/per-instance log file path under the app's
// own data directory (never a shared %TEMP% path).
func asyncPanicLogPath(dataDir string) string {
	if dir := strings.TrimSpace(dataDir); dir != "" {
		return filepath.Join(dir, "logs", "async-panic.log")
	}
	if cacheDir, err := os.UserCacheDir(); err == nil && strings.TrimSpace(cacheDir) != "" {
		return filepath.Join(cacheDir, "DotIsle", "logs", "async-panic.log")
	}
	if cfgDir, err := os.UserConfigDir(); err == nil && strings.TrimSpace(cfgDir) != "" {
		return filepath.Join(cfgDir, "DotIsle", "logs", "async-panic.log")
	}
	return ""
}

// appendBoundedAsyncPanicLog appends msg to logPath under a mutex, rotating to
// logPath+".1" once appending would exceed maxBytes.
func appendBoundedAsyncPanicLog(logPath, msg string, maxBytes int64) error {
	if logPath == "" || msg == "" {
		return nil
	}
	if maxBytes <= 0 {
		maxBytes = asyncPanicLogMaxBytes
	}
	asyncPanicLogMu.Lock()
	defer asyncPanicLogMu.Unlock()

	if err := os.MkdirAll(filepath.Dir(logPath), 0o700); err != nil {
		return err
	}
	if info, err := os.Stat(logPath); err == nil && info.Size()+int64(len(msg)) > maxBytes {
		backup := logPath + ".1"
		_ = os.Remove(backup)
		_ = os.Rename(logPath, backup)
	}
	f, err := os.OpenFile(logPath, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	_, writeErr := f.WriteString(msg)
	closeErr := f.Close()
	if writeErr != nil {
		return writeErr
	}
	return closeErr
}
