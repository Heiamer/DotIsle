// Material scope: DotIsle 5.5.5 restores 耀光玻璃 (LightField) and 亚克力
// (AcrylicClassic) while naming the current dark smoked-crystal look 玄墨水晶
// (SmokedCrystal), which is the new default for all five island material keys.
//
// 5.5.5 snapshots stored "Acrylic" for that dark look, so reads map it to
// SmokedCrystal without writing back. The restored choice uses its own
// AcrylicClassic key, which must never be normalized back to the default.
// Retired Glass maps to LightField and every LiquidGlass alias maps to
// AcrylicClassic; Liquid Glass is never offered again. Empty and unknown
// values fall back to the new default.
package ui

import "strings"

var materialOptions = [3][2]string{
	{"玄墨水晶", "SmokedCrystal"},
	{"耀光玻璃", "LightField"},
	{"亚克力", "AcrylicClassic"},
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
	"ClassicCapsuleMaterial": "SmokedCrystal",
	"IslandMaterial":         "SmokedCrystal",
	"MiniMaterial":           "SmokedCrystal",
	"MiniExpandedMaterial":   "SmokedCrystal",
	"PopupMaterial":          "SmokedCrystal",
}

// normalizeIslandMaterialValue60 maps legacy identifiers to the three current
// keys. The 5.5.5 value "Acrylic" means its smoked-crystal appearance, while
// the restored classic acrylic lives under "AcrylicClassic" and is preserved.
func normalizeIslandMaterialValue60(value string) string {
	canonical := strings.ToLower(strings.TrimSpace(value))
	canonical = strings.NewReplacer("-", "", "_", "", " ", "").Replace(canonical)
	switch canonical {
	case "lightfield", "glass":
		return "LightField"
	case "acrylicclassic", "liquidglass":
		return "AcrylicClassic"
	default:
		// Includes the legacy "acrylic", the new "smokedcrystal", empty and
		// unknown values.
		return "SmokedCrystal"
	}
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
