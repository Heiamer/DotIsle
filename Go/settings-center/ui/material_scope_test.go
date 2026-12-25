package ui

import (
	"image/png"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestRetiredLiquidGlassMaterialValuesMigrateToAcrylicClassic(t *testing.T) {
	aliases := []string{"LiquidGlass", "liquidGlass", "liquid_glass", "Liquid Glass"}
	for _, key := range islandMaterialKeys60 {
		for _, alias := range aliases {
			settings := map[string]any{
				key:                  alias,
				"UnrelatedSetting60": "LiquidGlass",
			}
			migrated := migrateIslandMaterialSettings60(settings)
			if got := migrated[key]; got != "AcrylicClassic" {
				t.Errorf("%s=%q migrated to %v, want AcrylicClassic", key, alias, got)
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

func TestValidMaterialValuesArePreservedAndOldAcrylicMeansSmokedCrystal(t *testing.T) {
	settings := map[string]any{
		"ClassicCapsuleMaterial": "LightField",
		"IslandMaterial":         "AcrylicClassic",
		"MiniMaterial":           "SmokedCrystal",
		"MiniExpandedMaterial":   "AcrylicClassic",
		"PopupMaterial":          "SmokedCrystal",
	}
	migrated := migrateIslandMaterialSettings60(settings)
	for _, key := range islandMaterialKeys60 {
		if migrated[key] != settings[key] {
			t.Errorf("%s valid value rewritten: got %v, want %v", key, migrated[key], settings[key])
		}
	}
	// The 5.5.5 snapshot value "Acrylic" was the smoked-crystal look and must
	// display as the new default, not as the restored classic acrylic.
	for _, key := range islandMaterialKeys60 {
		legacy := migrateIslandMaterialSettings60(map[string]any{key: "Acrylic"})
		if got := legacy[key]; got != "SmokedCrystal" {
			t.Errorf("legacy %s=Acrylic normalized to %v, want SmokedCrystal", key, got)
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

// Fresh snapshots use SmokedCrystal for all five keys. An explicit saved
// LightField or AcrylicClassic must win, retired aliases normalize read-only,
// and migration must not invent defaults for missing keys.
func TestMaterialDefaultsAndExplicitSavedValuesAreDistinct(t *testing.T) {
	if len(islandMaterialDefaults60) != len(islandMaterialKeys60) {
		t.Fatalf("material defaults cover %d keys, want %d", len(islandMaterialDefaults60), len(islandMaterialKeys60))
	}
	fresh := map[string]any{}
	for _, key := range islandMaterialKeys60 {
		if def := islandMaterialDefaults60[key]; def != "SmokedCrystal" {
			t.Errorf("fresh default %s = %q, want SmokedCrystal", key, def)
		}
		if got := materialSelectedValue60(fresh, key, islandMaterialDefaults60[key]); got != "SmokedCrystal" {
			t.Errorf("fresh %s selected %q, want SmokedCrystal", key, got)
		}
		if got := materialSelectedValue60(map[string]any{key: ""}, key, islandMaterialDefaults60[key]); got != "SmokedCrystal" {
			t.Errorf("empty %s selected %q, want SmokedCrystal", key, got)
		}
	}
	if migrated := migrateIslandMaterialSettings60(fresh); len(migrated) != 0 {
		t.Errorf("migration invented material defaults for missing keys: %v", migrated)
	}

	explicit := map[string]any{
		"ClassicCapsuleMaterial": "LightField",
		"IslandMaterial":         "AcrylicClassic",
		"MiniMaterial":           "LightField",
		"MiniExpandedMaterial":   "AcrylicClassic",
		"PopupMaterial":          "LightField",
	}
	lightFieldSeen := false
	acrylicSeen := false
	for _, key := range islandMaterialKeys60 {
		saved := explicit[key]
		if saved == "LightField" {
			lightFieldSeen = true
		}
		if saved == "AcrylicClassic" {
			acrylicSeen = true
		}
		if got := materialSelectedValue60(explicit, key, islandMaterialDefaults60[key]); got != saved {
			t.Errorf("explicit %s selected %q, want saved %q", key, got, saved)
		}
	}
	if !lightFieldSeen || !acrylicSeen {
		t.Fatal("explicit regression must include saved LightField and AcrylicClassic")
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
		"ClassicCapsuleMaterial": "AcrylicClassic",
		"IslandMaterial":         "AcrylicClassic",
		"MiniMaterial":           "LightField",
		"MiniExpandedMaterial":   "LightField",
		"PopupMaterial":          "AcrylicClassic",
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

func TestMaterialOptionsOfferTheThreeCurrentLooksAndExcludeLiquidGlass(t *testing.T) {
	if len(materialOptions) != 3 {
		t.Fatalf("materialOptions has %d choices, want 3", len(materialOptions))
	}
	wantNames := []string{"玄墨水晶", "耀光玻璃", "亚克力"}
	wantValues := []string{"SmokedCrystal", "LightField", "AcrylicClassic"}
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
	for _, option := range materialOptions {
		if strings.Contains(strings.ToLower(option[0]), "液态") {
			t.Errorf("material option %q revives retired Liquid Glass", option[0])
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
		"ClassicCapsuleMaterial": "Acrylic", // legacy 5.5.5 snapshot: displays as 玄墨水晶
		"IslandMaterial":         "LightField",
		"MiniMaterial":           "SmokedCrystal",
		"MiniExpandedMaterial":   "LightField",
		"PopupMaterial":          "AcrylicClassic",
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
