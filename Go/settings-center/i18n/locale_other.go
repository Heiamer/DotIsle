//go:build !windows

package i18n

import "os"

func detectSystemLocaleOS() string {
	for _, key := range []string{"DOTISLE_LOCALE", "LC_ALL", "LC_MESSAGES", "LANG"} {
		if v := os.Getenv(key); v != "" {
			return NormalizeLocaleTag(v)
		}
	}
	return LangEnUS
}
