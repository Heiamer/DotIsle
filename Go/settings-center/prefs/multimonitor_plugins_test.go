package prefs

import (
	"os"
	"path/filepath"
	"slices"
	"testing"
)

func TestMultiMonitorAndPluginCardsDefaultsAndSanitization(t *testing.T) {
	mm := DefaultMultiMonitorSettings()
	if mm.Enabled || mm.RoutingMode != RoutingMirror || !mm.PerMonitorFullscreenHide || len(mm.EnabledDisplays) != 0 {
		t.Fatalf("unexpected MultiMonitor defaults: %+v", mm)
	}

	pc := DefaultPluginCardsSettings()
	if !pc.Enabled || pc.Directory != "" || pc.MaxCards != 8 || pc.RefreshIntervalMs != 2000 {
		t.Fatalf("unexpected PluginCards defaults: %+v", pc)
	}

	sanitizedMM := SanitizeMultiMonitor(MultiMonitorSettings{
		Enabled:                  true,
		RoutingMode:              "InvalidMode",
		PerMonitorFullscreenHide: true,
		EnabledDisplays:          []string{"  MON-2\n", "mon-2", "", "MON-3"},
	})
	if sanitizedMM.RoutingMode != RoutingMirror {
		t.Fatalf("invalid routingMode not normalized: %q", sanitizedMM.RoutingMode)
	}
	if !slices.Equal(sanitizedMM.EnabledDisplays, []string{"MON-2", "MON-3"}) {
		t.Fatalf("unexpected sanitized displays: %v", sanitizedMM.EnabledDisplays)
	}

	sanitizedPC := SanitizePluginCards(PluginCardsSettings{
		Enabled:           true,
		Directory:         `C:\Plugins\..\Windows`,
		MaxCards:          999,
		RefreshIntervalMs: 10,
	})
	if sanitizedPC.Directory != "" {
		t.Fatalf("path traversal directory must be cleared, got %q", sanitizedPC.Directory)
	}
	if sanitizedPC.MaxCards != MaxPluginCardsLimit || sanitizedPC.RefreshIntervalMs != 500 {
		t.Fatalf("bounds not clamped: %+v", sanitizedPC)
	}
}

func TestLoadIslandExtensionSettingsCorruptedPreserved(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "settings.json")

	// 1. Clean missing file returns defaults without error.
	cfg, err := LoadIslandExtensionSettings(path)
	if err != nil {
		t.Fatalf("missing settings.json should not fail: %v", err)
	}
	if cfg.MultiMonitor.Enabled || cfg.PluginCards.MaxCards != 8 {
		t.Fatalf("unexpected clean defaults: %+v", cfg)
	}

	// 2. Corrupted JSON returns ErrPrefs and leaves file untouched byte-for-byte.
	corrupted := []byte(`{"MultiMonitor":{"enabled":true}, CORRUPTED`)
	if err := os.WriteFile(path, corrupted, 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := LoadIslandExtensionSettings(path); err == nil {
		t.Fatal("expected error for corrupted settings.json")
	}
	after, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if string(after) != string(corrupted) {
		t.Fatalf("corrupted settings.json was modified: %q != %q", after, corrupted)
	}

	// 3. Invalid UTF-8 bytes rejected and preserved.
	badUTF8 := []byte{0xff, 0xfe, 0x00, '{', '}'}
	if err := os.WriteFile(path, badUTF8, 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := LoadIslandExtensionSettings(path); err == nil {
		t.Fatal("expected error for invalid UTF-8 settings.json")
	}
}

func TestBilingualLocaleParity(t *testing.T) {
	localesDir := filepath.Join("..", "..", "..", "Assets", "Locales")
	zh, err := LoadLocaleCatalog(filepath.Join(localesDir, "zh-CN.json"))
	if err != nil {
		t.Fatalf("failed loading zh-CN.json: %v", err)
	}
	en, err := LoadLocaleCatalog(filepath.Join(localesDir, "en-US.json"))
	if err != nil {
		t.Fatalf("failed loading en-US.json: %v", err)
	}
	if len(zh) == 0 {
		t.Fatal("zh-CN.json must not be empty")
	}
	for k, v := range zh {
		if v == "" {
			t.Errorf("zh-CN.json key %q is empty", k)
		}
		enVal, ok := en[k]
		if !ok {
			t.Errorf("en-US.json missing key %q", k)
		} else if enVal == "" {
			t.Errorf("en-US.json key %q is empty", k)
		}
	}
	for k := range en {
		if _, ok := zh[k]; !ok {
			t.Errorf("zh-CN.json missing key %q present in en-US.json", k)
		}
	}
}
