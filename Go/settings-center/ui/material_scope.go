// Material scope: DotIsle 1.0 retires Liquid Glass Beta as a selectable
// material. LightField (曜光玻璃) and Acrylic remain independent choices. Fresh
// native settings default all five material keys to Acrylic, so a missing or
// empty snapshot key also falls back to Acrylic. The Go center may receive an
// unnormalized legacy snapshot before the native side has migrated it, so reads
// map retired Glass to LightField and retired LiquidGlass aliases to Acrylic
// without writing back or rewriting valid choices.
package ui

import "strings"

var materialOptions = [2][2]string{
	{"曜光玻璃", "LightField"},
	{"亚克力", "Acrylic"},
}

// All five island material keys covered by the compatibility contract.
var islandMaterialKeys60 = [...]string{
	"ClassicCapsuleMaterial",
	"IslandMaterial",
	"MiniMaterial",
	"MiniExpandedMaterial",
	"PopupMaterial",
}

// islandMaterialDefaults60 mirrors the native fresh-install defaults. It is
// read-only: migration never injects these values into a saved snapshot.
var islandMaterialDefaults60 = map[string]string{
	"ClassicCapsuleMaterial": "Acrylic",
	"IslandMaterial":         "Acrylic",
	"MiniMaterial":           "Acrylic",
	"MiniExpandedMaterial":   "Acrylic",
	"PopupMaterial":          "Acrylic",
}

// normalizeIslandMaterialValue60 maps legacy Glass identifiers to LightField
// and retired Liquid Glass identifiers to Acrylic. It leaves LightField,
// Acrylic and every unrelated value untouched.
func normalizeIslandMaterialValue60(value string) string {
	canonical := strings.ToLower(strings.TrimSpace(value))
	canonical = strings.NewReplacer("-", "", "_", "", " ", "").Replace(canonical)
	switch canonical {
	case "liquidglass":
		return "Acrylic"
	case "glass":
		return "LightField"
	}
	return value
}

// migrateIslandMaterialSettings60 returns a shallow copy with the five material
// keys normalized for reading. It never mutates the live snapshot.
func migrateIslandMaterialSettings60(settings map[string]any) map[string]any {
	out := make(map[string]any, len(settings))
	for key, value := range settings {
		out[key] = value
	}
	for _, key := range islandMaterialKeys60 {
		if value, ok := out[key].(string); ok {
			out[key] = normalizeIslandMaterialValue60(value)
		}
	}
	return out
}

func materialSelectedValue60(settings map[string]any, key, def string) string {
	if value, ok := settings[key].(string); ok && value != "" {
		return normalizeIslandMaterialValue60(value)
	}
	return def
}
