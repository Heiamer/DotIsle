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
	rePanicHeaderKey   = regexp.MustCompile(`(?i)(?:\\*["'])?\b(?:(?:set-)?cookie|(?:proxy-)?authorization)\b(?:\\*["'])?\s*[:=]\s*`)
	rePanicNextHeader  = regexp.MustCompile(`^(?:\\*["'])?[A-Za-z][A-Za-z0-9_-]*(?:\\*["'])?\s*:`)
	rePanicAuthScheme  = regexp.MustCompile(`(?i)\b(Bearer|Basic|Digest|Token)\s+[A-Za-z0-9._~+/=-]{4,}`)
	rePanicKVSecret    = regexp.MustCompile(`(?i)((?:\\*["'])?\b(?:[A-Za-z0-9_-]*(?:key|token|secret|password|passwd|pwd|auth|cookie|credential|credentials|session[_-]?id)|(?:auth|token|secret|password|passwd|cookie|credential)[_-][A-Za-z0-9_-]+)\b(?:\\*["'])?\s*[:=]\s*)(?:\\+"(?:[^"\\]|\\[^"])*\\+"|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|[^\s,;'"&}\[\]\\]+)`)
	rePanicTokenPrefix = regexp.MustCompile(`\b(?:eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{4,}|AKIA[0-9A-Z]{16}|github_pat_[A-Za-z0-9_]{16,}|sk-[A-Za-z0-9_-]{8,}|gh[pousr]_[A-Za-z0-9]{8,}|glpat-[A-Za-z0-9_-]{8,}|AIza[0-9A-Za-z_-]{16,}|xox[baprs]-[A-Za-z0-9-]{8,})\b`)
	rePanicWinPath     = regexp.MustCompile(`(^|[\s(=,:'"` + "`" + `])[A-Za-z]:[\\/][^\s'"` + "`" + `,;)\]}]+`)
	rePanicUNCPath     = regexp.MustCompile(`\\\\[^\s\\'"` + "`" + `]+\\[^\s'"` + "`" + `,;)\]}]+`)
	rePanicUnixPath    = regexp.MustCompile(`/(?:Users|home|tmp|var|etc|root|private)/[^\s'"` + "`" + `,;)\]}]+`)
	rePanicHomeDir     = regexp.MustCompile(`(?i)(?:[A-Za-z]:[\\/]Users[\\/][^\\/\s]+|/(?:Users|home)/[^/\s]+)`)
)

// redactHeaderValues redacts the full value of Cookie/Set-Cookie and
// Authorization/Proxy-Authorization headers (including multi-segment cookies,
// quoted/escaped-JSON values, and unquoted values up to line end or the next header).
func redactHeaderValues(s string) string {
	var b strings.Builder
	b.Grow(len(s))
	pos := 0
	for pos < len(s) {
		loc := rePanicHeaderKey.FindStringIndex(s[pos:])
		if loc == nil {
			b.WriteString(s[pos:])
			break
		}
		matchEnd := pos + loc[1]
		b.WriteString(s[pos:matchEnd])

		valEnd := scanHeaderValueEnd(s, matchEnd)
		if valEnd > matchEnd {
			b.WriteString("[REDACTED]")
		}
		pos = valEnd
	}
	return b.String()
}

func scanHeaderValueEnd(s string, start int) int {
	n := len(s)
	if start >= n {
		return n
	}
	// Backslash-escaped quoted value (e.g. fmt.Sprintf("%q") or nested JSON: \"...\")
	if s[start] == '\\' {
		j := start
		for j < n && s[j] == '\\' {
			j++
		}
		if j < n && s[j] == '"' {
			bsCount := j - start
			i := j + 1
			for i < n {
				if s[i] == '"' {
					bs := 0
					for k := i - 1; k >= j+1 && s[k] == '\\'; k-- {
						bs++
					}
					if bs >= bsCount {
						return i + 1
					}
				}
				i++
			}
			return n
		}
	}
	// Standard single- or double-quoted value.
	if s[start] == '"' || s[start] == '\'' {
		quote := s[start]
		for i := start + 1; i < n; i++ {
			if s[i] == '\\' && i+1 < n {
				i++
				continue
			}
			if s[i] == quote {
				return i + 1
			}
		}
		return n
	}
	// Unquoted header value: consume full multi-segment value until newline,
	// closing container delimiter, or the start of another header on the same line.
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' || ch == '}' || ch == ']' {
			return i
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j < n && rePanicNextHeader.MatchString(s[j:]) {
				return i
			}
		}
	}
	return n
}

// sanitizeAsyncPanicValue removes sensitive tokens, credentials, local paths, and
// control characters from a recovered panic value before logging.
func sanitizeAsyncPanicValue(r any) string {
	raw := fmt.Sprintf("%v", r)
	raw = strings.Map(func(ch rune) rune {
		if ch == '\r' || ch == '\n' {
			return ch
		}
		if ch < 0x20 || ch == 0x7f {
			return ' '
		}
		return ch
	}, raw)
	raw = redactHeaderValues(raw)
	raw = rePanicURLCreds.ReplaceAllString(raw, "${1}[REDACTED]@")
	raw = rePanicAuthScheme.ReplaceAllString(raw, "${1} [REDACTED]")
	raw = rePanicKVSecret.ReplaceAllString(raw, "${1}[REDACTED]")
	raw = rePanicTokenPrefix.ReplaceAllString(raw, "[REDACTED]")
	raw = rePanicWinPath.ReplaceAllString(raw, "${1}[REDACTED_PATH]")
	raw = rePanicUNCPath.ReplaceAllString(raw, "[REDACTED_PATH]")
	raw = rePanicUnixPath.ReplaceAllString(raw, "[REDACTED_PATH]")
	raw = strings.Join(strings.Fields(raw), " ")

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
