package ui

import (
	"image/png"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestRetiredLiquidGlassMaterialValuesMigrateToAcrylic(t *testing.T) {
	aliases := []string{"LiquidGlass", "liquidGlass", "liquid_glass", "Liquid Glass"}
	for _, key := range islandMaterialKeys60 {
		for _, alias := range aliases {
			settings := map[string]any{
				key:                  alias,
				"UnrelatedSetting60": "LiquidGlass",
			}
			migrated := migrateIslandMaterialSettings60(settings)
			if got := migrated[key]; got != "Acrylic" {
				t.Errorf("%s=%q migrated to %v, want Acrylic", key, alias, got)
			}
			if got := settings[key]; got != alias {
				t.Errorf("migration mutated live %s: got %v, want %q", key, got, alias)
			}
			if got := migrated["UnrelatedSetting60"]; got != "LiquidGlass" {
				t.Errorf("migration touched unrelated setting: got %v", got)
			}
		}
	}
}

func TestValidLightFieldAndAcrylicMaterialValuesArePreserved(t *testing.T) {
	settings := map[string]any{
		"ClassicCapsuleMaterial": "LightField",
		"IslandMaterial":         "Acrylic",
		"MiniMaterial":           "LightField",
		"MiniExpandedMaterial":   "Acrylic",
		"PopupMaterial":          "Acrylic",
	}
	migrated := migrateIslandMaterialSettings60(settings)
	for _, key := range islandMaterialKeys60 {
		if migrated[key] != settings[key] {
			t.Errorf("%s valid value rewritten: got %v, want %v", key, migrated[key], settings[key])
		}
	}
}

func TestLegacyGlassAliasesMapReadOnlyToLightField(t *testing.T) {
	for _, alias := range []string{"Glass", "glass"} {
		settings := map[string]any{
			"ClassicCapsuleMaterial": alias,
			"UnrelatedSetting60":     alias,
		}
		migrated := migrateIslandMaterialSettings60(settings)
		if got := migrated["ClassicCapsuleMaterial"]; got != "LightField" {
			t.Errorf("%q migrated to %v, want LightField", alias, got)
		}
		if got := settings["ClassicCapsuleMaterial"]; got != alias {
			t.Errorf("migration mutated legacy %q to %v", alias, got)
		}
		if got := migrated["UnrelatedSetting60"]; got != alias {
			t.Errorf("migration touched unrelated setting: got %v", got)
		}
	}
}

// Fresh snapshots use Acrylic for all five keys. An explicit saved LightField
// or Acrylic must win, retired aliases normalize read-only, and migration must
// not invent defaults for missing keys.
func TestMaterialDefaultsAndExplicitSavedValuesAreDistinct(t *testing.T) {
	if len(islandMaterialDefaults60) != len(islandMaterialKeys60) {
		t.Fatalf("material defaults cover %d keys, want %d", len(islandMaterialDefaults60), len(islandMaterialKeys60))
	}
	fresh := map[string]any{}
	for _, key := range islandMaterialKeys60 {
		if def := islandMaterialDefaults60[key]; def != "Acrylic" {
			t.Errorf("fresh default %s = %q, want Acrylic", key, def)
		}
		if got := materialSelectedValue60(fresh, key, islandMaterialDefaults60[key]); got != "Acrylic" {
			t.Errorf("fresh %s selected %q, want Acrylic", key, got)
		}
		if got := materialSelectedValue60(map[string]any{key: ""}, key, islandMaterialDefaults60[key]); got != "Acrylic" {
			t.Errorf("empty %s selected %q, want Acrylic", key, got)
		}
	}
	if migrated := migrateIslandMaterialSettings60(fresh); len(migrated) != 0 {
		t.Errorf("migration invented material defaults for missing keys: %v", migrated)
	}

	explicit := map[string]any{
		"ClassicCapsuleMaterial": "LightField",
		"IslandMaterial":         "Acrylic",
		"MiniMaterial":           "LightField",
		"MiniExpandedMaterial":   "Acrylic",
		"PopupMaterial":          "LightField",
	}
	lightFieldSeen := false
	for _, key := range islandMaterialKeys60 {
		saved := explicit[key]
		if saved == "LightField" {
			lightFieldSeen = true
		}
		if got := materialSelectedValue60(explicit, key, islandMaterialDefaults60[key]); got != saved {
			t.Errorf("explicit %s selected %q, want saved %q", key, got, saved)
		}
	}
	if !lightFieldSeen {
		t.Fatal("explicit regression must include a saved LightField")
	}
	migrated := migrateIslandMaterialSettings60(explicit)
	for _, key := range islandMaterialKeys60 {
		if got := materialSelectedValue60(migrated, key, islandMaterialDefaults60[key]); got != explicit[key] {
			t.Errorf("migrated explicit %s selected %q, want saved %q", key, got, explicit[key])
		}
	}

	retired := map[string]any{
		"ClassicCapsuleMaterial": "LiquidGlass",
		"IslandMaterial":         "liquid_glass",
		"MiniMaterial":           "Glass",
		"MiniExpandedMaterial":   "glass",
		"PopupMaterial":          "Liquid Glass",
	}
	migrated = migrateIslandMaterialSettings60(retired)
	want := map[string]string{
		"ClassicCapsuleMaterial": "Acrylic",
		"IslandMaterial":         "Acrylic",
		"MiniMaterial":           "LightField",
		"MiniExpandedMaterial":   "LightField",
		"PopupMaterial":          "Acrylic",
	}
	for key, value := range want {
		if got := migrated[key]; got != value {
			t.Errorf("retired %s normalized to %v, want %s", key, got, value)
		}
		if got := retired[key]; got == value && got != "Glass" && got != "glass" {
			t.Errorf("migration mutated retired live value for %s: %v", key, got)
		}
	}
}

func TestMaterialOptionsExcludeRetiredLiquidGlass(t *testing.T) {
	if len(materialOptions) != 2 {
		t.Fatalf("materialOptions has %d choices, want 2", len(materialOptions))
	}
	want := []string{"LightField", "Acrylic"}
	for i, option := range materialOptions {
		if option[1] != want[i] {
			t.Errorf("materialOptions[%d] = %q, want %q", i, option[1], want[i])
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
		"ClassicCapsuleMaterial": "LiquidGlass", // legacy snapshot: displays as Acrylic
		"IslandMaterial":         "LightField",
		"MiniMaterial":           "Acrylic",
		"MiniExpandedMaterial":   "LightField",
		"PopupMaterial":          "Acrylic",
	}
	a.openSettings(TabIslandFirst + 1)
	tt := ui.NewTester(a.View, WindowW, WindowH)
	tt.Frame()
	tt.Frame()
	tt.Scroll(float32(WindowW)/2, 420, 0, float32(a.settingsPanel.bodyHeight)*0.40)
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
