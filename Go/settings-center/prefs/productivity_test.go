package prefs

import (
	"bytes"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

func TestProductivityDefaultsAndRoundTrip(t *testing.T) {
	def := DefaultProductivitySettings()
	if !def.FileShelfEnabled || def.FileShelfMaxItems != 24 {
		t.Fatalf("unexpected shelf defaults: %+v", def)
	}
	if !def.ClipboardHistoryEnabled || def.ClipboardMaxItems != 50 || def.ClipboardMaxItemBytes != 65536 || !def.ClipboardExcludeSensitive {
		t.Fatalf("unexpected clipboard defaults: %+v", def)
	}
	if !def.NotificationInboxEnabled || def.NotificationInboxMaxItems != 80 {
		t.Fatalf("unexpected inbox defaults: %+v", def)
	}

	raw, err := json.Marshal(def)
	if err != nil {
		t.Fatalf("marshal failed: %v", err)
	}
	parsed, err := ParseProductivitySettings(raw)
	if err != nil {
		t.Fatalf("round-trip parse failed: %v", err)
	}
	if parsed != def {
		t.Fatalf("round-trip mismatch: got %+v want %+v", parsed, def)
	}
}

func TestProductivityBOMUpgradeAndClamping(t *testing.T) {
	// Legacy settings.json with UTF-8 BOM, missing inbox keys, and out-of-range numbers.
	legacy := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{
		"SettingsTheme": "Dark",
		"FileShelfEnabled": false,
		"FileShelfMaxItems": 999,
		"ClipboardMaxItems": 1,
		"ClipboardMaxItemBytes": 9999999,
		"NotificationInboxMaxItems": 2
	}`)...)
	got, err := ParseProductivitySettings(legacy)
	if err != nil {
		t.Fatalf("expected BOM legacy JSON to parse cleanly, got error: %v", err)
	}
	if got.FileShelfEnabled {
		t.Fatal("expected FileShelfEnabled=false to be preserved")
	}
	if got.FileShelfMaxItems != FileShelfMaxItemsLimit {
		t.Fatalf("expected FileShelfMaxItems clamped to %d, got %d", FileShelfMaxItemsLimit, got.FileShelfMaxItems)
	}
	if got.ClipboardMaxItems != ClipboardMinItems {
		t.Fatalf("expected ClipboardMaxItems clamped to %d, got %d", ClipboardMinItems, got.ClipboardMaxItems)
	}
	if got.ClipboardMaxItemBytes != ClipboardMaxItemBytesLim {
		t.Fatalf("expected ClipboardMaxItemBytes clamped to %d, got %d", ClipboardMaxItemBytesLim, got.ClipboardMaxItemBytes)
	}
	if got.NotificationInboxMaxItems != InboxMinItems {
		t.Fatalf("expected NotificationInboxMaxItems clamped to %d, got %d", InboxMinItems, got.NotificationInboxMaxItems)
	}
	if !got.ClipboardHistoryEnabled || !got.ClipboardExcludeSensitive || !got.NotificationInboxEnabled {
		t.Fatalf("missing keys should keep defaults: %+v", got)
	}
}

func TestProductivityCorruptedSettingsPreserved(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "settings.json")
	corrupt := []byte(`{"FileShelfEnabled": true, BROKEN_TAIL`)
	if err := os.WriteFile(path, corrupt, 0o600); err != nil {
		t.Fatal(err)
	}
	got, err := LoadProductivitySettings(path)
	if err == nil {
		t.Fatal("expected error for corrupted settings.json")
	}
	if got != DefaultProductivitySettings() {
		t.Fatalf("expected defaults on corrupted load, got %+v", got)
	}
	after, readErr := os.ReadFile(path)
	if readErr != nil {
		t.Fatal(readErr)
	}
	if !bytes.Equal(after, corrupt) {
		t.Fatal("corrupted settings.json was modified on disk")
	}
}

func TestProductivityMissingFileReturnsDefaults(t *testing.T) {
	dir := t.TempDir()
	got, err := LoadProductivitySettings(filepath.Join(dir, "missing.json"))
	if err != nil {
		t.Fatalf("expected nil error for missing file, got %v", err)
	}
	if got != DefaultProductivitySettings() {
		t.Fatalf("expected defaults for missing file, got %+v", got)
	}
}

func TestBilingualLocalesParity(t *testing.T) {
	zhPath := filepath.Join("..", "..", "..", "Assets", "Locales", "zh-CN.json")
	enPath := filepath.Join("..", "..", "..", "Assets", "Locales", "en-US.json")

	readLocale := func(p string) map[string]string {
		t.Helper()
		raw, err := os.ReadFile(p)
		if err != nil {
			t.Fatalf("read %s failed: %v", p, err)
		}
		if bytes.HasPrefix(raw, []byte{0xEF, 0xBB, 0xBF}) {
			t.Fatalf("locale file %s must not contain UTF-8 BOM", p)
		}
		var m map[string]string
		if err := json.Unmarshal(raw, &m); err != nil {
			t.Fatalf("parse %s failed: %v", p, err)
		}
		if len(m) == 0 {
			t.Fatalf("locale file %s is empty", p)
		}
		return m
	}

	zh := readLocale(zhPath)
	en := readLocale(enPath)
	for k, v := range zh {
		if v == "" {
			t.Fatalf("zh-CN.json has empty value for key %q", k)
		}
		ev, ok := en[k]
		if !ok || ev == "" {
			t.Fatalf("en-US.json missing or empty key %q", k)
		}
	}
	for k := range en {
		if _, ok := zh[k]; !ok {
			t.Fatalf("zh-CN.json missing key %q present in en-US.json", k)
		}
	}
}
