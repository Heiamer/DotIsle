// Package i18n loads shared JSON localization catalogs from Assets/Locales/
// and resolves the active locale from user settings or the Windows UI language.
package i18n

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
)

const (
	LangAuto = "auto"
	LangZhCN = "zh-CN"
	LangEnUS = "en-US"
)

var (
	mu                   sync.RWMutex
	setting              = LangAuto
	activeLocale         = LangEnUS
	systemLocaleOverride string
	zhCatalog            = map[string]string{}
	enCatalog            = map[string]string{}
	zhToKey              = map[string]string{}
	loaded               bool
	listeners            []func(locale string)
)

func init() {
	activeLocale = detectSystemLocaleInternal()
	loadCatalogsLocked("")
}

// NormalizeLocaleTag maps BCP-47 / POSIX tags to canonical DotIsle locale codes.
// zh-CN, zh-SG, and zh-Hans* map to "zh-CN"; all other locales map to "en-US".
func NormalizeLocaleTag(tag string) string {
	low := strings.ToLower(strings.TrimSpace(tag))
	low = strings.ReplaceAll(low, "_", "-")
	if idx := strings.IndexAny(low, ".@"); idx >= 0 {
		low = low[:idx]
	}
	if low == "zh" || low == "zh-cn" || low == "zh-sg" ||
		strings.HasPrefix(low, "zh-hans") || strings.HasPrefix(low, "zh-cn-") || strings.HasPrefix(low, "zh-sg-") {
		return LangZhCN
	}
	return LangEnUS
}

// NormalizeLanguageSetting validates a saved language preference ("auto", "zh-CN", "en-US").
func NormalizeLanguageSetting(lang string) string {
	low := strings.ToLower(strings.TrimSpace(lang))
	low = strings.ReplaceAll(low, "_", "-")
	switch {
	case low == "" || low == LangAuto:
		return LangAuto
	case low == "zh" || low == "zh-cn" || low == "zh-sg" || strings.HasPrefix(low, "zh-hans"):
		return LangZhCN
	case low == "en" || low == "en-us" || strings.HasPrefix(low, "en-"):
		return LangEnUS
	default:
		return LangAuto
	}
}

// DetectSystemLocale returns the canonical locale detected from the OS UI language.
func DetectSystemLocale() string {
	mu.RLock()
	override := systemLocaleOverride
	mu.RUnlock()
	if override != "" {
		return NormalizeLocaleTag(override)
	}
	return detectSystemLocaleOS()
}

func detectSystemLocaleInternal() string {
	if systemLocaleOverride != "" {
		return NormalizeLocaleTag(systemLocaleOverride)
	}
	return detectSystemLocaleOS()
}

// SetSystemLocaleOverrideForTest overrides OS locale detection in unit tests.
func SetSystemLocaleOverrideForTest(tag string) {
	mu.Lock()
	systemLocaleOverride = tag
	activeLocale = resolveActiveLocked()
	loc := activeLocale
	cbs := append([]func(string){}, listeners...)
	mu.Unlock()
	for _, cb := range cbs {
		cb(loc)
	}
}

// Init loads catalogs from <appDir>/Assets/Locales (or auto-discovers them) and applies lang.
func Init(appDir, lang string) {
	mu.Lock()
	setting = NormalizeLanguageSetting(lang)
	activeLocale = resolveActiveLocked()
	loadCatalogsLocked(appDir)
	loc := activeLocale
	cbs := append([]func(string){}, listeners...)
	mu.Unlock()
	for _, cb := range cbs {
		cb(loc)
	}
}

// SetLanguage updates the active language setting ("auto", "zh-CN", "en-US") at runtime.
func SetLanguage(lang string) {
	mu.Lock()
	norm := NormalizeLanguageSetting(lang)
	setting = norm
	prev := activeLocale
	activeLocale = resolveActiveLocked()
	if !loaded {
		loadCatalogsLocked("")
	}
	loc := activeLocale
	changed := loc != prev
	cbs := append([]func(string){}, listeners...)
	mu.Unlock()
	if changed {
		for _, cb := range cbs {
			cb(loc)
		}
	}
}

// OnChange registers a callback invoked whenever the resolved locale changes.
func OnChange(fn func(locale string)) {
	if fn == nil {
		return
	}
	mu.Lock()
	listeners = append(listeners, fn)
	mu.Unlock()
}

// Language returns the normalized preference ("auto", "zh-CN", "en-US").
func Language() string {
	mu.RLock()
	defer mu.RUnlock()
	return setting
}

// Locale returns the resolved active locale ("zh-CN" or "en-US").
func Locale() string {
	mu.RLock()
	defer mu.RUnlock()
	return activeLocale
}

// IsEnglish reports whether the active locale is English ("en-US").
func IsEnglish() bool {
	return Locale() != LangZhCN
}

// FontFamily returns the preferred Windows UI font family for the active locale.
func FontFamily() string {
	if IsEnglish() {
		return "Segoe UI"
	}
	return "Microsoft YaHei UI"
}

// DefaultUpdateSource returns "gitcode" for zh-CN Windows systems and "github" otherwise.
func DefaultUpdateSource() string {
	if DetectSystemLocale() == LangZhCN {
		return "gitcode"
	}
	return "github"
}

// T looks up a catalog key in the active locale, falling back to en-US, zh-CN, or the key itself.
func T(key string) string {
	mu.RLock()
	defer mu.RUnlock()
	if activeLocale == LangZhCN {
		if v, ok := zhCatalog[key]; ok && v != "" {
			return v
		}
	} else {
		if v, ok := enCatalog[key]; ok && v != "" {
			return v
		}
	}
	if v, ok := enCatalog[key]; ok && v != "" {
		return v
	}
	if v, ok := zhCatalog[key]; ok && v != "" {
		return v
	}
	return key
}

// Tf looks up a catalog key and formats it with fmt.Sprintf.
func Tf(key string, args ...any) string {
	return fmt.Sprintf(T(key), args...)
}

// Tr translates a Simplified Chinese UI string using the shared catalog.
// In zh-CN mode (or if the string has no registered English entry), it returns zhText unchanged.
func Tr(zhText string) string {
	if zhText == "" {
		return ""
	}
	mu.RLock()
	defer mu.RUnlock()
	if activeLocale == LangZhCN {
		return zhText
	}
	if key, ok := zhToKey[zhText]; ok {
		if en, ok := enCatalog[key]; ok && en != "" {
			return en
		}
	}
	return zhText
}

// Trf translates a Simplified Chinese format string using the shared catalog and formats it.
func Trf(zhFormat string, args ...any) string {
	return fmt.Sprintf(Tr(zhFormat), args...)
}

// MatchesCatalogPrefix reports whether text matches a catalog entry whose key
// starts with prefix in the active locale (exact match or formatted template).
func MatchesCatalogPrefix(prefix, text string) bool {
	if text == "" {
		return false
	}
	mu.RLock()
	defer mu.RUnlock()
	cat := enCatalog
	if activeLocale == LangZhCN {
		cat = zhCatalog
	}
	for k, v := range cat {
		if !strings.HasPrefix(k, prefix) || v == "" {
			continue
		}
		if text == v {
			return true
		}
		if idx := strings.IndexByte(v, '%'); idx > 0 {
			head := v[:idx]
			if strings.HasPrefix(text, head) {
				return true
			}
		}
	}
	return false
}

// LocalesDir locates Assets/Locales relative to appDir, executable path, or working directory.
func LocalesDir(appDir string) string {
	check := func(base string) string {
		if base == "" {
			return ""
		}
		dir := filepath.Join(base, "Assets", "Locales")
		if _, err := os.Stat(filepath.Join(dir, "en-US.json")); err == nil {
			return dir
		}
		if _, err := os.Stat(filepath.Join(dir, "zh-CN.json")); err == nil {
			return dir
		}
		return ""
	}
	if found := check(appDir); found != "" {
		return found
	}
	if exe, err := os.Executable(); err == nil {
		dir := filepath.Dir(exe)
		for range 5 {
			if found := check(dir); found != "" {
				return found
			}
			parent := filepath.Dir(dir)
			if parent == dir {
				break
			}
			dir = parent
		}
	}
	if cwd, err := os.Getwd(); err == nil {
		dir := cwd
		for range 5 {
			if found := check(dir); found != "" {
				return found
			}
			parent := filepath.Dir(dir)
			if parent == dir {
				break
			}
			dir = parent
		}
	}
	return ""
}

func resolveActiveLocked() string {
	switch setting {
	case LangZhCN:
		return LangZhCN
	case LangEnUS:
		return LangEnUS
	default:
		return detectSystemLocaleInternal()
	}
}

func loadCatalogsLocked(appDir string) {
	dir := LocalesDir(appDir)
	if dir == "" {
		return
	}
	zh := readCatalogFile(filepath.Join(dir, "zh-CN.json"))
	en := readCatalogFile(filepath.Join(dir, "en-US.json"))
	if len(zh) > 0 || len(en) > 0 {
		zhCatalog = zh
		enCatalog = en
		zhToKey = make(map[string]string, len(zh))
		keys := make([]string, 0, len(zh))
		for k := range zh {
			keys = append(keys, k)
		}
		slices.Sort(keys)
		// Populate non-cc.* keys first so Go settings-center reverse lookups (Tr)
		// remain deterministic and are not shadowed by C++ control-center short labels.
		for _, k := range keys {
			if strings.HasPrefix(k, "cc.") {
				continue
			}
			if v := zh[k]; v != "" {
				if _, exists := zhToKey[v]; !exists {
					zhToKey[v] = k
				}
			}
		}
		for _, k := range keys {
			if !strings.HasPrefix(k, "cc.") {
				continue
			}
			if v := zh[k]; v != "" {
				if _, exists := zhToKey[v]; !exists {
					zhToKey[v] = k
				}
			}
		}
		loaded = true
	}
}

func readCatalogFile(path string) map[string]string {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil
	}
	// Strip optional UTF-8 BOM.
	if len(raw) >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF {
		raw = raw[3:]
	}
	out := map[string]string{}
	if err := json.Unmarshal(raw, &out); err != nil {
		return nil
	}
	return out
}
