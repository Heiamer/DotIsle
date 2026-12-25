package prefs

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
)

const maxSettingsSyncMergeDepth = 16

// CoreDefaultsMap returns a fresh deep copy of the canonical settings.json defaults.
func CoreDefaultsMap() map[string]any {
	out := make(map[string]any)
	_ = json.Unmarshal([]byte(coreDefaultsJSON), &out)
	return out
}

func cloneJSONValue(v any) any {
	switch x := v.(type) {
	case map[string]any:
		cp := make(map[string]any, len(x))
		for k, val := range x {
			cp[k] = cloneJSONValue(val)
		}
		return cp
	case []any:
		cp := make([]any, len(x))
		for i, val := range x {
			cp[i] = cloneJSONValue(val)
		}
		return cp
	default:
		return v
	}
}

// MergePartialSettingsObject recursively merges patch into dst in-place without
// clobbering sibling keys in nested objects (such as taskbar.noLyricDisplay).
func MergePartialSettingsObject(dst, patch map[string]any) {
	mergePartialSettingsDepth(dst, patch, 0)
}

func mergePartialSettingsDepth(dst, patch map[string]any, depth int) {
	if dst == nil || patch == nil || depth >= maxSettingsSyncMergeDepth {
		return
	}
	for k, v := range patch {
		if existing, ok := dst[k]; ok {
			dstChild, dstIsMap := existing.(map[string]any)
			srcChild, srcIsMap := v.(map[string]any)
			if dstIsMap && srcIsMap {
				mergePartialSettingsDepth(dstChild, srcChild, depth+1)
				continue
			}
		}
		dst[k] = cloneJSONValue(v)
	}
}

func asFiniteFloat(v any) (float64, bool) {
	switch n := v.(type) {
	case float64:
		if !math.IsNaN(n) && !math.IsInf(n, 0) {
			return n, true
		}
	case int:
		return float64(n), true
	case int64:
		return float64(n), true
	}
	return 0, false
}

func ensureSubMap(root map[string]any, key string) map[string]any {
	if sub, ok := root[key].(map[string]any); ok {
		return sub
	}
	sub := make(map[string]any)
	root[key] = sub
	return sub
}

// NormalizeSyncedSettingsMap merges in onto canonical defaults, migrates and removes
// legacy flat Motion*/Spring*/MotionLock aliases, and synchronizes bidirectional
// dockMode / TaskbarModeEnabled / TaskbarDockAlign / TaskbarPosition aliases.
func NormalizeSyncedSettingsMap(in map[string]any) map[string]any {
	merged := CoreDefaultsMap()
	if in != nil {
		MergePartialSettingsObject(merged, in)
	}

	// 1. Migrate legacy flat Motion* / Spring* / MotionLock aliases into Motion and deduplicate.
	motion := ensureSubMap(merged, "Motion")
	spring := ensureSubMap(motion, "Spring")

	defaults := CoreDefaultsMap()
	defMotion, _ := defaults["Motion"].(map[string]any)
	defSpring, _ := defMotion["Spring"].(map[string]any)
	migrateNum := func(flatKey string, target map[string]any, defObj map[string]any, targetKey string) {
		if raw, exists := merged[flatKey]; exists {
			if f, ok := asFiniteFloat(raw); ok {
				nestedUnchanged := true
				if cur, ok := asFiniteFloat(target[targetKey]); ok {
					if def, dok := asFiniteFloat(defObj[targetKey]); dok {
						nestedUnchanged = cur == def
					}
				}
				if nestedUnchanged {
					target[targetKey] = f
				}
			}
			delete(merged, flatKey)
		}
	}
	migrateNum("MotionRadius", motion, defMotion, "Radius")
	migrateNum("MotionDuration", motion, defMotion, "Duration")
	migrateNum("MotionCollapseDuration", motion, defMotion, "CollapseDuration")
	migrateNum("MotionGap", motion, defMotion, "Gap")
	migrateNum("SpringStiffness", spring, defSpring, "Stiffness")
	migrateNum("SpringDamping", spring, defSpring, "Damping")
	migrateNum("SpringMass", spring, defSpring, "Mass")
	if rawLock, exists := merged["MotionLock"]; exists {
		if b, ok := rawLock.(bool); ok {
			motion["Lock"] = b
		}
		delete(merged, "MotionLock")
	}
	if _, ok := motion["Lock"].(bool); !ok {
		motion["Lock"] = false
	}
	clampMotion := func(target map[string]any, key string, lo, hi, fallback float64) {
		f, ok := asFiniteFloat(target[key])
		if !ok {
			target[key] = fallback
			return
		}
		target[key] = clamp(f, lo, hi)
	}
	clampMotion(motion, "Radius", 8, 48, 30)
	clampMotion(motion, "Duration", 250, 1200, 480)
	clampMotion(motion, "CollapseDuration", 150, 700, 440)
	clampMotion(motion, "Gap", 0, 24, 8)
	clampMotion(spring, "Stiffness", 100, 1000, 380)
	clampMotion(spring, "Damping", 10, 80, 28)
	clampMotion(spring, "Mass", 0.3, 2.0, 0.8)

	// Ensure DesktopWidgetSizes is always a map.
	if _, ok := merged["DesktopWidgetSizes"].(map[string]any); !ok {
		merged["DesktopWidgetSizes"] = map[string]any{}
	}

	// 2. Bidirectional dockMode <-> TaskbarModeEnabled sync.
	dockMode, _ := merged["dockMode"].(string)
	if dockMode != "Top" && dockMode != "Side" && dockMode != "Taskbar" {
		dockMode = "Top"
	}
	tbEnabled, _ := merged["TaskbarModeEnabled"].(bool)
	if dockMode == "Taskbar" {
		tbEnabled = true
	} else if tbEnabled && dockMode == "Top" {
		// If caller explicitly set TaskbarModeEnabled=true while dockMode was default "Top"
		if in != nil {
			if _, hasDock := in["dockMode"]; !hasDock {
				dockMode = "Taskbar"
			} else {
				tbEnabled = false
			}
		} else {
			dockMode = "Taskbar"
		}
	} else {
		tbEnabled = false
	}
	merged["dockMode"] = dockMode
	merged["TaskbarModeEnabled"] = tbEnabled

	// 3. Bidirectional TaskbarDockAlign <-> taskbar.alignMode and TaskbarPosition <-> taskbar.positionPct.
	tb := ensureSubMap(merged, "taskbar")
	validAlign := func(s string) bool {
		return s == "Free" || s == "Auto" || s == "Left" || s == "Right"
	}
	flatAlign, _ := merged["TaskbarDockAlign"].(string)
	nestedAlign, _ := tb["alignMode"].(string)
	align := "Auto"
	flatAlignExplicit, nestedAlignExplicit := false, false
	if in != nil {
		_, flatAlignExplicit = in["TaskbarDockAlign"]
		if nested, ok := in["taskbar"].(map[string]any); ok {
			_, nestedAlignExplicit = nested["alignMode"]
		}
	}
	if flatAlignExplicit && validAlign(flatAlign) {
		align = flatAlign
	} else if nestedAlignExplicit && validAlign(nestedAlign) {
		align = nestedAlign
	} else {
		if validAlign(flatAlign) {
			align = flatAlign
		}
		if validAlign(nestedAlign) && align == "Auto" && nestedAlign != "Auto" {
			align = nestedAlign
		}
	}
	merged["TaskbarDockAlign"] = align
	tb["alignMode"] = align

	flatPos, hasFlatPos := asFiniteFloat(merged["TaskbarPosition"])
	nestedPos, hasNestedPos := asFiniteFloat(tb["positionPct"])
	pos := 0.0
	flatPosExplicit, nestedPosExplicit := false, false
	if in != nil {
		_, flatPosExplicit = in["TaskbarPosition"]
		if nested, ok := in["taskbar"].(map[string]any); ok {
			_, nestedPosExplicit = nested["positionPct"]
		}
	}
	if flatPosExplicit && hasFlatPos {
		pos = clamp(flatPos, 0, 100)
	} else if nestedPosExplicit && hasNestedPos {
		pos = clamp(nestedPos, 0, 100)
	} else {
		if hasFlatPos {
			pos = clamp(flatPos, 0, 100)
		}
		if hasNestedPos && pos == 0 && nestedPos != 0 {
			pos = clamp(nestedPos, 0, 100)
		}
	}
	merged["TaskbarPosition"] = pos
	tb["positionPct"] = pos

	return merged
}

// ApplyPartialSettingUpdate applies a single settings update (matching C++ Model::configure)
// with recursive deep-merge for nested objects and bidirectional alias synchronization.
func ApplyPartialSettingUpdate(settings map[string]any, key string, value any) map[string]any {
	next := NormalizeSyncedSettingsMap(settings)
	switch key {
	case "taskbar", "sideDock", "idleFallback", "Motion", "DesktopWidgetSizes",
		"MultiMonitor", "PluginCards", "ReminderPlugins", "AiQuotaMonitor",
		"CalendarSync", "AiSessionMonitor", "ImAggregator", "MusicCustomLayout":
		if patch, ok := value.(map[string]any); ok {
			dst := ensureSubMap(next, key)
			MergePartialSettingsObject(dst, patch)
			if key == "taskbar" {
				if a, ok := patch["alignMode"].(string); ok {
					next["TaskbarDockAlign"] = a
				}
				if p, ok := asFiniteFloat(patch["positionPct"]); ok {
					next["TaskbarPosition"] = clamp(p, 0, 100)
				}
			}
		}
	case "MotionRadius", "MotionDuration", "MotionCollapseDuration", "MotionGap",
		"MotionLock", "SpringStiffness", "SpringDamping", "SpringMass":
		next[key] = cloneJSONValue(value)
	case "dockMode":
		if s, ok := value.(string); ok {
			next["dockMode"] = s
			next["TaskbarModeEnabled"] = (s == "Taskbar")
		}
	case "TaskbarModeEnabled":
		if b, ok := value.(bool); ok {
			next["TaskbarModeEnabled"] = b
			if b {
				next["dockMode"] = "Taskbar"
			} else if cur, _ := next["dockMode"].(string); cur == "Taskbar" {
				next["dockMode"] = "Top"
			}
		}
	case "TaskbarDockAlign":
		if s, ok := value.(string); ok {
			next["TaskbarDockAlign"] = s
			ensureSubMap(next, "taskbar")["alignMode"] = s
		}
	case "TaskbarPosition":
		if f, ok := asFiniteFloat(value); ok {
			clamped := clamp(f, 0, 100)
			next["TaskbarPosition"] = clamped
			ensureSubMap(next, "taskbar")["positionPct"] = clamped
		}
	default:
		next[key] = cloneJSONValue(value)
	}
	return NormalizeSyncedSettingsMap(next)
}

// SyncPreferencesToSettings projects shared dual-store fields from Preferences
// (preferences.json) into a normalized settings.json map without losing other keys.
func SyncPreferencesToSettings(p Preferences, settings map[string]any) map[string]any {
	next := NormalizeSyncedSettingsMap(settings)
	if p.Dark {
		next["SettingsTheme"] = "Dark"
	} else if cur, _ := next["SettingsTheme"].(string); cur == "Dark" {
		next["SettingsTheme"] = "Light"
	}
	next["ControlCenterMonetEnabled"] = p.Monet
	next["Translation"] = p.Translation
	next["WordHighlight"] = p.WordHighlight
	next["OnlineSongInfo"] = p.Online
	next["BrowserMediaEnabled"] = p.IncludeBrowser
	next["OffsetMilliseconds"] = float64(clamp(float64(p.OffsetMs), -10000, 10000))
	next["ReduceMotionEnabled"] = p.ReducedMotion
	next["AlwaysOnTop"] = p.AlwaysOnTop
	next["TodoRemindersEnabled"] = p.ReminderSound
	folders := make([]any, 0, len(p.LocalFolders))
	for _, f := range p.LocalFolders {
		folders = append(folders, f)
	}
	next["LocalFolders"] = folders
	return NormalizeSyncedSettingsMap(next)
}

// SyncSettingsToPreferences projects shared dual-store fields from a settings.json
// map back into Preferences (preferences.json) so both stores stay consistent.
func SyncSettingsToPreferences(settings map[string]any, base Preferences) Preferences {
	s := NormalizeSyncedSettingsMap(settings)
	p := base
	if theme, ok := s["SettingsTheme"].(string); ok {
		switch theme {
		case "Dark":
			p.Dark = true
		case "Light":
			p.Dark = false
		}
	}
	if b, ok := s["ControlCenterMonetEnabled"].(bool); ok {
		p.Monet = b
	}
	if b, ok := s["Translation"].(bool); ok {
		p.Translation = b
	}
	if b, ok := s["WordHighlight"].(bool); ok {
		p.WordHighlight = b
	}
	if b, ok := s["OnlineSongInfo"].(bool); ok {
		p.Online = b
	}
	if b, ok := s["BrowserMediaEnabled"].(bool); ok {
		p.IncludeBrowser = b
	}
	if f, ok := asFiniteFloat(s["OffsetMilliseconds"]); ok {
		p.OffsetMs = int(math.Round(clamp(f, -10000, 10000)))
	}
	if b, ok := s["ReduceMotionEnabled"].(bool); ok {
		p.ReducedMotion = b
	}
	if b, ok := s["AlwaysOnTop"].(bool); ok {
		p.AlwaysOnTop = b
	}
	if b, ok := s["TodoRemindersEnabled"].(bool); ok {
		p.ReminderSound = b
	}
	if arr, ok := s["LocalFolders"].([]any); ok {
		folders := make([]string, 0, len(arr))
		for _, item := range arr {
			if str, ok := item.(string); ok {
				folders = append(folders, str)
			}
		}
		p.LocalFolders = folders
	}
	return p
}

// LoadSettingsMap loads and normalizes settings.json from dataDir.
func LoadSettingsMap(dataDir string) (map[string]any, error) {
	path := filepath.Join(dataDir, "settings.json")
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return CoreDefaultsMap(), nil
	}
	if err != nil {
		return nil, err
	}
	in := make(map[string]any)
	if err := json.Unmarshal(StripUTF8BOM(raw), &in); err != nil {
		return nil, err
	}
	return NormalizeSyncedSettingsMap(in), nil
}

// SaveSyncedDualStore atomically persists both settings.json and preferences.json
// after synchronizing all shared fields.
func SaveSyncedDualStore(dataDir string, p Preferences, settings map[string]any) error {
	normalized := NormalizeSyncedSettingsMap(settings)
	syncedPrefs := SyncSettingsToPreferences(normalized, p)
	if err := atomicSave(filepath.Join(dataDir, "settings.json"), normalized); err != nil {
		return err
	}
	return Save(filepath.Join(dataDir, "preferences.json"), &syncedPrefs)
}
