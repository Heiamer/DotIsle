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
	rePanicHeaderKey   = regexp.MustCompile(`(?i)(?:\\*["'])?\b(?:(?:set-)?cookie|(?:proxy-)?authorization)\b(?:\\*["'])?[ \t]*[:=][ \t]*`)
	rePanicNextHeader  = regexp.MustCompile(`^(?:\\*["'])?[A-Za-z][A-Za-z0-9_-]*(?:\\*["'])?[ \t]*:`)
	rePanicNextField   = regexp.MustCompile(`^(?:\\*["'])?[A-Za-z][A-Za-z0-9_.-]*(?:\\*["'])?[ \t]*[:=]`)
	rePanicQueryKey    = regexp.MustCompile(`^[A-Za-z][A-Za-z0-9_.-]*=`)
	rePanicNextURL     = regexp.MustCompile(`^[A-Za-z][A-Za-z0-9+.-]*://`)
	rePanicNextPath    = regexp.MustCompile(`^(?:[A-Za-z]:[\\/]|\\\\|/(?:Users|home|tmp|var|etc|root|private)/)`)
	rePanicAuthScheme  = regexp.MustCompile(`(?i)\b(Bearer|Basic|Digest|Token)\s+[A-Za-z0-9._~+/=-]{4,}`)
	rePanicKVKey       = regexp.MustCompile(`(?i)(?:\\*["'])?\b[A-Za-z0-9_-]*(?:password|passwd|passphrase|pwd|secret|token|auth|cookie|credential|session[_-]?id|jwt|bearer|key)[A-Za-z0-9_-]*\b(?:\\*["'])?[ \t]*[:=][ \t]*`)
	rePanicTokenPrefix = regexp.MustCompile(`\b(?:eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{4,}|AKIA[0-9A-Z]{16}|github_pat_[A-Za-z0-9_]{16,}|sk-[A-Za-z0-9_-]{8,}|gh[pousr]_[A-Za-z0-9]{8,}|glpat-[A-Za-z0-9_-]{8,}|AIza[0-9A-Za-z_-]{16,}|xox[baprs]-[A-Za-z0-9-]{8,})\b`)
	rePanicPathStart   = regexp.MustCompile(`(?:^|[\s(=,:'"` + "`" + `\\])(?:[A-Za-z]:[\\/]|/(?:Users|home|tmp|var|etc|root|private)/)|\\\\[^\s\\'"` + "`" + `]+\\`)
	rePanicHomeDir     = regexp.MustCompile(`(?i)(?:[A-Za-z]:[\\/]Users[\\/][^\\/\r\n]+|/(?:Users|home)/[^/\r\n]+)`)
)

// scanQuotedValueEnd scans a quoted value starting at s[start], supporting:
//   - standard single-, double-, or backtick-quoted strings
//   - backslash-escaped quoted strings at arbitrary nesting depth (e.g. \"...\", \\\"...\\\")
//
// It returns (endIndex, true) immediately after the closing quote (or len(s) /
// line end if unclosed), or (start, false) if s[start] does not begin a quoted value.
func scanQuotedValueEnd(s string, start int) (int, bool) {
	n := len(s)
	if start >= n {
		return start, false
	}
	if s[start] == '\\' {
		j := start
		for j < n && s[j] == '\\' {
			j++
		}
		if j < n && (s[j] == '"' || s[j] == '\'') {
			quote := s[j]
			bsCount := j - start
			step := bsCount + 1
			for i := j + 1; i < n; i++ {
				if s[i] == '\r' || s[i] == '\n' {
					return i, true
				}
				if s[i] == quote {
					bs := 0
					for k := i - 1; k >= j+1 && s[k] == '\\'; k-- {
						bs++
					}
					if bs < bsCount {
						// Less-escaped outer quote closes the enclosing string.
						return i - bs, true
					}
					if (bs-bsCount)%step == 0 {
						innerBS := (bs - bsCount) / step
						if innerBS%2 == 0 {
							return i + 1, true
						}
						// Odd inner backslash count means an escaped quote inside the value.
					}
				}
			}
			return n, true
		}
		return start, false
	}
	if s[start] == '"' || s[start] == '\'' || s[start] == '`' {
		quote := s[start]
		for i := start + 1; i < n; i++ {
			if s[i] == '\r' || s[i] == '\n' {
				return i, true
			}
			if quote != '`' && s[i] == '\\' && i+1 < n {
				i++
				continue
			}
			if s[i] == quote {
				return i + 1, true
			}
		}
		return n, true
	}
	return start, false
}

func isTrailingContainerCloser(s string, idx int) bool {
	if idx+1 >= len(s) {
		return true
	}
	next := s[idx+1]
	return next == ' ' || next == '\t' || next == '\r' || next == '\n' ||
		next == ',' || next == ';' || next == '}' || next == ']' || next == ')' ||
		next == '"' || next == '\''
}

func isNextFieldOrPathStart(rest string) bool {
	return rePanicNextField.MatchString(rest) ||
		rePanicNextURL.MatchString(rest) ||
		rePanicNextPath.MatchString(rest)
}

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

		if strings.HasPrefix(s[matchEnd:], "[REDACTED]") {
			b.WriteString("[REDACTED]")
			pos = matchEnd + len("[REDACTED]")
			continue
		}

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
	if end, ok := scanQuotedValueEnd(s, start); ok {
		return end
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

// redactKVSecrets redacts sensitive key/value pairs (including camelCase keys,
// quoted/escaped-JSON values with nested escaped quotes, and unquoted values
// containing punctuation such as commas, semicolons, or backslashes).
func redactKVSecrets(s string) string {
	var b strings.Builder
	b.Grow(len(s))
	pos := 0
	for pos < len(s) {
		loc := rePanicKVKey.FindStringIndex(s[pos:])
		if loc == nil {
			b.WriteString(s[pos:])
			break
		}
		matchEnd := pos + loc[1]
		b.WriteString(s[pos:matchEnd])

		if strings.HasPrefix(s[matchEnd:], "[REDACTED]") {
			b.WriteString("[REDACTED]")
			pos = matchEnd + len("[REDACTED]")
			continue
		}

		valEnd := scanKVValueEnd(s, matchEnd)
		if valEnd > matchEnd {
			b.WriteString("[REDACTED]")
		}
		pos = valEnd
	}
	return b.String()
}

func scanKVValueEnd(s string, start int) int {
	n := len(s)
	if start >= n {
		return n
	}
	if end, ok := scanQuotedValueEnd(s, start); ok {
		return end
	}
	// Unquoted KV value: consume punctuation (',', ';', '\', etc.) as part of
	// the secret value until newline, query parameter boundary (&key=),
	// trailing container closer, or whitespace followed by a new field/URL/path.
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			return i
		}
		if (ch == '}' || ch == ']' || ch == ')') && isTrailingContainerCloser(s, i) {
			return i
		}
		if ch == '&' && i+1 < n && rePanicQueryKey.MatchString(s[i+1:]) {
			return i
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j >= n {
				return i
			}
			if isNextFieldOrPathStart(s[j:]) {
				return i
			}
		}
	}
	return n
}

// redactPaths redacts Windows drive paths, UNC paths, and sensitive Unix paths,
// including paths containing spaces inside quotes or unquoted up to the next
// field boundary or line end.
func redactPaths(s string) string {
	var b strings.Builder
	b.Grow(len(s))
	pos := 0
	for pos < len(s) {
		loc := rePanicPathStart.FindStringIndex(s[pos:])
		if loc == nil {
			b.WriteString(s[pos:])
			break
		}
		matchStart := pos + loc[0]
		matchEnd := pos + loc[1]

		pathStart := matchStart
		if matchStart < matchEnd {
			ch := s[matchStart]
			isUNC := ch == '\\' && matchStart+1 < matchEnd && s[matchStart+1] == '\\'
			isDrive := ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) && matchStart+1 < matchEnd && s[matchStart+1] == ':'
			isUnix := ch == '/'
			if !isUNC && !isDrive && !isUnix {
				pathStart = matchStart + 1
			}
		}

		// If the path is wrapped in quotes (or backslash-escaped quotes), redact
		// the full quoted string so spaces inside the path are never leaked.
		if pathStart > pos && (s[pathStart-1] == '"' || s[pathStart-1] == '\'' || s[pathStart-1] == '`') {
			qStart := pathStart - 1
			for qStart > pos && s[qStart-1] == '\\' {
				qStart--
			}
			if end, ok := scanQuotedValueEnd(s, qStart); ok && end > qStart {
				b.WriteString(s[pos:qStart])
				b.WriteString("[REDACTED_PATH]")
				pos = end
				continue
			}
		}

		end := scanUnquotedPathEnd(s, pathStart)
		b.WriteString(s[pos:pathStart])
		b.WriteString("[REDACTED_PATH]")
		pos = end
	}
	return b.String()
}

func scanUnquotedPathEnd(s string, start int) int {
	n := len(s)
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' || ch == '"' || ch == '\'' || ch == '`' {
			return i
		}
		if (ch == '}' || ch == ']' || ch == ')') && isTrailingContainerCloser(s, i) {
			return i
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j >= n {
				return i
			}
			if isNextFieldOrPathStart(s[j:]) {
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
	raw = redactKVSecrets(raw)
	raw = rePanicTokenPrefix.ReplaceAllString(raw, "[REDACTED]")
	raw = redactPaths(raw)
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
