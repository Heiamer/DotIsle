//go:build !windows

package lyrics

import (
	"strings"
	"unicode"
)

func tbLower(s string) string {
	return strings.Map(func(r rune) rune {
		if r >= 0xf0000 && r <= 0xf07ff {
			return r
		}
		return unicode.ToLower(r)
	}, s)
}

func tbSpace(r rune) bool {
	if r >= 0xf0000 && r <= 0xf07ff {
		return false
	}
	return unicode.IsSpace(r)
}

func tbAlnum(r rune) bool {
	if r >= 0xf0000 && r <= 0xf07ff {
		return false
	}
	return unicode.IsLetter(r) || unicode.IsDigit(r)
}

// tbSimple falls back to identity on non-Windows hosts where Win32 LCMapStringEx is unavailable.
func tbSimple(s string) string {
	return s
}
