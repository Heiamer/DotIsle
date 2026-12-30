package ui

import (
	"image/png"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestLiquidGlassMaterialAliasesNormalizeToLiquidGlass(t *testing.T) {
	aliases := []string{"LiquidGlass", "liquidGlass", "liquid_glass", "Liquid Glass", "Luminous", "luminous_glass"}
	for _, key := range islandMaterialKeys60 {
		for _, alias := range aliases {
			settings := map[string]any{
				key:                  alias,
				"UnrelatedSetting60": "SmokedCrystal",
			}
			migrated := migrateIslandMaterialSettings60(settings)
			if got := migrated[key]; got != "LiquidGlass" {
				t.Errorf("%s=%q migrated to %v, want LiquidGlass", key, alias, got)
			}
			if got := settings[key]; got != alias {
				t.Errorf("migration mutated live %s: got %v, want %q", key, got, alias)
			}
			if got := migrated["UnrelatedSetting60"]; got != "SmokedCrystal" {
				t.Errorf("migration touched unrelated setting: got %v", got)
			}
		}
	}
}

func TestLegacyMaterialAliasesNormalizeReadOnlyToCanonical(t *testing.T) {
	cases := map[string]string{
		"Obsidian":       "SolidDark",
		"SmokedCrystal":  "SolidDark",
		"AcrylicClassic": "SolidDark",
		"Acrylic":        "SolidDark",
		"SolidDark":      "SolidDark",
		"SolidLight":     "SolidDark",
		"ColorCard":      "ColorCard",
		"MonetFrost":     "MonetFrost",
		"Mica":           "MonetFrost",
		"mica_alt":       "MonetFrost",
		"MonetGlass":     "MonetGlass",
		"monet_blur":     "MonetGlass",
		"LightField":     "LiquidGlass",
		"Luminous":       "LiquidGlass",
		"LuminousGlass":  "LiquidGlass",
		"Glass":          "LiquidGlass",
		"glass":          "LiquidGlass",
		"LiquidGlass":    "LiquidGlass",
		"":               "LiquidGlass",
	}
	for alias, want := range cases {
		for _, key := range islandMaterialKeys60 {
			settings := map[string]any{
				key:                  alias,
				"UnrelatedSetting60": alias,
			}
			migrated := migrateIslandMaterialSettings60(settings)
			if got := migrated[key]; got != want {
				t.Errorf("%s=%q normalized to %v, want %q", key, alias, got, want)
			}
			if got := settings[key]; got != alias {
				t.Errorf("migration mutated live %s: got %v, want %q", key, got, alias)
			}
			if got := migrated["UnrelatedSetting60"]; got != alias {
				t.Errorf("migration touched unrelated setting: got %v", got)
			}
		}
	}
}

func TestMaterialDefaultsAndExplicitSavedValuesAreDistinct(t *testing.T) {
	if len(islandMaterialDefaults60) != len(islandMaterialKeys60) {
		t.Fatalf("material defaults cover %d keys, want %d", len(islandMaterialDefaults60), len(islandMaterialKeys60))
	}
	fresh := map[string]any{}
	for _, key := range islandMaterialKeys60 {
		if def := islandMaterialDefaults60[key]; def != "LiquidGlass" {
			t.Errorf("fresh default %s = %q, want LiquidGlass", key, def)
		}
		if got := materialSelectedValue60(fresh, key, islandMaterialDefaults60[key]); got != "LiquidGlass" {
			t.Errorf("fresh %s selected %q, want LiquidGlass", key, got)
		}
		if got := materialSelectedValue60(map[string]any{key: ""}, key, islandMaterialDefaults60[key]); got != "LiquidGlass" {
			t.Errorf("empty %s selected %q, want LiquidGlass", key, got)
		}
	}
	if migrated := migrateIslandMaterialSettings60(fresh); len(migrated) != 0 {
		t.Errorf("migration invented material defaults for missing keys: %v", migrated)
	}

	explicit := map[string]any{
		"ClassicCapsuleMaterial": "MonetFrost",
		"IslandMaterial":         "LiquidGlass",
		"MiniMaterial":           "ColorCard",
		"MiniExpandedMaterial":   "SolidDark",
		"PopupMaterial":          "SolidDark",
	}
	migrated := migrateIslandMaterialSettings60(explicit)
	for _, key := range islandMaterialKeys60 {
		if got := materialSelectedValue60(migrated, key, islandMaterialDefaults60[key]); got != explicit[key] {
			t.Errorf("migrated explicit %s selected %q, want saved %q", key, got, explicit[key])
		}
	}
}

func TestMaterialOptionsOfferFiveUnifiedChoices(t *testing.T) {
	if len(materialOptions) != 5 {
		t.Fatalf("materialOptions has %d choices, want 5", len(materialOptions))
	}
	wantNames := []string{"凝光视效", "云母材质", "莫奈毛玻璃", "流彩渐变", "曜黑哑光"}
	wantValues := []string{"LiquidGlass", "MonetFrost", "MonetGlass", "ColorCard", "SolidDark"}
	for i, option := range materialOptions {
		if option[0] != wantNames[i] {
			t.Errorf("materialOptions[%d] name = %q, want %q", i, option[0], wantNames[i])
		}
		if option[1] != wantValues[i] {
			t.Errorf("materialOptions[%d] key = %q, want %q", i, option[1], wantValues[i])
		}
		if normalizeIslandMaterialValue60(option[1]) != option[1] {
			t.Errorf("valid material option %q was normalized away", option[1])
		}
	}
}

// TestMaterialScopeCapture renders the settings material tab through the real
// MyGo App.View. It is explicitly env-gated so it never runs in normal CI.
func TestMaterialScopeCapture(t *testing.T) {
	output := os.Getenv("DOTISLE_MATERIAL_CAPTURE")
	if output == "" {
		t.Skip("material capture requested explicitly")
	}
	RegisterFonts()
	if err := os.MkdirAll(output, 0755); err != nil {
		t.Fatal(err)
	}
	a := newTestApp(t)
	a.Shell60 = true
	a.State["pendingPage"] = ""
	a.State["settings"] = map[string]any{
		"SettingsTheme":          "Light",
		"ClassicCapsuleMaterial": "LightField",
		"IslandMaterial":         "LiquidGlass",
		"MiniMaterial":           "LightField",
		"MiniExpandedMaterial":   "LiquidGlass",
		"PopupMaterial":          "LiquidGlass",
	}
	a.openSettings(TabIslandFirst + 1)
	tt := ui.NewTester(a.View, WindowW, WindowH)
	tt.Frame()
	tt.Frame()
	tt.Scroll(ui.Point{X: float32(WindowW) / 2, Y: 420}, 0, float32(a.settingsPanel.bodyHeight)*0.40)
	tt.Frame()
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	f, err := os.Create(filepath.Join(output, "Settings-material-light.png"))
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	if err := png.Encode(f, tt.Image()); err != nil {
		t.Fatal(err)
	}
}
