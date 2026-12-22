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
	rePanicHeaderKey      = regexp.MustCompile(`\b((?:` + asciiCI("set-") + `)?` + asciiCI("cookie") + `|(?:` + asciiCI("proxy-") + `)?` + asciiCI("authorization") + `)\b(?:\\*(["']))?[ \t]*[:=][ \t]*`)
	rePanicAuthScheme     = regexp.MustCompile(`\b(` + asciiCI("Bearer") + `|` + asciiCIWithLongS("Basic") + `|` + asciiCIWithLongS("Digest") + `|` + asciiCI("Token") + `)[ \t]+`)
	rePanicKVKeyCandidate = regexp.MustCompile(`(?:["']([A-Za-z0-9_.\-\[\] ]+)\\*["']|(?:^|[^A-Za-z0-9_.\-\[\]])([A-Za-z0-9_][A-Za-z0-9_.\-\[\]]*))[ \t]*([:=])[ \t]*`)
	rePanicTokenPrefix    = regexp.MustCompile(`\b(?:eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{4,}|AKIA[0-9A-Z]{16}|github_pat_[A-Za-z0-9_]{16,}|sk-[A-Za-z0-9_-]{8,}|gh[pousr]_[A-Za-z0-9]{8,}|glpat-[A-Za-z0-9_-]{8,}|AIza[0-9A-Za-z_-]{16,}|xox[baprs]-[A-Za-z0-9-]{8,})\b`)
	rePanicPathStart      = regexp.MustCompile(`(?:^|[^A-Za-z0-9_])[A-Za-z]:[\\/]|(?:^|[^A-Za-z0-9_\\])\\` + asciiCI("Users") + `\\|(?:^|[^A-Za-z0-9_./])/(?:Users|home|tmp|var|etc|root|private|opt|mnt|srv|Volumes|workspace|data|Applications)/|\\\\[^\s\\'"` + "`" + `]+\\|\[REDACTED_PATH\][\\/]`)
	rePanicHomeDir        = regexp.MustCompile(`(?:[A-Za-z]:[\\/]` + asciiCI("Users") + `[\\/][^\\/\r\n]+|/(?:` + asciiCI("Users") + `|` + asciiCI("home") + `)/[^/\r\n]+)`)

	sensitiveKeyWords = map[string]struct{}{
		"password":      {},
		"passwords":     {},
		"passwd":        {},
		"passphrase":    {},
		"passkey":       {},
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

	secretKeyQualifiers = map[string]struct{}{
		"api":          {},
		"private":      {},
		"priv":         {},
		"secret":       {},
		"access":       {},
		"signing":      {},
		"sign":         {},
		"encrypt":      {},
		"encryption":   {},
		"decrypt":      {},
		"decryption":   {},
		"master":       {},
		"session":      {},
		"auth":         {},
		"client":       {},
		"app":          {},
		"consumer":     {},
		"license":      {},
		"ssh":          {},
		"gpg":          {},
		"pgp":          {},
		"tls":          {},
		"ssl":          {},
		"hmac":         {},
		"aes":          {},
		"rsa":          {},
		"ecdsa":        {},
		"ed25519":      {},
		"jwt":          {},
		"token":        {},
		"shared":       {},
		"symmetric":    {},
		"pass":         {},
		"recovery":     {},
		"backup":       {},
		"webhook":      {},
		"service":      {},
		"admin":        {},
		"root":         {},
		"device":       {},
		"account":      {},
		"storage":      {},
		"subscription": {},
		"refresh":      {},
		"bearer":       {},
		"oauth":        {},
		"crypto":       {},
		"cipher":       {},
		"pem":          {},
		"material":     {},
	}

	nonSecretMetadataSuffixes = map[string]struct{}{
		"method":     {},
		"policy":     {},
		"algorithm":  {},
		"alg":        {},
		"type":       {},
		"mode":       {},
		"scheme":     {},
		"provider":   {},
		"issuer":     {},
		"audience":   {},
		"scope":      {},
		"scopes":     {},
		"format":     {},
		"version":    {},
		"length":     {},
		"len":        {},
		"size":       {},
		"bits":       {},
		"count":      {},
		"attempts":   {},
		"enabled":    {},
		"disabled":   {},
		"required":   {},
		"valid":      {},
		"present":    {},
		"configured": {},
		"status":     {},
		"state":      {},
		"error":      {},
		"err":        {},
		"reason":     {},
		"timeout":    {},
		"ttl":        {},
		"interval":   {},
		"duration":   {},
	}

	knownStandardHTTPHeaders = map[string]struct{}{
		"Authorization":             {},
		"Proxy-Authorization":       {},
		"Cookie":                    {},
		"Set-Cookie":                {},
		"Host":                      {},
		"Accept":                    {},
		"Accept-Encoding":           {},
		"Accept-Language":           {},
		"Content-Type":              {},
		"Content-Length":            {},
		"Cache-Control":             {},
		"Transfer-Encoding":         {},
		"User-Agent":                {},
		"WWW-Authenticate":          {},
		"Proxy-Authenticate":        {},
		"Strict-Transport-Security": {},
		"If-None-Match":             {},
		"If-Modified-Since":         {},
		"Last-Modified":             {},
		"Origin":                    {},
		"Referer":                   {},
		"Date":                      {},
		"Server":                    {},
		"Connection":                {},
		"Location":                  {},
		"Allow":                     {},
		"Vary":                      {},
		"ETag":                      {},
		"Range":                     {},
		"Expect":                    {},
		"Pragma":                    {},
		"Trailer":                   {},
		"Upgrade":                   {},
		"Via":                       {},
		"Warning":                   {},
		"Age":                       {},
		"Expires":                   {},
		"Forwarded":                 {},
		"Link":                      {},
	}
)

func asciiLowerByte(b byte) byte {
	if b >= 'A' && b <= 'Z' {
		return b - 'A' + 'a'
	}
	return b
}

func asciiToLower(s string) string {
	for i := 0; i < len(s); i++ {
		if s[i] >= 'A' && s[i] <= 'Z' {
			b := make([]byte, len(s))
			copy(b, s[:i])
			for j := i; j < len(s); j++ {
				b[j] = asciiLowerByte(s[j])
			}
			return string(b)
		}
	}
	return s
}

func asciiCI(word string) string {
	var b strings.Builder
	b.Grow(len(word) * 4)
	for i := 0; i < len(word); i++ {
		c := word[i]
		if c >= 'a' && c <= 'z' {
			b.WriteByte('[')
			b.WriteByte(c - 'a' + 'A')
			b.WriteByte(c)
			b.WriteByte(']')
		} else if c >= 'A' && c <= 'Z' {
			b.WriteByte('[')
			b.WriteByte(c)
			b.WriteByte(c - 'A' + 'a')
			b.WriteByte(']')
		} else {
			b.WriteByte(c)
		}
	}
	return b.String()
}

func asciiCIWithLongS(word string) string {
	var b strings.Builder
	b.Grow(len(word) * 8)
	for i := 0; i < len(word); i++ {
		c := word[i]
		if c == 's' || c == 'S' {
			b.WriteString(`[Ss\x{017f}]`)
		} else if c >= 'a' && c <= 'z' {
			b.WriteByte('[')
			b.WriteByte(c - 'a' + 'A')
			b.WriteByte(c)
			b.WriteByte(']')
		} else if c >= 'A' && c <= 'Z' {
			b.WriteByte('[')
			b.WriteByte(c)
			b.WriteByte(c - 'A' + 'a')
			b.WriteByte(']')
		} else {
			b.WriteByte(c)
		}
	}
	return b.String()
}

// asciiFoldLongSLower lowercases ASCII A-Z and folds Unicode U+017F ('ſ', UTF-8 0xC5 0xBF)
// to ASCII 's' so fast-path substring checks and auth-scheme matchers share identical folding.
func asciiFoldLongSLower(s string) string {
	needsFold := false
	for i := 0; i < len(s); i++ {
		if (s[i] >= 'A' && s[i] <= 'Z') || (s[i] == 0xc5 && i+1 < len(s) && s[i+1] == 0xbf) {
			needsFold = true
			break
		}
	}
	if !needsFold {
		return s
	}
	b := make([]byte, 0, len(s))
	for i := 0; i < len(s); i++ {
		if s[i] == 0xc5 && i+1 < len(s) && s[i+1] == 0xbf {
			b = append(b, 's')
			i++
			continue
		}
		b = append(b, asciiLowerByte(s[i]))
	}
	return string(b)
}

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
	switch asciiToLower(strings.TrimSpace(key)) {
	case "cookie", "set-cookie", "authorization", "proxy-authorization":
		return true
	default:
		return false
	}
}

func isSensitiveWord(word string) bool {
	if _, ok := sensitiveKeyWords[word]; ok {
		return true
	}
	if len(word) >= 4 && word[len(word)-1] == 's' {
		if _, ok := sensitiveKeyWords[word[:len(word)-1]]; ok {
			return true
		}
	}
	return false
}

// isSensitiveKeyName splits a candidate key on separators (_, -, ., space, [])
// and camelCase / acronym boundaries so words like "author", "keyboard",
// "secretary", "authentic", "publicKey", "authMethod", "passwordPolicy", and
// "signatureAlgorithm" are not false-positived while camelCase, compact plural,
// digit-prefixed, and composite names like "secretValue", "passwordHash",
// "apiKeyExpires", "2fa_token", "apikeys", "clientsecrets", "_password",
// "password[0]", "secret.value", and "password hash" are reliably detected.
func isSensitiveKeyName(key string) bool {
	n := len(key)
	if n == 0 {
		return false
	}
	var prevWord string
	var lastNonDigitWord string
	hasSensitiveWord := false
	hasSessionID := false
	hasKeyWord := false
	hasSecretKeyQualifier := false
	hasPublicQualifier := false
	nonDigitWordCount := 0
	i := 0
	for i < n {
		for i < n && !isASCIIAlnum(key[i]) {
			i++
		}
		if i >= n {
			break
		}
		start := i
		isNum := isASCIIDigit(key[i])
		if isNum {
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
		word := asciiToLower(key[start:i])
		if !isNum {
			nonDigitWordCount++
			lastNonDigitWord = word
		}
		if isSensitiveWord(word) {
			hasSensitiveWord = true
		}
		if prevWord == "session" && word == "id" {
			hasSessionID = true
		}
		if word == "key" || word == "keys" {
			hasKeyWord = true
		} else if word == "public" || word == "pub" {
			hasPublicQualifier = true
		} else if _, ok := secretKeyQualifiers[word]; ok {
			hasSecretKeyQualifier = true
		}
		prevWord = word
	}
	if nonDigitWordCount >= 2 {
		if _, isMeta := nonSecretMetadataSuffixes[lastNonDigitWord]; isMeta {
			return false
		}
	}
	if hasSensitiveWord || hasSessionID {
		return true
	}
	if hasKeyWord && !hasPublicQualifier {
		if nonDigitWordCount == 1 || hasSecretKeyQualifier {
			return true
		}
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

// hasCanonicalHeaderStart reports in O(1) (bounded by asyncPanicMaxKeyScanLen) whether
// s[pos:] begins a strictly whitelisted canonical HTTP header (`X-[A-Za-z0-9-]+: ` or
// a known standard HTTP header such as `Authorization: `, `Cookie: `, `Set-Cookie: `,
// `Content-Type: `). Arbitrary lowercase `word:` or unknown words return false so
// unquoted auth/cookie headers are never prematurely terminated.
func hasCanonicalHeaderStart(s string, pos int) bool {
	n := len(s)
	if pos >= n || s[pos] < 'A' || s[pos] > 'Z' {
		return false
	}
	i := pos
	limit := pos + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	for i < limit && (isASCIIAlnum(s[i]) || s[i] == '-') {
		i++
	}
	if i == pos || i >= n || s[i] != ':' {
		return false
	}
	if i+1 >= n || (s[i+1] != ' ' && s[i+1] != '\t') {
		return false
	}
	name := s[pos:i]
	if _, ok := knownStandardHTTPHeaders[name]; ok {
		return true
	}
	// Allow canonical X-* extension headers (e.g. X-Request-Id, X-Trace-Id, X-API-Key).
	if len(name) >= 3 && name[0] == 'X' && name[1] == '-' {
		segStart := true
		for k := 2; k < len(name); k++ {
			c := name[k]
			if c == '-' {
				if segStart {
					return false
				}
				segStart = true
				continue
			}
			if segStart && (c < 'A' || c > 'Z') {
				return false
			}
			segStart = false
		}
		return !segStart
	}
	return false
}

// hasKeyEqualsStart reports in O(1) whether s[pos:] begins a `key=` (with key length >= 2)
// or quoted `"key":` / `"key"=` field.
func hasKeyEqualsStart(s string, pos int) bool {
	n := len(s)
	if pos >= n {
		return false
	}
	i, quote, quoted := skipQuotedKeyPrefix(s, pos)
	if i >= n || (!isASCIIAlnum(s[i]) && s[i] != '_') {
		return false
	}
	keyStart := i
	hasAlpha := false
	limit := i + asyncPanicMaxKeyScanLen
	if limit > n {
		limit = n
	}
	for i < limit && (isFieldKeyByte(s[i]) || (quoted && s[i] == ' ')) {
		if isASCIIAlpha(s[i]) {
			hasAlpha = true
		}
		i++
	}
	if !hasAlpha || (!quoted && i-keyStart < 2) {
		return false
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

// hasPathStartAt reports in O(1) whether s[pos:] begins a Windows drive, UNC,
// root-relative \Users\, or sensitive Unix path.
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
	if pos+7 <= n && s[pos] == '\\' && s[pos+6] == '\\' && asciiToLower(s[pos+1:pos+6]) == "users" {
		return true
	}
	if s[pos] == '/' {
		rest := s[pos:]
		for _, pfx := range []string{"/Users/", "/home/", "/tmp/", "/var/", "/etc/", "/root/", "/private/", "/opt/", "/mnt/", "/srv/", "/Volumes/", "/workspace/", "/data/", "/Applications/"} {
			if strings.HasPrefix(rest, pfx) {
				return true
			}
		}
	}
	return false
}

func hasRedactedPathMarkerAt(s string, pos int) bool {
	return strings.HasPrefix(s[pos:], "[REDACTED_PATH]")
}

func isKVNextBoundary(s string, pos int) bool {
	if hasKeyEqualsStart(s, pos) || hasCanonicalHeaderStart(s, pos) || hasURLStart(s, pos) || hasPathStartAt(s, pos) || hasRedactedPathMarkerAt(s, pos) {
		return true
	}
	if pos+1 < len(s) {
		ch := s[pos]
		if ch == '(' || ch == '[' || ch == '{' || ch == '<' || ch == '"' || ch == '\'' {
			return hasPathStartAt(s, pos+1) || hasRedactedPathMarkerAt(s, pos+1)
		}
	}
	return false
}

func isPathNextBoundary(s string, pos int) bool {
	return isKVNextBoundary(s, pos)
}

// scanQuotedValueBounds scans a quoted value starting at s[start] in O(n) time,
// returning the opening/closing quote delimiters when properly closed so callers
// can preserve quote framing (e.g. `password="[REDACTED]"`) for strict idempotency.
func scanQuotedValueBounds(s string, start int) (openPrefix, closeSuffix string, end int, closed bool, ok bool) {
	n := len(s)
	if start >= n {
		return "", "", start, false, false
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
			delim := s[start : j+1]
			trailingBS := 0
			for i := j + 1; i < n; i++ {
				ch := s[i]
				if ch == '\r' || ch == '\n' {
					return delim, "", i, false, true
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
						return delim, "", i - bs, false, true
					}
					if (bs-bsCount)%step == 0 {
						innerBS := (bs - bsCount) / step
						if innerBS%2 == 0 {
							return delim, delim, i + 1, true, true
						}
						// Odd inner backslash count means an escaped quote inside the value.
					}
					continue
				}
				trailingBS = 0
			}
			return delim, "", n, false, true
		}
		return "", "", start, false, false
	}
	if s[start] == '"' || s[start] == '\'' || s[start] == '`' {
		quote := s[start]
		delim := s[start : start+1]
		for i := start + 1; i < n; i++ {
			if s[i] == '\r' || s[i] == '\n' {
				return delim, "", i, false, true
			}
			if quote != '`' && s[i] == '\\' && i+1 < n {
				i++
				continue
			}
			if s[i] == quote {
				return delim, delim, i + 1, true, true
			}
		}
		return delim, "", n, false, true
	}
	return "", "", start, false, false
}

// scanQuotedValueEnd scans a quoted value starting at s[start] in O(n) time.
func scanQuotedValueEnd(s string, start int) (int, bool) {
	_, _, end, _, ok := scanQuotedValueBounds(s, start)
	return end, ok
}

// isKVContainerCloser reports in O(1) whether s[idx] ('}', ']', ')') genuinely
// closes an enclosing container (at EOF or immediately before a genuine next
// structural boundary), rather than being punctuation inside an unquoted secret
// value such as `password=abc} tail-KV4` or `password=abc}tail-KV4`.
func isKVContainerCloser(s string, idx int) bool {
	n := len(s)
	j := idx + 1
	// Allow a small bounded run of nested closers (and enclosing quotes) right at EOF/boundary.
	limit := j + 8
	if limit > n {
		limit = n
	}
	for j < limit && (s[j] == '}' || s[j] == ']' || s[j] == ')' || s[j] == '"' || s[j] == '\'') {
		j++
	}
	if j >= n {
		return true
	}
	if s[j] == ',' || s[j] == ';' {
		k := j + 1
		wsLimit := k + 8
		if wsLimit > n {
			wsLimit = n
		}
		for k < wsLimit && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n') {
			k++
		}
		return k >= n || isKVNextBoundary(s, k)
	}
	if s[j] == ' ' || s[j] == '\t' || s[j] == '\r' || s[j] == '\n' {
		k := j + 1
		wsLimit := k + 8
		if wsLimit > n {
			wsLimit = n
		}
		for k < wsLimit && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n') {
			k++
		}
		return k >= n || isKVNextBoundary(s, k)
	}
	return false
}

// redactHeaderValues redacts the full value of Cookie/Set-Cookie and
// Authorization/Proxy-Authorization headers (including multi-segment cookies,
// all auth schemes including unknown/Unicode/parameterized with BWS around '=',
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
		keyQuoted := loc[4] >= 0 && loc[5] > loc[4]
		b.WriteString(s[pos:matchEnd])

		if keyQuoted {
			if openPfx, closeSfx, qEnd, closed, ok := scanQuotedValueBounds(s, matchEnd); ok && qEnd > matchEnd {
				if closed {
					b.WriteString(openPfx)
					b.WriteString("[REDACTED]")
					b.WriteString(closeSfx)
				} else {
					b.WriteString("[REDACTED]")
				}
				pos = qEnd
				continue
			}
		}

		valEnd := scanHeaderValueEnd(s, matchEnd, keyQuoted)
		if valEnd > matchEnd {
			b.WriteString("[REDACTED]")
		}
		pos = valEnd
	}
	return b.String()
}

// skipFoldedHeaderContinuation checks whether s[nlPos:] is a newline followed by
// an HTTP header continuation line (SP/HTAB + non-empty content). Per RFC 7230
// obs-fold, any indented line is a continuation of the previous header, never a
// new header.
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
	return k, true
}

// scanHeaderValueEnd consumes the entire value of an Authorization/Proxy-Authorization
// or Cookie/Set-Cookie header in O(n) time without trusting "[REDACTED]" prefixes:
//   - For quoted JSON/struct keys (e.g. `"Authorization": "..."`, `\"Cookie\":\"...\"`),
//     consumes the full quoted string value.
//   - For unquoted HTTP headers, consumes the entire header value across commas,
//     braces, BWS around '=', quoted segments, arbitrary lowercase `word:` tokens,
//     and folded continuation lines until EOF, an unmatched enclosing '}' at EOF/quote,
//     or the start of a strictly whitelisted canonical HTTP header. Using the same
//     boundary rule across spaces and unindented newlines guarantees 1-pass idempotency
//     after whitespace flattening.
func scanHeaderValueEnd(s string, start int, keyQuoted bool) int {
	n := len(s)
	if start >= n {
		return n
	}
	if keyQuoted {
		if end, ok := scanQuotedValueEnd(s, start); ok {
			return end
		}
	}
	depthBrace := 0
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			if cont, ok := skipFoldedHeaderContinuation(s, i); ok {
				i = cont - 1
				continue
			}
			j := i + 1
			for j < n && (s[j] == '\r' || s[j] == '\n') {
				j++
			}
			if j >= n || hasCanonicalHeaderStart(s, j) {
				return i
			}
			i = j - 1
			continue
		}
		if ch == '"' {
			if qEnd, ok := scanQuotedValueEnd(s, i); ok && qEnd > i {
				i = qEnd - 1
				continue
			}
		}
		if ch == '{' {
			depthBrace++
		} else if ch == '}' {
			if depthBrace > 0 {
				depthBrace--
			} else if i+1 >= n || (i+2 == n && (s[i+1] == '"' || s[i+1] == '\'')) {
				return i
			}
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j < n && hasCanonicalHeaderStart(s, j) {
				return i
			}
			i = j - 1
		}
	}
	return n
}

func isAuthTokenByte(b byte) bool {
	return isASCIIAlnum(b) || b == '.' || b == '_' || b == '~' || b == '+' || b == '/' || b == '=' || b == '-'
}

// looksLikeCredentialToken distinguishes bare credential tokens (containing digits,
// token punctuation, mixed case, or long opaque strings) from ordinary English prose
// words such as "expired", "invalid", "missing", or "revoked" after bare "Token ".
func looksLikeCredentialToken(tok string) bool {
	tok = strings.TrimRight(tok, ".")
	if len(tok) < 4 {
		return false
	}
	if len(tok) >= 20 {
		return true
	}
	hasUpperAfterFirst := false
	for i := 0; i < len(tok); i++ {
		c := tok[i]
		if isASCIIDigit(c) || c == '_' || c == '-' || c == '.' || c == '+' || c == '/' || c == '=' || c == '~' {
			return true
		}
		if i > 0 && c >= 'A' && c <= 'Z' {
			hasUpperAfterFirst = true
		}
	}
	return hasUpperAfterFirst
}

// redactBareAuthSchemes redacts bare auth schemes (Bearer, Basic/Baſic, Digest/Digeſt,
// and credential-like bare Token values) without falsely redacting diagnostic prose
// like "Token expired".
func redactBareAuthSchemes(s string) string {
	var b strings.Builder
	b.Grow(len(s))
	pos := 0
	n := len(s)
	for pos < n {
		loc := rePanicAuthScheme.FindStringSubmatchIndex(s[pos:])
		if loc == nil {
			b.WriteString(s[pos:])
			break
		}
		matchStart := pos + loc[0]
		matchEnd := pos + loc[1]
		scheme := asciiFoldLongSLower(s[pos+loc[2] : pos+loc[3]])
		b.WriteString(s[pos:matchEnd])

		if matchEnd >= n {
			pos = matchEnd
			break
		}

		// If the scheme word is itself the value of a KV pair (e.g. `tokenType=Bearer authEnabled=true`),
		// do not treat the following field as a bare credential.
		if matchStart > 0 && s[matchStart-1] == '=' {
			pos = matchEnd
			continue
		}

		if scheme == "digest" {
			valEnd := scanHeaderValueEnd(s, matchEnd, false)
			if valEnd > matchEnd {
				b.WriteString("[REDACTED]")
			}
			pos = valEnd
			continue
		}

		if hasKeyEqualsStart(s, matchEnd) {
			pos = matchEnd
			continue
		}

		end := matchEnd
		for end < n && isAuthTokenByte(s[end]) {
			end++
		}
		tok := s[matchEnd:end]
		shouldRedact := len(tok) >= 4
		if scheme == "token" {
			shouldRedact = looksLikeCredentialToken(tok)
		}
		if shouldRedact {
			b.WriteString("[REDACTED]")
			pos = end
		} else {
			pos = matchEnd
		}
	}
	return b.String()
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
		// keyboard=, secretary=, authentic=), KV values followed by spaced colon
		// (e.g. `tokenType=Bearer :...`), and header-only keys already redacted
		// by redactHeaderValues.
		if (sep == ":" && strings.HasPrefix(s[matchEnd:], "//")) ||
			(loc[4] >= 0 && pos+loc[4] > 0 && s[pos+loc[4]-1] == '=' && loc[6] > loc[5]) ||
			isHeaderOnlyKey(keyName) ||
			!isSensitiveKeyName(keyName) {
			pos = matchEnd
			continue
		}

		hasSepWS := matchEnd > pos+loc[7]
		valEnd, openPfx, closeSfx := scanKVValueEndWithQuotes(s, matchEnd, hasSepWS)
		if valEnd > matchEnd {
			b.WriteString(openPfx)
			b.WriteString("[REDACTED]")
			b.WriteString(closeSfx)
		}
		pos = valEnd
	}
	return b.String()
}

// isKVQuotedAfterBoundary reports in O(1) whether s[end:] immediately after a
// closing quote of a KV value is a proven structural boundary (EOF, enclosing
// container closer, &key=, or comma/semicolon/whitespace followed by a structural
// next field/header/URL/path boundary). Plain trailing text after a closing quote
// (e.g. `password="abc"def` or `password="abc" tail`) returns false so the scanner
// continues conservatively to the next proven boundary.
func isKVQuotedAfterBoundary(s string, end int) bool {
	n := len(s)
	if end >= n {
		return true
	}
	ch := s[end]
	if ch == '}' || ch == ']' || ch == ')' {
		return isKVContainerCloser(s, end)
	}
	if ch == '&' {
		return end+1 < n && hasKeyEqualsStart(s, end+1)
	}
	if ch == ',' || ch == ';' {
		k := end + 1
		wsLimit := k + 8
		if wsLimit > n {
			wsLimit = n
		}
		for k < wsLimit && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n') {
			k++
		}
		return k >= n || isKVNextBoundary(s, k)
	}
	if ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' {
		k := end + 1
		wsLimit := k + 8
		if wsLimit > n {
			wsLimit = n
		}
		for k < wsLimit && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n') {
			k++
		}
		return k >= n || isKVNextBoundary(s, k)
	}
	return false
}

func scanKVValueEndWithQuotes(s string, start int, hasSepWS bool) (int, string, string) {
	n := len(s)
	if start >= n {
		return n, "", ""
	}
	if hasSepWS || s[start] == '\r' || s[start] == '\n' {
		k := start
		for k < n && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n') {
			k++
		}
		if k >= n || isKVNextBoundary(s, k) {
			return start, "", ""
		}
	}
	if s[start] == '\'' {
		for i := start + 1; i < n; i++ {
			ch := s[i]
			if ch == '\r' || ch == '\n' {
				break
			}
			if ch == '\\' && i+1 < n {
				i++
				continue
			}
			if ch == '\'' && isKVQuotedAfterBoundary(s, i+1) {
				return i + 1, "'", "'"
			}
		}
	} else if openPfx, closeSfx, end, closed, ok := scanQuotedValueBounds(s, start); ok {
		if closed && (s[start] == '\\' || isKVQuotedAfterBoundary(s, end)) {
			return end, openPfx, closeSfx
		}
		if closed {
			start = end
		}
	}
	// Unquoted KV value (or quoted value with unprovable trailing text):
	// consume spaces, tabs, newlines, and punctuation (including '}', ']', ')',
	// ',', ';', '\') as part of the secret value until EOF, query parameter
	// boundary (&key=), genuine next structural boundary after whitespace or
	// ','/';', or genuine enclosing container closer. Strictly O(n) and
	// naturally 1-pass idempotent after whitespace flattening.
	depthBrace, depthBracket, depthParen := 0, 0, 0
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r' || s[j] == '\n') {
				j++
			}
			if j >= n || isKVNextBoundary(s, j) {
				return i, "", ""
			}
			i = j - 1
			continue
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
				return i, "", ""
			}
		case ']':
			if depthBracket > 0 {
				depthBracket--
			} else if isKVContainerCloser(s, i) {
				return i, "", ""
			}
		case ')':
			if depthParen > 0 {
				depthParen--
			} else if isKVContainerCloser(s, i) {
				return i, "", ""
			}
		}
		if ch == '&' && i+1 < n && hasKeyEqualsStart(s, i+1) {
			return i, "", ""
		}
		if (ch == ',' || ch == ';') && i+1 < n {
			k := i + 1
			wsLimit := k + 8
			if wsLimit > n {
				wsLimit = n
			}
			for k < wsLimit && (s[k] == ' ' || s[k] == '\t' || s[k] == '\r' || s[k] == '\n') {
				k++
			}
			if k < n && isKVNextBoundary(s, k) {
				return i, "", ""
			}
		}
	}
	return n, "", ""
}

// scanQuotedPathEnd scans a quoted path starting at s[qStart] in single-pass O(n)
// without heuristic guessing. For double/backtick/escaped quotes it uses exact
// escape-aware matching. For single-quoted paths it handles embedded apostrophes
// (e.g. `'C:\Users\alice\Rock' n Roll\a.ics'`, `'C:\Users\alice\Bob')s\a.ics'`)
// by stopping only at a closing quote followed by EOF/EOL, a proven structural
// boundary, or another quoted path, otherwise extending to the last candidate
// closing quote on the line.
func scanQuotedPathEnd(s string, qStart int) (int, bool) {
	n := len(s)
	if qStart >= n {
		return qStart, false
	}
	if s[qStart] != '\'' {
		return scanQuotedValueEnd(s, qStart)
	}
	lastQuote := -1
	for i := qStart + 1; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			if lastQuote > 0 {
				return lastQuote, true
			}
			return i, true
		}
		if ch == '\\' && i+1 < n && s[i+1] == '\'' {
			i++
			continue
		}
		if lastQuote > 0 && (ch == ' ' || ch == '\t') {
			k := i + 1
			for k < n && (s[k] == ' ' || s[k] == '\t') {
				k++
			}
			if k < n && isPathNextBoundary(s, k) {
				return lastQuote, true
			}
		}
		if ch == '\'' {
			if i+1 >= n || s[i+1] == '\r' || s[i+1] == '\n' {
				return i + 1, true
			}
			next := s[i+1]
			if next == ',' || next == ';' {
				k := i + 2
				for k < n && (s[k] == ' ' || s[k] == '\t') {
					k++
				}
				if k >= n || s[k] == '\r' || s[k] == '\n' || isPathNextBoundary(s, k) {
					return i + 1, true
				}
				lastQuote = i + 1
				continue
			}
			if next == ' ' || next == '\t' {
				k := i + 1
				for k < n && (s[k] == ' ' || s[k] == '\t') {
					k++
				}
				if k >= n || s[k] == '\r' || s[k] == '\n' || isPathNextBoundary(s, k) {
					return i + 1, true
				}
				lastQuote = i + 1
				continue
			}
			if next == ')' || next == ']' || next == '}' || next == '>' {
				if isUnmatchedPathCloserAfter(s, i+1) {
					lastQuote = i + 1
				}
			}
		}
	}
	if lastQuote > 0 {
		return lastQuote, true
	}
	return n, true
}

func matchingPathCloser(opener byte) byte {
	switch opener {
	case '[':
		return ']'
	case '(':
		return ')'
	case '{':
		return '}'
	case '<':
		return '>'
	default:
		return 0
	}
}

// redactPaths redacts Windows drive paths, UNC paths, \Users\ paths, and sensitive
// Unix paths using conservative hard boundaries (newlines, structural `,key=` /
// `;key=` / `key=` fields, canonical headers, URLs, next paths, and paired
// enclosing wrappers `[...]`, `(...)`, `{...}`, `<...>`).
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
		for pathStart < matchEnd && !hasPathStartAt(s, pathStart) && !strings.HasPrefix(s[pathStart:], pathMarker) {
			pathStart++
		}

		// If the path is wrapped in quotes (or backslash-escaped quotes), redact
		// the full quoted string so spaces and apostrophes inside the path are never leaked.
		// Verify the quote is an opening quote (preceded by BOS or delimiter), not a closing
		// quote of an adjacent token such as `"[REDACTED]"/home/...`.
		if pathStart > pos && (s[pathStart-1] == '"' || s[pathStart-1] == '\'' || s[pathStart-1] == '`') {
			qStart := pathStart - 1
			for qStart > pos && s[qStart-1] == '\\' {
				qStart--
			}
			isOpeningQuote := qStart == 0
			if !isOpeningQuote {
				prev := s[qStart-1]
				isOpeningQuote = prev == ' ' || prev == '\t' || prev == '\r' || prev == '\n' ||
					prev == '=' || prev == ':' || prev == ',' || prev == ';' ||
					prev == '(' || prev == '[' || prev == '{' || prev == '<'
			}
			if isOpeningQuote {
				if end, ok := scanQuotedPathEnd(s, qStart); ok && end > qStart {
					emitStart := qStart
					if emitStart-pos >= len(pathMarker) && s[emitStart-len(pathMarker):emitStart] == pathMarker {
						emitStart -= len(pathMarker)
					}
					nextPos := end
					if nextPos < len(s) && (s[nextPos] == '/' || s[nextPos] == '\\') {
						nextPos, _ = scanUnquotedPathEnd(s, nextPos, 0, 0)
					}
					b.WriteString(s[pos:emitStart])
					b.WriteString(pathMarker)
					pos = nextPos
					continue
				}
			}
		}

		// Coalesce adjacent "[REDACTED_PATH]" prefix bypasses (e.g.
		// "[REDACTED_PATH]C:\Users\alice\a.ics" or "[REDACTED_PATH]/secret.ics")
		// into a single "[REDACTED_PATH]".
		writeStart := pathStart
		if writeStart-pos >= len(pathMarker) && s[writeStart-len(pathMarker):writeStart] == pathMarker {
			writeStart -= len(pathMarker)
		}

		// Check if the path is immediately wrapped by a paired delimiter ('[', '(', '{', '<').
		var opener, closer byte
		if writeStart == pathStart && pathStart > pos {
			if c := matchingPathCloser(s[pathStart-1]); c != 0 {
				opener = s[pathStart-1]
				closer = c
			}
		}

		end, hitCloser := scanUnquotedPathEnd(s, pathStart, opener, closer)
		if opener == '[' && hitCloser && end < len(s) && s[end] == ']' {
			// Fold `[C:\...]` into a single `[REDACTED_PATH]` rather than `[[REDACTED_PATH]]`.
			emitStart := pathStart - 1
			if emitStart-pos >= len(pathMarker) && s[emitStart-len(pathMarker):emitStart] == pathMarker {
				emitStart -= len(pathMarker)
			}
			nextPos := end + 1
			if nextPos < len(s) && (s[nextPos] == '/' || s[nextPos] == '\\') {
				nextPos, _ = scanUnquotedPathEnd(s, nextPos, 0, 0)
			}
			b.WriteString(s[pos:emitStart])
			b.WriteString(pathMarker)
			pos = nextPos
			continue
		}
		nextPos := end
		if nextPos < len(s) && (s[nextPos] == '/' || s[nextPos] == '\\') {
			nextPos, _ = scanUnquotedPathEnd(s, nextPos, 0, 0)
		}
		b.WriteString(s[pos:writeStart])
		b.WriteString(pathMarker)
		pos = nextPos
	}
	return b.String()
}

func isUnmatchedPathCloserAfter(s string, idx int) bool {
	n := len(s)
	if idx+1 >= n {
		return true
	}
	next := s[idx+1]
	return next == '\r' || next == '\n' || next == ' ' || next == '\t' || next == ',' || next == ';' || next == ':' || next == ')' || next == ']' || next == '}' || next == '>' || next == '"' || next == '\''
}

// scanUnquotedPathEnd scans an unquoted path strictly to a hard boundary in O(n):
//   - unindented newline / EOF
//   - matching outer wrapper closer (`]`, `)`, `}`, `>`) at nesting depth 0
//   - unmatched enclosing container closer (`)`, `]`, `}`) at depth 0 before a delimiter/EOL
//   - `,` or `;` followed by a proven structural boundary (`key=`, canonical header, URL, path)
//   - whitespace followed by a proven structural boundary (`key=`, canonical header, URL, path)
//
// Ordinary spaces, `/`, `N/A`, `1/3`, and prose words without a proven structural
// boundary are conservatively consumed as part of the path.
func scanUnquotedPathEnd(s string, start int, opener, closer byte) (int, bool) {
	n := len(s)
	depthParen, depthBracket, depthBrace, depthAngle := 0, 0, 0, 0
	for i := start; i < n; i++ {
		ch := s[i]
		if ch == '\r' || ch == '\n' {
			return i, false
		}
		if closer != 0 && ch == closer {
			switch closer {
			case ')':
				if depthParen == 0 {
					return i, true
				}
			case ']':
				if depthBracket == 0 {
					return i, true
				}
			case '}':
				if depthBrace == 0 {
					return i, true
				}
			case '>':
				if depthAngle == 0 {
					return i, true
				}
			}
		}
		switch ch {
		case '(':
			depthParen++
		case '[':
			depthBracket++
		case '{':
			depthBrace++
		case '<':
			depthAngle++
		case ')':
			if depthParen > 0 {
				depthParen--
			} else if isUnmatchedPathCloserAfter(s, i) {
				return i, false
			}
		case ']':
			if depthBracket > 0 {
				depthBracket--
			} else if isUnmatchedPathCloserAfter(s, i) {
				return i, false
			}
		case '}':
			if depthBrace > 0 {
				depthBrace--
			} else if isUnmatchedPathCloserAfter(s, i) {
				return i, false
			}
		case '>':
			if depthAngle > 0 {
				depthAngle--
			}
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
			if k < n && isPathNextBoundary(s, k) {
				return i, false
			}
		}
		if ch == ' ' || ch == '\t' {
			j := i + 1
			for j < n && (s[j] == ' ' || s[j] == '\t') {
				j++
			}
			if j >= n || s[j] == '\r' || s[j] == '\n' || isPathNextBoundary(s, j) {
				return i, false
			}
			i = j - 1
		}
	}
	return n, false
}

func hasAnySubstring(s string, subs ...string) bool {
	for _, sub := range subs {
		if strings.Contains(s, sub) {
			return true
		}
	}
	return false
}

func sanitizeAsyncPanicOnce(raw string) string {
	raw = strings.Map(func(ch rune) rune {
		if ch == '\r' || ch == '\n' || ch == '\t' {
			return ch
		}
		if unicode.IsControl(ch) {
			return ' '
		}
		return ch
	}, raw)
	lower := asciiFoldLongSLower(raw)
	if hasAnySubstring(lower, "cookie", "authorization") {
		raw = redactHeaderValues(raw)
		lower = asciiFoldLongSLower(raw)
	}
	if strings.Contains(raw, "://") {
		raw = rePanicURLCreds.ReplaceAllString(raw, "${1}[REDACTED]@")
	}
	if hasAnySubstring(lower, "bearer", "basic", "digest", "token") {
		raw = redactBareAuthSchemes(raw)
	}
	if hasAnySubstring(raw, "eyJ", "AKIA", "github_pat_", "sk-", "gh", "glpat-", "AIza", "xox") {
		raw = rePanicTokenPrefix.ReplaceAllString(raw, "[REDACTED]")
	}
	raw = redactKVSecrets(raw)
	raw = redactPaths(raw)
	return strings.Join(strings.Fields(raw), " ")
}

// sanitizeAsyncPanicValue removes sensitive tokens, credentials, local paths, and
// control characters (C0, DEL, and C1 via unicode.IsControl) from a recovered
// panic value before logging. Every redaction stage produces canonical output that
// is naturally idempotent in a single pass.
func sanitizeAsyncPanicValue(r any) string {
	raw := sanitizeAsyncPanicOnce(fmt.Sprintf("%v", r))

	const truncSuffix = "...(truncated)"
	runes := []rune(raw)
	if len(runes) > asyncPanicValueMaxRunes {
		keep := asyncPanicValueMaxRunes - len(truncSuffix)
		if keep < 0 {
			keep = 0
		}
		raw = string(runes[:keep]) + truncSuffix
		// Truncation may bisect a token or leave a bare key prefix before `...(truncated)`.
		// Re-run once to ensure the truncated form is also clean and idempotent.
		raw = sanitizeAsyncPanicOnce(raw)
		runes = []rune(raw)
		if len(runes) > asyncPanicValueMaxRunes {
			raw = string(runes[:keep]) + truncSuffix
		}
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
