// Material scope: DotIsle 6.0 refines island surface materials into four distinct finishes:
//   - 曜光流体 (LiquidGlass): classic fluid light-field glass (velvet dark top -> translucent frost bottom)
//   - 冰雾毛玻璃 (MonetFrost): real-time Windows HostBackdrop Gaussian frosted glass with Monet tint
//   - 流彩渐变 (ColorCard): vibrant adaptive gradient surface from cover/Monet accent
//   - 曜黑哑光 (SolidDark): deep matte obsidian with maximum contrast (default)
//
// Legacy keys (Obsidian, SmokedCrystal, AcrylicClassic, Acrylic, LightField, Glass, SolidLight)
// map read-only to their corresponding current key without mutating saved snapshots.
package ui

import (
	"dotisle/settings/i18n"
	"strings"
)

var materialOptions = [4][2]string{
	{tr(i18n.KeyUiMaterialScope45f206f6), "LiquidGlass"},
	{tr(i18n.KeyUiMaterialScopeC0e48cb2), "MonetFrost"},
	{tr(i18n.KeyUiMaterialScope8e7d110b), "ColorCard"},
	{tr(i18n.KeyUiMaterialScope60f07d1b), "SolidDark"},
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
	"ClassicCapsuleMaterial": "SolidDark",
	"IslandMaterial":         "SolidDark",
	"MiniMaterial":           "SolidDark",
	"MiniExpandedMaterial":   "SolidDark",
	"PopupMaterial":          "SolidDark",
}

// normalizeIslandMaterialValue60 maps legacy identifiers to the four unified
// material keys ("LiquidGlass", "MonetFrost", "ColorCard", "SolidDark").
func normalizeIslandMaterialValue60(value string) string {
	canonical := strings.ToLower(strings.TrimSpace(value))
	canonical = strings.NewReplacer("-", "", "_", "", " ", "").Replace(canonical)
	switch canonical {
	case "liquidglass", "glass", "lumen", "lightfield":
		return "LiquidGlass"
	case "monetfrost":
		return "MonetFrost"
	case "colorcard":
		return "ColorCard"
	case "soliddark", "solidlight", "obsidian", "smokedcrystal", "acrylic", "acrylicclassic":
		return "SolidDark"
	default:
		return "SolidDark"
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
