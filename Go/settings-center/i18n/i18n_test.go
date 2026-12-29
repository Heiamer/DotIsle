package i18n

import (
	"go/ast"
	"go/parser"
	"go/token"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"sync"
	"testing"
	"unicode"
)

var (
	placeholderRe = regexp.MustCompile(`\{([a-zA-Z0-9_]+)\}`)
	printfVerbRe  = regexp.MustCompile(`%(?:\[\d+\])?[-+# 0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?[vTtbcdoqxXUeEfFgGsp]`)
)

func containsHan(s string) bool {
	for _, r := range s {
		if unicode.Is(unicode.Han, r) {
			return true
		}
	}
	return false
}

func TestNormalizeAndResolveLocale(t *testing.T) {
	cases := []struct {
		in   string
		want Locale
	}{
		{"", LocaleZhCN},
		{"zh", LocaleZhCN},
		{"zh-CN", LocaleZhCN},
		{"zh_cn", LocaleZhCN},
		{"xx-YY", LocaleZhCN},
		{"en", LocaleEnUS},
		{"en-US", LocaleEnUS},
		{"EN_us", LocaleEnUS},
		{"en-GB", LocaleEnUS},
	}
	for _, tc := range cases {
		if got := NormalizeLocale(tc.in); got != tc.want {
			t.Errorf("NormalizeLocale(%q) = %q, want %q", tc.in, got, tc.want)
		}
	}
	if got := ResolveLocale("en-US", "zh-CN"); got != LocaleEnUS {
		t.Errorf("ResolveLocale explicit en-US failed: %q", got)
	}
	if got := ResolveLocale("", "en-GB"); got != LocaleEnUS {
		t.Errorf("ResolveLocale system fallback failed: %q", got)
	}
	if got := ResolveLocale("", ""); got != LocaleZhCN {
		t.Errorf("ResolveLocale default failed: %q", got)
	}
}

func TestCatalogSymmetryAndQuality(t *testing.T) {
	n := KeyCount()
	if n < 3000 {
		t.Fatalf("expected full bilingual catalog (>=3000 keys), got %d", n)
	}
	for i := 0; i < n; i++ {
		k := Key(i)
		name := KeyName(k)
		zh := Text(LocaleZhCN, k)
		en := Text(LocaleEnUS, k)
		if strings.TrimSpace(zh) == "" {
			t.Errorf("key %s has empty zh-CN value", name)
		}
		if strings.TrimSpace(en) == "" {
			t.Errorf("key %s has empty en-US value", name)
		}
		if name != "common.lang.zh_cn" && containsHan(en) {
			t.Errorf("key %s leaks CJK characters in en-US: %q", name, en)
		}
		zp := placeholderRe.FindAllString(zh, -1)
		ep := placeholderRe.FindAllString(en, -1)
		slices.Sort(zp)
		slices.Sort(ep)
		if strings.Join(zp, ",") != strings.Join(ep, ",") {
			t.Errorf("key %s placeholder mismatch: zh=%v en=%v", name, zp, ep)
		}
		zv := printfVerbRe.FindAllString(zh, -1)
		ev := printfVerbRe.FindAllString(en, -1)
		if strings.Join(zv, ",") != strings.Join(ev, ",") {
			t.Errorf("key %s printf verb mismatch: zh=%v en=%v", name, zv, ev)
		}
	}
}

func TestFormatAndConcurrentActiveLocale(t *testing.T) {
	defer SetActiveLocale(LocaleZhCN)

	zh := Format(LocaleZhCN, KeyIslandTodoSummaryFmt, AInt("remaining", 4), AInt("done", 2))
	if zh != "剩 4 项，已完成 2" {
		t.Fatalf("unexpected zh Format: %q", zh)
	}
	en := Format(LocaleEnUS, KeyIslandTodoSummaryFmt, AInt("remaining", 4), AInt("done", 2))
	if en != "4 left · 2 done" {
		t.Fatalf("unexpected en Format: %q", en)
	}

	var wg sync.WaitGroup
	for g := 0; g < 8; g++ {
		wg.Add(1)
		go func(id int) {
			defer wg.Done()
			for i := 0; i < 200; i++ {
				if (id+i)%2 == 0 {
					SetActiveLocale(LocaleEnUS)
				} else {
					SetActiveLocale(LocaleZhCN)
				}
				_ = T(KeyCommonLangLabel)
				_ = ActiveLocale()
			}
		}(g)
	}
	wg.Wait()
	SetActiveLocale(LocaleZhCN)
	if T(KeyCommonLangLabel) != "界面语言" {
		t.Fatalf("expected zh-CN label after reset, got %q", T(KeyCommonLangLabel))
	}
	SetActiveLocale(LocaleEnUS)
	if T(KeyCommonLangLabel) != "Interface Language" {
		t.Fatalf("expected en-US label after switch, got %q", T(KeyCommonLangLabel))
	}
}

// TestNoHardcodedCJKInUIProductionFiles AST 级防回归门禁：确保 Go/settings-center/ui 生产代码零硬编码中文。
func TestNoHardcodedCJKInUIProductionFiles(t *testing.T) {
	uiDir := filepath.Join("..", "ui")
	fset := token.NewFileSet()
	var violations []string

	err := filepath.Walk(uiDir, func(path string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() || !strings.HasSuffix(path, ".go") || strings.HasSuffix(path, "_test.go") {
			return nil
		}
		f, err := parser.ParseFile(fset, path, nil, 0)
		if err != nil {
			return err
		}
		ast.Inspect(f, func(n ast.Node) bool {
			if _, ok := n.(*ast.ImportSpec); ok {
				return false
			}
			if fld, ok := n.(*ast.Field); ok && fld.Tag != nil {
				return false
			}
			lit, ok := n.(*ast.BasicLit)
			if !ok || lit.Kind != token.STRING {
				return true
			}
			val, err := strconv.Unquote(lit.Value)
			if err != nil || !containsHan(val) {
				return true
			}
			pos := fset.Position(lit.Pos())
			violations = append(violations, pos.String()+": "+lit.Value)
			return true
		})
		return nil
	})
	if err != nil {
		t.Fatalf("failed scanning ui directory: %v", err)
	}
	if len(violations) > 0 {
		limit := len(violations)
		if limit > 20 {
			limit = 20
		}
		t.Fatalf("found %d hardcoded CJK string literals in ui/ production files (showing first %d):\n%s",
			len(violations), limit, strings.Join(violations[:limit], "\n"))
	}
}
