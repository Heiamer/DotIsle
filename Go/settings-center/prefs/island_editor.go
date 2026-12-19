package prefs

import (
	"encoding/json"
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
		TopGap:               12,
		ExpandedCornerRadius: 38,
		DualSatellite:        true,
		ModuleOrder:          []string{"music", "devices", "verification", "focus", "quota", "clipboard"},
		ModuleVisibility:     map[string]bool{"music": true, "devices": true, "verification": true, "focus": true, "quota": false, "clipboard": true},
	}
}

func LoadIslandEditor(path string) (IslandEditor, error) {
	p := DefaultIslandEditor()
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return p, nil
	}
	if err != nil {
		return p, err
	}
	if len(raw) > 8192 {
		return p, ErrPrefs("灵动岛编辑器配置过大，已保留原文件")
	}
	if err := json.Unmarshal(raw, &p); err != nil {
		return DefaultIslandEditor(), err
	}
	if p.TopGap < 0 {
		p.TopGap = 12
	} else if p.TopGap > 24 {
		p.TopGap = 24
	}
	if p.ExpandedCornerRadius < 8 || p.ExpandedCornerRadius > 48 {
		p.ExpandedCornerRadius = 38
	}
	if len(p.ModuleOrder) == 0 {
		p.ModuleOrder = DefaultIslandEditor().ModuleOrder
	}
	if p.ModuleVisibility == nil {
		p.ModuleVisibility = DefaultIslandEditor().ModuleVisibility
	}
	return p, nil
}

func SaveIslandEditor(path string, p IslandEditor) error { return atomicSave(path, p) }
