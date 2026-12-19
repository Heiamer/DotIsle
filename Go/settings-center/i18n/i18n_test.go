package i18n

import (
	"encoding/json"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"testing"
)

func repoRootForTest(t *testing.T) string {
	t.Helper()
	wd, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	dir := wd
	for i := 0; i < 6; i++ {
		if _, err := os.Stat(filepath.Join(dir, "Assets", "Locales", "zh-CN.json")); err == nil {
			return dir
		}
		parent := filepath.Dir(dir)
		if parent == dir {
			break
		}
		dir = parent
	}
	t.Fatalf("could not locate Assets/Locales from %s", wd)
	return ""
}

func TestNormalizeLocaleTag(t *testing.T) {
	cases := map[string]string{
		"zh-CN":      LangZhCN,
		"zh_CN":      LangZhCN,
		"zh-Hans":    LangZhCN,
		"zh-Hans-CN": LangZhCN,
		"zh-SG":      LangZhCN,
		"zh-TW":      LangEnUS,
		"zh-HK":      LangEnUS,
		"en-US":      LangEnUS,
		"en-GB":      LangEnUS,
		"ja-JP":      LangEnUS,
		"de-DE":      LangEnUS,
		"":           LangEnUS,
	}
	for in, want := range cases {
		if got := NormalizeLocaleTag(in); got != want {
			t.Errorf("NormalizeLocaleTag(%q) = %q, want %q", in, got, want)
		}
	}
}

func TestNormalizeLanguageSetting(t *testing.T) {
	cases := map[string]string{
		"":        LangAuto,
		"auto":    LangAuto,
		"AUTO":    LangAuto,
		"zh-CN":   LangZhCN,
		"zh-Hans": LangZhCN,
		"en-US":   LangEnUS,
		"en":      LangEnUS,
		"fr-FR":   LangAuto,
	}
	for in, want := range cases {
		if got := NormalizeLanguageSetting(in); got != want {
			t.Errorf("NormalizeLanguageSetting(%q) = %q, want %q", in, got, want)
		}
	}
}

func TestCatalogLoadSwitchAndFallback(t *testing.T) {
	root := repoRootForTest(t)
	SetSystemLocaleOverrideForTest("en-US")
	Init(root, LangEnUS)
	t.Cleanup(func() {
		SetSystemLocaleOverrideForTest("")
		Init(root, LangZhCN)
	})

	if got := Locale(); got != LangEnUS {
		t.Fatalf("Locale() = %q, want %q", got, LangEnUS)
	}
	if got := DefaultUpdateSource(); got != "github" {
		t.Fatalf("DefaultUpdateSource() in en-US = %q, want github", got)
	}
	if got := T("center.nav.overview"); got != "Overview" {
		t.Fatalf("T(center.nav.overview) = %q, want Overview", got)
	}
	if got := Tr("检查更新"); got != "Check for Updates" {
		t.Fatalf("Tr(检查更新) = %q, want Check for Updates", got)
	}
	if got := T("nonexistent.key.xyz"); got != "nonexistent.key.xyz" {
		t.Fatalf("missing key fallback = %q, want key itself", got)
	}

	calledLocale := ""
	OnChange(func(loc string) { calledLocale = loc })
	SetSystemLocaleOverrideForTest("zh-CN")
	SetLanguage(LangZhCN)
	if calledLocale != LangZhCN {
		t.Fatalf("OnChange listener received %q, want %q", calledLocale, LangZhCN)
	}
	if got := Locale(); got != LangZhCN {
		t.Fatalf("Locale() = %q, want %q", got, LangZhCN)
	}
	if got := DefaultUpdateSource(); got != "gitcode" {
		t.Fatalf("DefaultUpdateSource() in zh-CN = %q, want gitcode", got)
	}
	if got := T("center.nav.overview"); got != "概览" {
		t.Fatalf("T(center.nav.overview) in zh-CN = %q, want 概览", got)
	}
}

func TestLocaleCatalogKeyAndPlaceholderParity(t *testing.T) {
	root := repoRootForTest(t)
	load := func(name string) map[string]string {
		raw, err := os.ReadFile(filepath.Join(root, "Assets", "Locales", name))
		if err != nil {
			t.Fatalf("read %s: %v", name, err)
		}
		var m map[string]string
		if err := json.Unmarshal(raw, &m); err != nil {
			t.Fatalf("parse %s: %v", name, err)
		}
		return m
	}

	zh := load("zh-CN.json")
	en := load("en-US.json")
	if len(zh) == 0 {
		t.Fatal("zh-CN.json is empty")
	}

	var missingInEn, extraInEn []string
	for k, v := range zh {
		if strings.TrimSpace(v) == "" {
			t.Errorf("zh-CN.json key %q is empty", k)
		}
		if _, ok := en[k]; !ok {
			missingInEn = append(missingInEn, k)
		}
	}
	for k, v := range en {
		if strings.TrimSpace(v) == "" {
			t.Errorf("en-US.json key %q is empty", k)
		}
		if _, ok := zh[k]; !ok {
			extraInEn = append(extraInEn, k)
		}
	}
	sort.Strings(missingInEn)
	sort.Strings(extraInEn)
	if len(missingInEn) > 0 {
		t.Fatalf("en-US.json missing %d key(s): %v", len(missingInEn), missingInEn)
	}
	if len(extraInEn) > 0 {
		t.Fatalf("en-US.json has %d extra key(s): %v", len(extraInEn), extraInEn)
	}

	re := regexp.MustCompile(`%(?:\d+\$)?[-+#0 ]*(?:\d+|\*)?(?:\.(?:\d+|\*))?[hlL]?[bcdeEfFgGosuxXv]|\{[a-zA-Z0-9_]+\}`)
	extract := func(s string) string {
		cleaned := strings.ReplaceAll(s, "%%", "")
		tokens := re.FindAllString(cleaned, -1)
		sort.Strings(tokens)
		return strings.Join(tokens, ",")
	}

	for k, zv := range zh {
		ev := en[k]
		if extract(zv) != extract(ev) {
			t.Errorf("placeholder mismatch for %q: zh=%q (%s) vs en=%q (%s)", k, zv, extract(zv), ev, extract(ev))
		}
	}
}
