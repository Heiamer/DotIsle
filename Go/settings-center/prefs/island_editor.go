package prefs

import (
	"os"
)

// IslandEditor stores the DotIsle 1.0 island-editor draft. Expanded-card
// radius is mirrored into the native MotionRadius setting on apply. Top gap is
// preview-only: the native hardware anchor uses HARDWARE_TOP_INSET and
// MotionGap affects only the morph animation lift, so it has no matching
// top-inset setting yet. The dual-satellite, module order and combined
// visibility/order rows also remain local to the Go control center until the
// native contract exposes matching commands.
type IslandEditor struct {
	TopGap               float64         `json:"topGap"`
	ExpandedCornerRadius float64         `json:"expandedCornerRadius"`
	DualSatellite        bool            `json:"dualSatellite"`
	ModuleOrder          []string        `json:"moduleOrder,omitempty"`
	ModuleVisibility     map[string]bool `json:"moduleVisibility,omitempty"`
}

func DefaultIslandEditor() IslandEditor {
	return IslandEditor{
		TopGap:               CanonicalNumericBounds["IslandTopGap"].Fallback,
		ExpandedCornerRadius: CanonicalMotionBounds["Radius"].Fallback,
		DualSatellite:        true,
		ModuleOrder:          []string{"music", "devices", "verification", "focus", "quota"},
		ModuleVisibility:     map[string]bool{"music": true, "devices": true, "verification": true, "focus": true, "quota": false},
	}
}

func LoadIslandEditor(path string) (IslandEditor, error) {
	p := DefaultIslandEditor()
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		ClearCorrupt(path)
		return p, nil
	}
	if err != nil {
		MarkCorrupt(path, "灵动岛编辑器配置读取失败，原文件已保留："+err.Error())
		return p, err
	}
	if len(raw) > 8192 {
		reason := "灵动岛编辑器配置过大，已保留原文件"
		MarkCorrupt(path, reason)
		return p, ErrPrefs(reason)
	}
	if _, err := UnmarshalJSONObject(raw, &p); err != nil {
		MarkCorrupt(path, "灵动岛编辑器配置读取失败，原文件已保留："+err.Error())
		return DefaultIslandEditor(), err
	}
	topGapBound := CanonicalNumericBounds["IslandTopGap"]
	if p.TopGap < topGapBound.Min {
		p.TopGap = topGapBound.Fallback
	} else if p.TopGap > topGapBound.Max {
		p.TopGap = topGapBound.Max
	}
	radiusBound := CanonicalMotionBounds["Radius"]
	if p.ExpandedCornerRadius < radiusBound.Min || p.ExpandedCornerRadius > radiusBound.Max {
		p.ExpandedCornerRadius = radiusBound.Fallback
	}
	if len(p.ModuleOrder) == 0 {
		p.ModuleOrder = DefaultIslandEditor().ModuleOrder
	}
	if p.ModuleVisibility == nil {
		p.ModuleVisibility = DefaultIslandEditor().ModuleVisibility
	}
	ClearCorrupt(path)
	return p, nil
}

func SaveIslandEditor(path string, p IslandEditor) error { return atomicSave(path, p) }
