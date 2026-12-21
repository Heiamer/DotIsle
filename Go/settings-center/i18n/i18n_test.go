package i18n

import (
	"bytes"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"testing"
	"unicode"
)

func parseUniqueJSONObject(t *testing.T, raw []byte, name string) map[string]string {
	t.Helper()
	dec := json.NewDecoder(bytes.NewReader(raw))
	tok, err := dec.Token()
	if err != nil {
		t.Fatalf("%s: failed to read opening token: %v", name, err)
	}
	if d, ok := tok.(json.Delim); !ok || d != '{' {
		t.Fatalf("%s: root must be a JSON object", name)
	}
	out := make(map[string]string)
	for dec.More() {
		ktok, err := dec.Token()
		if err != nil {
			t.Fatalf("%s: failed to read key: %v", name, err)
		}
		key, ok := ktok.(string)
		if !ok {
			t.Fatalf("%s: non-string key %v", name, ktok)
		}
		if _, dup := out[key]; dup {
			t.Fatalf("%s: duplicate key %q", name, key)
		}
		var val string
		if err := dec.Decode(&val); err != nil {
			t.Fatalf("%s: key %q value decode failed: %v", name, key, err)
		}
		if val == "" {
			t.Fatalf("%s: key %q has empty value", name, key)
		}
		out[key] = val
	}
	if _, err := dec.Token(); err != nil {
		t.Fatalf("%s: failed to read closing brace: %v", name, err)
	}
	if _, err := dec.Token(); err != io.EOF {
		t.Fatalf("%s: trailing data after JSON object", name)
	}
	return out
}

func containsHan(s string) bool {
	for _, r := range s {
		if unicode.Is(unicode.Han, r) {
			return true
		}
	}
	return false
}

func TestLocaleFilesParityAndNoChineseLeakage(t *testing.T) {
	localesDir := filepath.Join("..", "..", "..", "Assets", "Locales")
	zhRaw, err := os.ReadFile(filepath.Join(localesDir, "zh-CN.json"))
	if err != nil {
		t.Fatalf("read zh-CN.json: %v", err)
	}
	enRaw, err := os.ReadFile(filepath.Join(localesDir, "en-US.json"))
	if err != nil {
		t.Fatalf("read en-US.json: %v", err)
	}

	zh := parseUniqueJSONObject(t, zhRaw, "zh-CN.json")
	en := parseUniqueJSONObject(t, enRaw, "en-US.json")

	if len(zh) != len(en) {
		t.Fatalf("key count mismatch: zh-CN=%d en-US=%d", len(zh), len(en))
	}
	for k := range zh {
		v, ok := en[k]
		if !ok {
			t.Errorf("key %q missing in en-US.json", k)
			continue
		}
		if containsHan(v) {
			t.Errorf("Chinese characters leaked into en-US.json key %q: %q", k, v)
		}
	}
	for k := range en {
		if _, ok := zh[k]; !ok {
			t.Errorf("key %q missing in zh-CN.json", k)
		}
	}

	// Verify embedded Go catalogs match JSON files 100%.
	zhBuiltIn := CatalogCopy(LangZH)
	enBuiltIn := CatalogCopy(LangEN)
	for k, v := range zh {
		if zhBuiltIn[k] != v {
			t.Errorf("embedded zh-CN mismatch for %q: got %q want %q", k, zhBuiltIn[k], v)
		}
	}
	for k, v := range en {
		if enBuiltIn[k] != v {
			t.Errorf("embedded en-US mismatch for %q: got %q want %q", k, enBuiltIn[k], v)
		}
	}
}

func TestSetLanguageSwitching(t *testing.T) {
	defer SetLanguage(LangZH)

	if got := SetLanguage("en-US"); got != LangEN || Language() != LangEN {
		t.Fatalf("expected en-US, got %q / %q", got, Language())
	}
	if containsHan(T("backup.export.button")) {
		t.Fatalf("Chinese leaked in en-US mode: %q", T("backup.export.button"))
	}
	if got := SetLanguage("zh-CN"); got != LangZH || Language() != LangZH {
		t.Fatalf("expected zh-CN, got %q / %q", got, Language())
	}
	if T("backup.export.button") != "导出配置" {
		t.Fatalf("unexpected zh-CN label: %q", T("backup.export.button"))
	}
}
