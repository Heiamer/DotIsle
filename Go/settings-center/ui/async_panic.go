package ui

import (
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
	"unicode"
)

const (
	asyncPanicLogMaxBytes   int64 = 256 * 1024
	asyncPanicEntryMaxBytes       = 4096
	asyncPanicValueMaxRunes       = 256
	asyncPanicStackMaxLines       = 12
	asyncPanicMaxKeyScanLen       = 64
)

var (
	asyncPanicLogMu sync.Mutex

	rePanicURLCreds       = regexp.MustCompile(`([A-Za-z][A-Za-z0-9+.-]*://)([^/\s@:]+):([^/\s@]+)@`)
	rePanicHeaderKey      = regexp.MustCompile(`(?i)\b((?:set-)?cookie|(?:proxy-)?authorization)\b(?:\\*["'])?[ \t]*[:=][ \t]*`)
	rePanicAuthScheme     = regexp.MustCompile(`(?i)\b(Bearer|Basic|Digest|Token)\s+[A-Za-z0-9._~+/=-]{4,}`)
	rePanicKVKeyCandidate = regexp.MustCompile(`(?:["']([A-Za-z0-9_.\-\[\] ]+)\\*["']|(?:^|[^A-Za-z0-9_.\-\[\]])([A-Za-z][A-Za-z0-9_.\-\[\]]*))[ \t]*([:=])[ \t]*`)
	rePanicTokenPrefix    = regexp.MustCompile(`\b(?:eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{4,}|AKIA[0-9A-Z]{16}|github_pat_[A-Za-z0-9_]{16,}|sk-[A-Za-z0-9_-]{8,}|gh[pousr]_[A-Za-z0-9]{8,}|glpat-[A-Za-z0-9_-]{8,}|AIza[0-9A-Za-z_-]{16,}|xox[baprs]-[A-Za-z0-9-]{8,})\b`)
	rePanicPathStart      = regexp.MustCompile(`(?:^|[\s(=,:'"` + "`" + `\\\[\]{};<>])(?:[A-Za-z]:[\\/]|/(?:Users|home|tmp|var|etc|root|private|opt|mnt|srv|Volumes)/)|\\\\[^\s\\'"` + "`" + `]+\\|\[REDACTED_PATH\][\\/]`)
	rePanicHomeDir        = regexp.MustCompile(`(?i)(?:[A-Za-z]:[\\/]Users[\\/][^\\/\r\n]+|/(?:Users|home)/[^/\r\n]+)`)

	sensitiveKeyWords = map[string]struct{}{
		"password":      {},
		"passwords":     {},
		"passwd":        {},
		"passphrase":    {},
		"pwd":           {},
		"secret":        {},
		"secrets":       {},
		"token":         {},
		"tokens":        {},
		"auth":          {},
		"authorization": {},
		"oauth":         {},
		"cookie":        {},
		"cookies":       {},
		"credential":    {},
		"credentials":   {},
		"cred":          {},
		"creds":         {},
		"sessionid":     {},
		"jwt":           {},
		"bearer":        {},
		"key":           {},
		"keys":          {},
		"apikey":        {},
		"csrf":          {},
		"xsrf":          {},
		"signature":     {},
		"hmac":          {},
		"accesstoken":   {},
		"refreshtoken":  {},
		"authtoken":     {},
		"apitoken":      {},
		"idtoken":       {},
		"sessiontoken":  {},
		"csrftoken":     {},
		"xsrftoken":     {},
		"bearertoken":   {},
		"clientsecret":  {},
		"appsecret":     {},
		"apisecret":     {},
		"sharedsecret":  {},
		"privatekey":    {},
		"secretkey":     {},
		"accesskey":     {},
		"signingkey":    {},
		"encryptionkey": {},
		"masterkey":     {},
		"sessionkey":    {},
		"authkey":       {},
		"clientkey":     {},
		"userpassword":  {},
		"dbpassword":    {},
		"authheader":    {},
		"passcode":      {},
		"pincode":       {},
	}

	singleTokenAuthSchemes = map[string]struct{}{
		"bearer":    {},
		"basic":     {},
		"token":     {},
		"negotiate": {},
		"ntlm":      {},
		"apikey":    {},
		"bot":       {},
		"dpop":      {},
		"ssws":      {},
		"jwt":       {},
		"gce":       {},
	}

	paramAuthSchemes = map[string]struct{}{
		"digest":           {},
		"oauth":            {},
		"aws4-hmac-sha256": {},
		"hawk":             {},
		"mac":              {},
		"hoba":             {},
		"mutual":           {},
		"vapid":            {},
		"hmac":             {},
		"signature":        {},
		"scram-sha-256":    {},
		"scram-sha-1":      {},
	}
)

func isASCIIAlpha(b byte) bool {
	return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')
}

func isASCIIDigit(b byte) bool {
	return b >= '0' && b <= '9'
}

func isASCIIAlnum(b byte) bool {
	return isASCIIAlpha(b) || isASCIIDigit(b)
}

func isHeaderKeyByte(b byte) bool {
	return isASCIIAlnum(b) || b == '_' || b == '-'
}

func isFieldKeyByte(b byte) bool {
	return isASCIIAlnum(b) || b == '_' || b == '-' || b == '.' || b == '[' || b == ']'
}

func isHeaderOnlyKey(key string) bool {
	switch strings.ToLower(strings.TrimSpace(key)) {
	case "cookie", "set-cookie", "authorization", "proxy-authorization":
		return true
	default:
		return false
	}
}

// isSensitiveKeyName splits a candidate key on separators (_, -, ., space, [])
// and camelCase / acronym boundaries so words like "author", "keyboard",
// "secretary", and "authentic" are not false-positived while camelCase and
// composite names like "secretValue", "passwordHash", "apiKeyExpires",
// "getUserPasswordHash", "password[0]", "secret.value", and "password hash"
// are reliably detected.
func isSensitiveKeyName(key string) bool {
	n := len(key)
	if n == 0 {
		return false
	}
	var prevWord string
	i := 0
	for i < n {
		for i < n && !isASCIIAlnum(key[i]) {
			i++
		}
		if i >= n {
			break
		}
		start := i
		if isASCIIDigit(key[i]) {
			for i < n && isASCIIDigit(key[i]) {
				i++
			}
		} else {
			i++
			for i < n && isASCIIAlpha(key[i]) {
				prev := key[i-1]
				cur := key[i]
				// Split camelCase: lower -> Upper (e.g. secretValue -> secret, Value)
				if prev >= 'a' && prev <= 'z' && cur >= 'A' && cur <= 'Z' {
					break
				}
				// Split acronym -> Word: UPPER followed by Upper+lower (e.g. APIKey -> API, Key)
				if prev >= 'A' && prev <= 'Z' && cur >= 'A' && cur <= 'Z' && i+1 < n && key[i+1] >= 'a' && key[i+1] <= 'z' {
					break
				}
				i++
			}
		}
		word := strings.ToLower(key[start:i])
		if _, ok := sensitiveKeyWords[word]; ok {
			return true
		}
		if prevWord == "session" && word == "id" {
			return true
		}
		prevWord = word
	}
	return false
}

// skipQuotedPrefix returns the index after optional backslashes + quote if present,
// along with whether a quote was consumed and the quote byte. Bounded to small prefix.
func skipQuotedKeyPrefix(s string, pos int) (int, byte, bool) {
	n := len(s)
	j := pos
	limit := pos + 16
	if limit > n {
		limit = n
	}
	for j < limit && s[j] == '\\' {
		j++
	}
	if j < n && (s[j] == '"' || s[j] == '\'') {
		return j + 1, s[j], true
	}
	return pos, 0, false
}

// hasHeaderStart reports in O(1) (bounded by asyncPanicMaxKeyScanLen) whether
// s[pos:] begins a header key like `X-Request-Id:` or `"X-Request-Id":`.
func hasHeaderStart(s string, pos int) bool {
	n := len(s)
	if pos >= n {
		return false
	}
	i, quote, quoted := skipQuotedKeyPrefix(s, pos)
	if i >= n || !isASCIIAlpha(s[i]) {
		return false
	}
	limit := i + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	for i < limit && isHeaderKeyByte(s[i]) {
		i++
	}
	if quoted {
		bsLimit := i + 16
		if bsLimit > n {
			bsLimit = n
		}
		for i < bsLimit && s[i] == '\\' {
			i++
		}
		if i >= n || s[i] != quote {
			return false
		}
		i++
	}
	wsLimit := i + 8
	if wsLimit > n {
		wsLimit = n
	}
	for i < wsLimit && (s[i] == ' ' || s[i] == '\t') {
		i++
	}
	return i < n && s[i] == ':' && (i+2 >= n || s[i+1] != '/' || s[i+2] != '/')
}

// hasFieldStart reports in O(1) whether s[pos:] begins a key=val / key:val field.
func hasFieldStart(s string, pos int) bool {
	n := len(s)
	if pos >= n {
		return false
	}
	i, quote, quoted := skipQuotedKeyPrefix(s, pos)
	if i >= n || !isASCIIAlpha(s[i]) {
		return false
	}
	limit := i + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	for i < limit && (isFieldKeyByte(s[i]) || (quoted && s[i] == ' ')) {
		i++
	}
	if quoted {
		bsLimit := i + 16
		if bsLimit > n {
			bsLimit = n
		}
		for i < bsLimit && s[i] == '\\' {
			i++
		}
		if i >= n || s[i] != quote {
			return false
		}
		i++
	}
	wsLimit := i + 8
	if wsLimit > n {
		wsLimit = n
	}
	for i < wsLimit && (s[i] == ' ' || s[i] == '\t') {
		i++
	}
	if i >= n {
		return false
	}
	if s[i] == '=' {
		return true
	}
	if s[i] == ':' {
		return i+2 >= n || s[i+1] != '/' || s[i+2] != '/'
	}
	return false
}

// hasKeyEqualsStart reports in O(1) whether s[pos:] begins a `key=` or quoted `"key":` / `"key"=` field.
func hasKeyEqualsStart(s string, pos int) bool {
	n := len(s)
	if pos >= n {
		return false
	}
	i, quote, quoted := skipQuotedKeyPrefix(s, pos)
	if i >= n || !isASCIIAlpha(s[i]) {
		return false
	}
	limit := i + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	for i < limit && (isFieldKeyByte(s[i]) || (quoted && s[i] == ' ')) {
		i++
	}
	if quoted {
		bsLimit := i + 16
		if bsLimit > n {
			bsLimit = n
		}
		for i < bsLimit && s[i] == '\\' {
			i++
		}
		if i >= n || s[i] != quote {
			return false
		}
		i++
		wsLimit := i + 8
		if wsLimit > n {
			wsLimit = n
		}
		for i < wsLimit && (s[i] == ' ' || s[i] == '\t') {
			i++
		}
		return i < n && (s[i] == '=' || s[i] == ':')
	}
	wsLimit := i + 8
	if wsLimit > n {
		wsLimit = n
	}
	for i < wsLimit && (s[i] == ' ' || s[i] == '\t') {
		i++
	}
	return i < n && s[i] == '='
}

// hasURLStart reports in O(1) whether s[pos:] begins a URL scheme like `https://`.
func hasURLStart(s string, pos int) bool {
	n := len(s)
	if pos >= n || !isASCIIAlpha(s[pos]) {
		return false
	}
	i := pos + 1
	limit := pos + 16
	if limit > n {
		limit = n
	}
	for i < limit && (isASCIIAlnum(s[i]) || s[i] == '+' || s[i] == '.' || s[i] == '-') {
		i++
	}
	return i+2 < n && s[i] == ':' && s[i+1] == '/' && s[i+2] == '/'
}

// hasPathStartAt reports in O(1) whether s[pos:] begins a Windows drive, UNC, or sensitive Unix path.
func hasPathStartAt(s string, pos int) bool {
	n := len(s)
	if pos >= n {
		return false
	}
	if pos+2 < n && isASCIIAlpha(s[pos]) && s[pos+1] == ':' && (s[pos+2] == '\\' || s[pos+2] == '/') {
		return true
	}
	if pos+1 < n && s[pos] == '\\' && s[pos+1] == '\\' {
		return true
	}
	if s[pos] == '/' {
		rest := s[pos:]
		for _, pfx := range []string{"/Users/", "/home/", "/tmp/", "/var/", "/etc/", "/root/", "/private/", "/opt/", "/mnt/", "/srv/", "/Volumes/"} {
			if strings.HasPrefix(rest, pfx) {
				return true
			}
		}
	}
	return false
}

func isNextFieldOrPathStart(s string, pos int) bool {
	if hasFieldStart(s, pos) || hasURLStart(s, pos) || hasPathStartAt(s, pos) {
		return true
	}
	if pos+1 < len(s) && (s[pos] == '(' || s[pos] == '[' || s[pos] == '{') {
		return hasPathStartAt(s, pos+1)
	}
	return false
}

// scanQuotedValueEnd scans a quoted value starting at s[start] in O(n) time, supporting:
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
			trailingBS := 0
			for i := j + 1; i < n; i++ {
				ch := s[i]
				if ch == '\r' || ch == '\n' {
					return i, true
				}
				if ch == '\\' {
					trailingBS++
					continue
				}
				if ch == quote {
					bs := trailingBS
					trailingBS = 0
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
					continue
				}
				trailingBS = 0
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

// isKVContainerCloser reports in O(1) whether s[idx] ('}', ']', ')') genuinely
// closes an enclosing container (at EOL/EOF or immediately before a clear next
// field/URL/path), rather than being punctuation inside an unquoted secret value
// such as `password=abc} tail-KV4`.
func isKVContainerCloser(s string, idx int) bool {
	n := len(s)
	j := idx + 1
	// Allow a small bounded run of nested closers (and enclosing quotes) right at EOL/EOF.
	limit := j + 8
	if limit > n {
		limit = n
	}
	for j < limit && (s[j] == '}' || s[j] == ']' || s[j] == ')' || s[j] == '"' || s[j] == '\'') {
		j++
	}
	if j >= n || s[j] == '\r' || s[j] == '\n' {
		return true
	}
	if s[j] == ',' || s[j] == ';' {
		k := j + 1
		wsLimit := k + 8
		if wsLimit > n {
			wsLimit = n
		}
		for k < wsLimit && (s[k] == ' ' || s[k] == '\t') {
			k++
		}
		return k < n && hasKeyEqualsStart(s, k)
	}
	if s[j] == ' ' || s[j] == '\t' {
		k := j + 1
		wsLimit := k + 8
		if wsLimit > n {
			wsLimit = n
		}
		for k < wsLimit && (s[k] == ' ' || s[k] == '\t') {
			k++
		}
		if k >= n || s[k] == '\r' || s[k] == '\n' {
			return true
		}
		return isNextFieldOrPathStart(s, k)
	}
	return false
}

// redactHeaderValues redacts the full value of Cookie/Set-Cookie and
// Authorization/Proxy-Authorization headers (including multi-segment cookies,
// folded HTTP header continuations, quoted/escaped-JSON values, and values
// starting with literal "[REDACTED]" prefixes).
func redactHeaderValues(s string) string {
	var b strings.Builder
	b.Grow(len(s))
	pos := 0
	for pos < len(s) {
		loc := rePanicHeaderKey.FindStringSubmatchIndex(s[pos:])
		if loc == nil {
			b.WriteString(s[pos:])
			break
		}
		matchEnd := pos + loc[1]
		headerName := strings.ToLower(s[pos+loc[2] : pos+loc[3]])
		b.WriteString(s[pos:matchEnd])

		var valEnd int
		if headerName == "authorization" || headerName == "proxy-authorization" {
			valEnd = scanAuthHeaderValueEnd(s, matchEnd)
		} else {
			valEnd = scanCookieHeaderValueEnd(s, matchEnd)
		}
		if valEnd > matchEnd {
			b.WriteString("[REDACTED]")
		}
		pos = valEnd
	}
	return b.String()
}

// skipFoldedHeaderContinuation checks whether s[nlPos:] is a newline followed by
// an HTTP header continuation line (SP/HTAB + non-header content). If so, it
// returns (contentStart, true).
func skipFoldedHeaderContinuation(s string, nlPos int) (int, bool) {
	n := len(s)
	nlEnd := nlPos + 1
	if s[nlPos] == '\r' && nlEnd < n && s[nlEnd] == '\n' {
		nlEnd++
	}
	if nlEnd >= n || (s[nlEnd] != ' ' && s[nlEnd] != '\t') {
		return nlPos, false
	}
	k := nlEnd
	for k < n && (s[k] == ' ' || s[k] == '\t') {
		k++
	}
	if k >= n || s[k] == '\r' || s[k] == '\n' {
		return nlPos, false
	}
	if hasHeaderStart(s, k) {
		return nlPos, false
	}
	return k, true
}

func scanCookieHeaderValueEnd(s string, start int) int {
	n := len(s)
	if start >= n {
		return n
	}
	// Preserve idempotency when the value is already a standalone "[REDACTED]"
	// (e.g. after a previous pass collapsed a newline before trailing text), while
	// still redacting "[REDACTED]leak" bypasses and "[REDACTED]; more=cookie".
	const redactedMarker = "[REDACTED]"
	if strings.HasPrefix(s[start:], redactedMarker) {
		after := start + len(redactedMarker)
		if after >= n {
			return after
		}
		ch := s[after]
		if ch == '\r' || ch == '\n' {
			if cont, ok := skipFoldedHeaderContinuation(s, after); ok {
				start = cont
			} else {
				return after
			}
		} else if ch == ' ' || ch == '\t' || ch == '}' || ch == ']' || ch == ')' {
			return after
		}
	}
	if end, ok := scanQuotedValueEnd(s, start); ok {
		// If the quoted segment is followed by anything other than EOL, a new
		// header, or a JSON/struct container delimiter (e.g. `Cookie: "sid=abc"; theme=mixed-H8`
		// or `Cookie: "sid=abc"extra; theme=mixed-H8`), continue scanning the rest
		// of the header instead of stopping after the first quoted value.
		k := end
		for k < n && (s[k] == ' ' || s[k] == '\t') {
			k++
		}
		if k >= n {
			return end
		}
		if s[k] == ';' {
			start = k
		} else if s[k] == '\r' || s[k] == '\n' {
			if cont, ok := skipFoldedHeaderContinuation(s, k); ok {
				start = cont
			} else {
				return end
			}
		} else if s[start] == '\\' || hasHeaderStart(s, k) || s[k] == '}' || s[k] == ']' || s[k] == ')' || s[k] == ',' {
			return end
		} else {
			start = k
		}
	}
	// Unquoted Cookie/Set-Cookie value: consume full multi-segment value
	// (including punctuation such as '}', ']', ';') across folded continuation
	// lines until a real newline or the start of another header on the same line.
	depthBrace := 0
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			if cont, ok := skipFoldedHeaderContinuation(s, i); ok {
				i = cont - 1
				continue
			}
			return i
		}
		if ch == '{' {
			depthBrace++
		} else if ch == '}' {
			if depthBrace > 0 {
				depthBrace--
			} else if i+1 >= n || s[i+1] == '\r' || s[i+1] == '\n' || s[i+1] == '"' || s[i+1] == '\'' {
				return i
			}
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j < n && hasHeaderStart(s, j) {
				return i
			}
			i = j - 1
		}
	}
	return n
}

// hasAuthParamStart reports in O(1) whether s[pos:] begins an HTTP auth-param
// like `username="x"` or `id=123`, explicitly rejecting Base64 token68 padding
// such as `YWJjZGU=` or `YWJjZA==` where '=' is followed by whitespace/EOL/'='.
func hasAuthParamStart(s string, pos int) bool {
	n := len(s)
	if pos >= n || !isASCIIAlpha(s[pos]) {
		return false
	}
	i := pos
	limit := i + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	for i < limit && isFieldKeyByte(s[i]) {
		i++
	}
	if i >= n || s[i] != '=' {
		return false
	}
	next := i + 1
	if next >= n {
		return false
	}
	ch := s[next]
	return ch != '=' && ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n'
}

// isAuthSchemeToken reports whether tok looks like an RFC 7235 HTTP auth-scheme
// (ASCII alpha followed by alnum/.-_ up to 32 bytes), excluding placeholders like
// "[REDACTED]".
func isAuthSchemeToken(tok string) bool {
	if len(tok) == 0 || len(tok) > 32 || !isASCIIAlpha(tok[0]) {
		return false
	}
	for i := 1; i < len(tok); i++ {
		c := tok[i]
		if !isASCIIAlnum(c) && c != '-' && c != '_' && c != '.' {
			return false
		}
	}
	return true
}

func scanAuthHeaderValueEnd(s string, start int) int {
	n := len(s)
	if start >= n {
		return n
	}
	if end, ok := scanQuotedValueEnd(s, start); ok {
		return end
	}
	i := start
	if s[i] == '\r' || s[i] == '\n' {
		if cont, ok := skipFoldedHeaderContinuation(s, i); ok {
			i = cont
		} else {
			return start
		}
	}
	// Read the first token (either an auth scheme or an opaque credential token).
	tokStart := i
	for i < n && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n' {
		i++
	}
	if i == tokStart {
		return start
	}
	tok := s[tokStart:i]
	// Preserve idempotency and trailing visible text when the value is already
	// "[REDACTED]" or starts with a "[REDACTED]" bypass prefix (e.g. "[REDACTED]tok-H1").
	if strings.HasPrefix(tok, "[REDACTED]") {
		return i
	}
	scheme := strings.ToLower(tok)

	// Look ahead past whitespace and optional folded header continuation.
	j := i
	for j < n && (s[j] == ' ' || s[j] == '\t') {
		j++
	}
	if j < n && (s[j] == '\r' || s[j] == '\n') {
		if cont, ok := skipFoldedHeaderContinuation(s, j); ok {
			j = cont
		} else {
			return i
		}
	}
	if j >= n || hasHeaderStart(s, j) {
		return i
	}

	_, isParamScheme := paramAuthSchemes[scheme]
	_, isSingleScheme := singleTokenAuthSchemes[scheme]
	isScheme := isParamScheme || isSingleScheme || isAuthSchemeToken(tok)

	// Parameterized schemes (Digest/OAuth/AWS4-HMAC-SHA256/Hawk/MAC) or unknown
	// auth schemes followed by key=val auth-params: consume all comma-separated
	// auth-params (including spaces around commas, quoted values, and folded
	// continuations), stopping cleanly before trailing visible text or next header.
	// Known single-token schemes (Basic/Bearer/DPoP/SSWS/...) and parameterized
	// schemes carrying an opaque token (no key=val) fall through to the single-token
	// branch so Base64 '=' padding never swallows trailing text and opaque tokens
	// never leak.
	if isScheme && !isSingleScheme && hasAuthParamStart(s, j) {
		lastEnd := i
		for j < n {
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j < n && (s[j] == '\r' || s[j] == '\n') {
				if cont, ok := skipFoldedHeaderContinuation(s, j); ok {
					j = cont
				} else {
					return lastEnd
				}
			}
			if j >= n || hasHeaderStart(s, j) || !hasAuthParamStart(s, j) {
				return lastEnd
			}
			for j < n && s[j] != '=' && s[j] != '\r' && s[j] != '\n' {
				j++
			}
			if j < n && s[j] == '=' {
				j++
			}
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if qEnd, ok := scanQuotedValueEnd(s, j); ok {
				j = qEnd
			} else {
				for j < n && s[j] != ',' && s[j] != ' ' && s[j] != '\t' && s[j] != '\r' && s[j] != '\n' {
					j++
				}
			}
			lastEnd = j
			// Skip optional whitespace before a comma separating auth-params.
			k := j
			for k < n && (s[k] == ' ' || s[k] == '\t') {
				k++
			}
			if k < n && s[k] == ',' {
				j = k + 1
				continue
			}
		}
		return lastEnd
	}

	// Known single-token schemes (Bearer/Basic/DPoP/SSWS/...) or unknown valid
	// RFC 7235 auth schemes (e.g. `Authorization: Custom supersecret-private-R5`):
	// redact the scheme + credential token while preserving trailing visible text.
	if isScheme && !hasURLStart(s, j) && !hasPathStartAt(s, j) {
		if qEnd, ok := scanQuotedValueEnd(s, j); ok {
			return qEnd
		}
		for j < n && s[j] != ' ' && s[j] != '\t' && s[j] != '\r' && s[j] != '\n' {
			j++
		}
		return j
	}

	return i
}

// redactKVSecrets redacts sensitive key/value pairs (including camelCase,
// dotted, indexed, and quoted-with-spaces keys, quoted/escaped-JSON values
// with nested escaped quotes, and unquoted values containing punctuation).
func redactKVSecrets(s string) string {
	if strings.IndexAny(s, ":=") < 0 {
		return s
	}
	var b strings.Builder
	b.Grow(len(s))
	pos := 0
	for pos < len(s) {
		if strings.IndexAny(s[pos:], ":=") < 0 {
			b.WriteString(s[pos:])
			break
		}
		loc := rePanicKVKeyCandidate.FindStringSubmatchIndex(s[pos:])
		if loc == nil {
			b.WriteString(s[pos:])
			break
		}
		matchEnd := pos + loc[1]
		var keyName string
		if loc[2] >= 0 && loc[3] >= 0 {
			keyName = s[pos+loc[2] : pos+loc[3]]
		} else if loc[4] >= 0 && loc[5] >= 0 {
			keyName = s[pos+loc[4] : pos+loc[5]]
		}
		sep := s[pos+loc[6] : pos+loc[7]]

		b.WriteString(s[pos:matchEnd])

		// Skip URL schemes (e.g. https://), non-sensitive keys (e.g. author=,
		// keyboard=, secretary=, authentic=), and header-only keys already
		// redacted by redactHeaderValues.
		if (sep == ":" && strings.HasPrefix(s[matchEnd:], "//")) ||
			isHeaderOnlyKey(keyName) ||
			!isSensitiveKeyName(keyName) {
			pos = matchEnd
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
	// Preserve idempotency when the value is already a standalone "[REDACTED]"
	// (e.g. after a previous pass collapsed a newline before trailing text), while
	// still redacting "[REDACTED]leak-KV1" prefix bypasses.
	const redactedMarker = "[REDACTED]"
	if strings.HasPrefix(s[start:], redactedMarker) {
		after := start + len(redactedMarker)
		if after >= n {
			return after
		}
		ch := s[after]
		if ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t' || ch == ',' || ch == ';' || ch == '&' || ch == '}' || ch == ']' || ch == ')' {
			return after
		}
	}
	if end, ok := scanQuotedValueEnd(s, start); ok {
		return end
	}
	// Unquoted KV value: consume punctuation (',', ';', '\', '}', ']', ')') as
	// part of the secret value until newline, query parameter boundary (&key=),
	// comma/semicolon-delimited next field (,key=), genuine enclosing container
	// closer (when not matching an opener inside the value, e.g. [REDACTED]),
	// or whitespace followed by a new field/URL/path. Strictly O(n).
	depthBrace, depthBracket, depthParen := 0, 0, 0
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			return i
		}
		switch ch {
		case '{':
			depthBrace++
		case '[':
			depthBracket++
		case '(':
			depthParen++
		case '}':
			if depthBrace > 0 {
				depthBrace--
			} else if isKVContainerCloser(s, i) {
				return i
			}
		case ']':
			if depthBracket > 0 {
				depthBracket--
			} else if isKVContainerCloser(s, i) {
				return i
			}
		case ')':
			if depthParen > 0 {
				depthParen--
			} else if isKVContainerCloser(s, i) {
				return i
			}
		}
		if ch == '&' && i+1 < n && hasKeyEqualsStart(s, i+1) {
			return i
		}
		if (ch == ',' || ch == ';') && i+1 < n {
			k := i + 1
			wsLimit := k + 8
			if wsLimit > n {
				wsLimit = n
			}
			for k < wsLimit && (s[k] == ' ' || s[k] == '\t') {
				k++
			}
			if k < n && hasKeyEqualsStart(s, k) {
				return i
			}
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j >= n || s[j] == '\r' || s[j] == '\n' {
				return i
			}
			if isNextFieldOrPathStart(s, j) {
				return i
			}
			i = j - 1
		}
	}
	return n
}

// endsWithFileExtension reports in O(1) whether s[start:end] ends with a
// plausible file extension like ".ics", ".json", ".txt", ".exe" (2-5 ASCII letters).
func endsWithFileExtension(s string, start, end int) bool {
	if end-start < 4 {
		return false
	}
	dot := -1
	minIdx := end - 6
	if minIdx < start {
		minIdx = start
	}
	for i := end - 1; i >= minIdx; i-- {
		if s[i] == '.' {
			dot = i
			break
		}
		if !isASCIIAlpha(s[i]) {
			return false
		}
	}
	if dot <= start || end-dot-1 < 2 || end-dot-1 > 5 {
		return false
	}
	prev := s[dot-1]
	return prev != '/' && prev != '\\' && prev != ' ' && prev != '\t'
}

// nextWordLooksLikePathPart reports in O(1) (bounded to 64 bytes) whether the
// word starting at s[pos:] contains a path separator or ends with a file extension.
func nextWordLooksLikePathPart(s string, pos int) bool {
	n := len(s)
	limit := pos + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	i := pos
	for i < limit && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n' {
		if s[i] == '\\' || s[i] == '/' {
			return true
		}
		i++
	}
	return endsWithFileExtension(s, pos, i)
}

// scanQuotedPathEnd scans a quoted path starting at s[qStart]. For single-quoted
// paths, embedded apostrophes inside folder/file names (e.g. `'C:\Users\alice\Bob's Folder\q.ics'`)
// are not treated as closing quotes unless followed by a genuine delimiter and not
// another path segment.
func scanQuotedPathEnd(s string, qStart int) (int, bool) {
	n := len(s)
	if qStart >= n {
		return qStart, false
	}
	if s[qStart] != '\'' {
		return scanQuotedValueEnd(s, qStart)
	}
	for i := qStart + 1; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			return i, true
		}
		if ch == '\'' {
			if i+1 >= n {
				return i + 1, true
			}
			next := s[i+1]
			if next == '\r' || next == '\n' || next == ',' || next == ';' || next == '}' || next == ']' || next == ')' || next == '>' {
				return i + 1, true
			}
			if next == ' ' || next == '\t' {
				j := i + 1
				for j < n && (s[j] == ' ' || s[j] == '\t') {
					j++
				}
				if j >= n || s[j] == '\r' || s[j] == '\n' || isNextFieldOrPathStart(s, j) {
					return i + 1, true
				}
				if !nextWordLooksLikePathPart(s, j) {
					return i + 1, true
				}
			}
		}
	}
	return n, true
}

// redactPaths redacts Windows drive paths, UNC paths, and sensitive Unix paths,
// including paths containing spaces, dots in directory names, or legal punctuation
// (', ", }, )) inside quotes or unquoted up to the next field boundary, trailing
// prose after the final file extension, or line end.
func redactPaths(s string) string {
	if strings.IndexAny(s, `/\`) < 0 {
		return s
	}
	const pathMarker = "[REDACTED_PATH]"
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
			isDrive := isASCIIAlpha(ch) && matchStart+1 < matchEnd && s[matchStart+1] == ':'
			isUnix := ch == '/'
			isMarkerBypass := strings.HasPrefix(s[matchStart:], pathMarker)
			if !isUNC && !isDrive && !isUnix && !isMarkerBypass {
				pathStart = matchStart + 1
			}
		}

		// If the path is wrapped in quotes (or backslash-escaped quotes), redact
		// the full quoted string so spaces and apostrophes inside the path are never leaked.
		if pathStart > pos && (s[pathStart-1] == '"' || s[pathStart-1] == '\'' || s[pathStart-1] == '`') {
			qStart := pathStart - 1
			for qStart > pos && s[qStart-1] == '\\' {
				qStart--
			}
			if end, ok := scanQuotedPathEnd(s, qStart); ok && end > qStart {
				b.WriteString(s[pos:qStart])
				b.WriteString(pathMarker)
				pos = end
				continue
			}
		}

		// Coalesce adjacent "[REDACTED_PATH]" prefix bypasses (e.g.
		// "[REDACTED_PATH]C:\Users\alice\a.ics" or "[REDACTED_PATH]/secret.ics")
		// into a single "[REDACTED_PATH]".
		writeStart := pathStart
		if writeStart-pos >= len(pathMarker) && s[writeStart-len(pathMarker):writeStart] == pathMarker {
			writeStart -= len(pathMarker)
		}

		var openDelim byte
		if pathStart > 0 && !strings.HasPrefix(s[pathStart:], pathMarker) {
			switch s[pathStart-1] {
			case '[', '(', '{':
				openDelim = s[pathStart-1]
			}
		}
		end := scanUnquotedPathEnd(s, pathStart, openDelim)
		b.WriteString(s[pos:writeStart])
		b.WriteString(pathMarker)
		pos = end
	}
	return b.String()
}

func scanUnquotedPathEnd(s string, start int, openDelim byte) int {
	n := len(s)
	// Single-pass O(n) scan: track a tentative candidateEnd after a plausible
	// file extension, resetting it whenever a path separator ('\' or '/') appears
	// later in the same segment (e.g. `archive.old private folder\s-R5.ics`), so
	// dots in directory names never truncate the path while trailing prose after
	// the final file extension (e.g. `calendar.ics for import`) is preserved.
	var closeDelim byte
	switch openDelim {
	case '[':
		closeDelim = ']'
	case '(':
		closeDelim = ')'
	case '{':
		closeDelim = '}'
	}
	candidateEnd := -1
	depthDelim := 0
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			if candidateEnd > 0 && !endsWithFileExtension(s, start, i) {
				return candidateEnd
			}
			return i
		}
		if (ch == '\\' || ch == '/') && i > start {
			candidateEnd = -1
		}
		if closeDelim != 0 {
			if ch == openDelim {
				depthDelim++
			} else if ch == closeDelim {
				if depthDelim > 0 {
					depthDelim--
				} else if i+1 >= n || s[i+1] == ' ' || s[i+1] == '\t' || s[i+1] == '\r' || s[i+1] == '\n' || s[i+1] == ',' || s[i+1] == ';' {
					return i
				}
			}
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j >= n || s[j] == '\r' || s[j] == '\n' {
				if candidateEnd > 0 && !endsWithFileExtension(s, start, i) {
					return candidateEnd
				}
				return i
			}
			if isNextFieldOrPathStart(s, j) {
				if candidateEnd > 0 && !endsWithFileExtension(s, start, i) {
					return candidateEnd
				}
				return i
			}
			if candidateEnd < 0 {
				checkEnd := i
				if checkEnd > start && (s[checkEnd-1] == ',' || s[checkEnd-1] == ';') {
					checkEnd--
				}
				if endsWithFileExtension(s, start, checkEnd) {
					candidateEnd = checkEnd
				}
			}
			i = j - 1
		}
	}
	if candidateEnd > 0 && !endsWithFileExtension(s, start, n) {
		return candidateEnd
	}
	return n
}

func hasAnySubstring(s string, subs ...string) bool {
	for _, sub := range subs {
		if strings.Contains(s, sub) {
			return true
		}
	}
	return false
}

// sanitizeAsyncPanicValue removes sensitive tokens, credentials, local paths, and
// control characters (C0, DEL, and C1 via unicode.IsControl) from a recovered
// panic value before logging.
func sanitizeAsyncPanicValue(r any) string {
	raw := fmt.Sprintf("%v", r)
	raw = strings.Map(func(ch rune) rune {
		if ch == '\r' || ch == '\n' || ch == '\t' {
			return ch
		}
		if unicode.IsControl(ch) {
			return ' '
		}
		return ch
	}, raw)
	lower := strings.ToLower(raw)
	if hasAnySubstring(lower, "cookie", "authorization") {
		raw = redactHeaderValues(raw)
		lower = strings.ToLower(raw)
	}
	if strings.Contains(raw, "://") {
		raw = rePanicURLCreds.ReplaceAllString(raw, "${1}[REDACTED]@")
	}
	if hasAnySubstring(lower, "bearer", "basic", "digest", "token") {
		raw = rePanicAuthScheme.ReplaceAllString(raw, "${1} [REDACTED]")
	}
	raw = redactKVSecrets(raw)
	if hasAnySubstring(raw, "eyJ", "AKIA", "github_pat_", "sk-", "gh", "glpat-", "AIza", "xox") {
		raw = rePanicTokenPrefix.ReplaceAllString(raw, "[REDACTED]")
	}
	raw = redactPaths(raw)
	raw = strings.Join(strings.Fields(raw), " ")

	const truncSuffix = "...(truncated)"
	runes := []rune(raw)
	if len(runes) > asyncPanicValueMaxRunes {
		keep := asyncPanicValueMaxRunes - len(truncSuffix)
		if keep < 0 {
			keep = 0
		}
		raw = string(runes[:keep]) + truncSuffix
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

// truncateUTF8Bytes truncates s to at most maxBytes bytes on a valid UTF-8
// boundary, preserving a trailing newline when applicable.
func truncateUTF8Bytes(s string, maxBytes int) string {
	if maxBytes <= 0 {
		return ""
	}
	if len(s) <= maxBytes {
		return s
	}
	const suffix = "\n... (truncated)\n"
	if maxBytes > len(suffix) {
		cutoff := maxBytes - len(suffix)
		for cutoff > 0 && (s[cutoff]&0xc0) == 0x80 {
			cutoff--
		}
		return s[:cutoff] + suffix
	}
	if strings.HasSuffix(s, "\n") && maxBytes >= 1 {
		cutoff := maxBytes - 1
		for cutoff > 0 && (s[cutoff]&0xc0) == 0x80 {
			cutoff--
		}
		return s[:cutoff] + "\n"
	}
	cutoff := maxBytes
	for cutoff > 0 && (s[cutoff]&0xc0) == 0x80 {
		cutoff--
	}
	return s[:cutoff]
}

// appendBoundedAsyncPanicLog appends msg to logPath under a mutex, rotating to
// logPath+".1" once appending would exceed maxBytes. Single entries exceeding
// maxBytes are truncated on a valid UTF-8 boundary so the active log file never
// exceeds maxBytes.
func appendBoundedAsyncPanicLog(logPath, msg string, maxBytes int64) error {
	if logPath == "" || msg == "" {
		return nil
	}
	if maxBytes <= 0 {
		maxBytes = asyncPanicLogMaxBytes
	}
	if int64(len(msg)) > maxBytes {
		msg = truncateUTF8Bytes(msg, int(maxBytes))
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
