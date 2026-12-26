package diagnostics

import (
	"bufio"
	"os"
	"regexp"
	"strings"
	"unicode/utf8"
)

var (
	rePEMKey      = regexp.MustCompile(`(?s)-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----.*?-----END [A-Z0-9 ]*PRIVATE KEY-----`)
	reURLAuth     = regexp.MustCompile(`(?i)\b(https?|caldavs?|webcals?|imaps?|smtps?|ftps?)://([^/\s:@]+):([^/\s@]+)@`)
	reJWT         = regexp.MustCompile(`\beyJ[A-Za-z0-9_\-]{8,}\.eyJ[A-Za-z0-9_\-]{8,}\.[A-Za-z0-9_\-]{8,}\b`)
	reBearer      = regexp.MustCompile(`(?i)\bbearer\s+[A-Za-z0-9\-._~+/]+=*`)
	reKeyPrefix   = regexp.MustCompile(`\b(?:sk-|ghp_|gho_|ghu_|ghs_|ghr_|AIza|xoxb-|xoxp-)[A-Za-z0-9_\-]{6,}`)
	reQuerySecret = regexp.MustCompile(`(?i)([?&])(token|access_token|refresh_token|api_key|apikey|key|secret|password|passwd|auth|signature|sig)=([^&\s#"']+)`)
	reKVSecret    = regexp.MustCompile(`(?i)(^|[^A-Za-z0-9_])("?)(password|passwd|passphrase|token|secret|cookie|apikey|api_key|authorization|access_key|client_secret)("?)\s*([=:])\s*(?:"[^"]*"|'[^']*'|[^\s&,;}]+)`)
	reEmail       = regexp.MustCompile(`[A-Za-z0-9._%+\-]+@[A-Za-z0-9.\-]+\.[A-Za-z]{2,}`)
	reWinUser     = regexp.MustCompile(`(?i)([/\\](?:users|home)[/\\])([^/\\"' \t\r\n]+)`)
	sensitiveKey  = []string{
		"token", "secret", "password", "passwd", "passphrase", "cookie", "apikey", "api_key",
		"authorization", "bearer", "credential", "private_key", "privatekey",
		"access_key", "accesskey", "session_key", "sessionkey", "refresh_token",
		"session_token", "sessiontoken", "client_secret", "clientsecret",
		"jwt", "basic_auth", "basicauth", "caldav_pass", "caldavpass",
		"webhook", "email", "imap", "smtp", "auth", "phone", "sessionid",
	}
)

// IsSensitiveKey reports whether a configuration or JSON field name may hold
// secrets, tokens, credentials, or user PII.
func IsSensitiveKey(key string) bool {
	lower := strings.ToLower(strings.TrimSpace(key))
	for _, tok := range sensitiveKey {
		if strings.Contains(lower, tok) {
			return true
		}
	}
	return false
}

func truncateUTF8(s string, maxBytes int) string {
	if maxBytes <= 0 || len(s) <= maxBytes {
		return s
	}
	cut := maxBytes
	for cut > 0 && !utf8.RuneStart(s[cut]) {
		cut--
	}
	return s[:cut]
}

// RedactText strips tokens, API keys, passwords, emails, and Windows user profile
// names from arbitrary text and truncates safely on a UTF-8 boundary.
func RedactText(input string, maxBytes int) string {
	if input == "" {
		return ""
	}
	s := rePEMKey.ReplaceAllString(input, "[REDACTED_PRIVATE_KEY]")
	s = reURLAuth.ReplaceAllString(s, "${1}://[REDACTED]:[REDACTED]@")
	s = reJWT.ReplaceAllString(s, "[REDACTED_JWT]")
	s = reBearer.ReplaceAllString(s, "Bearer [REDACTED]")
	s = reKeyPrefix.ReplaceAllString(s, "[REDACTED_KEY]")
	s = reQuerySecret.ReplaceAllString(s, "${1}${2}=[REDACTED]")
	s = reKVSecret.ReplaceAllString(s, "${1}${2}${3}${4}${5}[REDACTED]")
	s = reEmail.ReplaceAllString(s, "[REDACTED_EMAIL]")
	s = reWinUser.ReplaceAllStringFunc(s, func(m string) string {
		parts := reWinUser.FindStringSubmatch(m)
		if len(parts) < 3 {
			return m
		}
		user := parts[2]
		if user == "[REDACTED]" || strings.EqualFold(user, "Public") || strings.EqualFold(user, "Default") {
			return m
		}
		return parts[1] + "[REDACTED]"
	})
	if maxBytes > 0 {
		s = truncateUTF8(s, maxBytes)
	}
	return s
}

// RedactValue recursively redacts sensitive keys and string values in JSON-like trees.
func RedactValue(v any) any {
	switch val := v.(type) {
	case map[string]any:
		return RedactMap(val)
	case []any:
		out := make([]any, len(val))
		for i, item := range val {
			out[i] = RedactValue(item)
		}
		return out
	case []string:
		out := make([]string, len(val))
		for i, item := range val {
			out[i] = RedactText(item, 512)
		}
		return out
	case string:
		return RedactText(val, 512)
	default:
		return v
	}
}

// RedactMap deep-clones m while masking every sensitive key and scrubbing all string values.
func RedactMap(m map[string]any) map[string]any {
	if m == nil {
		return nil
	}
	out := make(map[string]any, len(m))
	for k, v := range m {
		if IsSensitiveKey(k) {
			out[k] = "[REDACTED]"
			continue
		}
		out[k] = RedactValue(v)
	}
	return out
}

// CollectLogTailSummary reads up to maxLines trailing lines from each readable log
// file, scrubbing every line for secrets and PII.
func CollectLogTailSummary(paths []string, maxLinesPerFile int) []string {
	if maxLinesPerFile <= 0 {
		maxLinesPerFile = 50
	}
	var summary []string
	for _, p := range paths {
		if strings.TrimSpace(p) == "" {
			continue
		}
		f, err := os.Open(p)
		if err != nil {
			continue
		}
		var ring []string
		sc := bufio.NewScanner(f)
		sc.Buffer(make([]byte, 0, 16*1024), 256*1024)
		for sc.Scan() {
			line := RedactText(strings.TrimSpace(sc.Text()), 512)
			if line == "" {
				continue
			}
			if len(ring) >= maxLinesPerFile {
				copy(ring, ring[1:])
				ring[len(ring)-1] = line
			} else {
				ring = append(ring, line)
			}
		}
		_ = f.Close()
		summary = append(summary, ring...)
	}
	return summary
}
