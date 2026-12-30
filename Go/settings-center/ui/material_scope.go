// Material scope: DotIsle 6.0 refines island surface materials into five distinct finishes:
//   - 凝光视效 (LiquidGlass): 16px creamy blur + uniform translucent glass + bottom Monet bloom + dual-arc rim light (default)
//   - 云母材质 (MonetFrost): Windows 11 native blurred wallpaper Mica + dark Mica luminosity/tint + subtle top bevel
//   - 莫奈毛玻璃 (MonetGlass): desktop-widget-grade 24px frost + adaptive Monet dark veil + 135° soft rim
//   - 流彩渐变 (ColorCard): vibrant adaptive gradient surface from cover/Monet accent
//   - 曜黑哑光 (SolidDark): deep matte obsidian with maximum contrast
//
// Legacy keys (Obsidian, SmokedCrystal, AcrylicClassic, Acrylic, LightField, Glass, SolidLight, Luminous, Mica)
// map read-only to their corresponding current key without mutating saved snapshots.
package ui

import "strings"

var materialOptions = [5][2]string{
	{"凝光视效", "LiquidGlass"},
	{"云母材质", "MonetFrost"},
	{"莫奈毛玻璃", "MonetGlass"},
	{"流彩渐变", "ColorCard"},
	{"曜黑哑光", "SolidDark"},
}

// All five island material keys covered by the compatibility contract.
var islandMaterialKeys60 = [...]string{
	"ClassicCapsuleMaterial",
	"IslandMaterial",
	"MiniMaterial",
	"MiniExpandedMaterial",
	"PopupMaterial",
}

// islandMaterialDefaults60 mirrors the native fresh-install defaults.
var islandMaterialDefaults60 = map[string]string{
	"ClassicCapsuleMaterial": "LiquidGlass",
	"IslandMaterial":         "LiquidGlass",
	"MiniMaterial":           "LiquidGlass",
	"MiniExpandedMaterial":   "LiquidGlass",
	"PopupMaterial":          "LiquidGlass",
}

// normalizeIslandMaterialValue60 maps legacy identifiers to the five unified
// material keys ("LiquidGlass", "MonetFrost", "MonetGlass", "ColorCard", "SolidDark").
func normalizeIslandMaterialValue60(value string) string {
	canonical := strings.ToLower(strings.TrimSpace(value))
	canonical = strings.NewReplacer("-", "", "_", "", " ", "").Replace(canonical)
	switch canonical {
	case "liquidglass", "glass", "lumen", "lightfield", "luminous", "luminousglass":
		return "LiquidGlass"
	case "monetfrost", "mica", "micaalt":
		return "MonetFrost"
	case "monetglass", "monetblur":
		return "MonetGlass"
	case "colorcard":
		return "ColorCard"
	case "soliddark", "solidlight", "obsidian", "smokedcrystal", "acrylic", "acrylicclassic":
		return "SolidDark"
	default:
		return "LiquidGlass"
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
