package prefs

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"unicode"
)

func TestCalendarLocaleParityFromPrefs(t *testing.T) {
	zhPath := filepath.Join("..", "..", "..", "Assets", "Locales", "zh-CN.json")
	enPath := filepath.Join("..", "..", "..", "Assets", "Locales", "en-US.json")

	load := func(p string) map[string]string {
		raw, err := os.ReadFile(p)
		if err != nil {
			t.Fatalf("read %s: %v", p, err)
		}
		var m map[string]string
		if err := json.Unmarshal(raw, &m); err != nil {
			t.Fatalf("unmarshal %s: %v", p, err)
		}
		return m
	}

	zh := load(zhPath)
	en := load(enPath)
	if len(zh) < 20 || len(zh) != len(en) {
		t.Fatalf("unexpected locale size: zh=%d en=%d", len(zh), len(en))
	}
	for k, zv := range zh {
		ev, ok := en[k]
		if !ok || zv == "" || ev == "" {
			t.Fatalf("locale parity failure for key %q", k)
		}
		for _, r := range ev {
			if unicode.Is(unicode.Han, r) {
				t.Fatalf("en-US.json key %q contains CJK character: %q", k, ev)
			}
		}
	}
}
