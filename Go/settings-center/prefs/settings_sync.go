package prefs

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
	"strings"
)

const maxSettingsSyncMergeDepth = 16

// NumericBound defines the canonical [Min, Max] range and Fallback default
// shared across settings normalization, partial updates, and backup migration.
// Must stay 1:1 aligned with Cpp/island-core/src/settings_merge.h (island::settings_merge::bounds).
type NumericBound struct {
	Min      float64
	Max      float64
	Fallback float64
}

// CanonicalNumericBounds is the single source of truth on the Go side for
// top-level numeric setting ranges.
var CanonicalNumericBounds = map[string]NumericBound{
	"CompactWidth":              {Min: 180, Max: 420, Fallback: 260},
	"AutoCompactMaxWidth":       {Min: 260, Max: 600, Fallback: 420},
	"FontSize":                  {Min: 10, Max: 28, Fallback: 14},
	"IslandOpacity":             {Min: 20, Max: 100, Fallback: 100},
	"TopFraction":               {Min: 0, Max: 0.95, Fallback: 0.015},
	"CenterX":                   {Min: 0.05, Max: 0.95, Fallback: 0.5},
	"TaskbarPosition":           {Min: 0, Max: 100, Fallback: 0},
	"TaskbarWidth":              {Min: 220, Max: 640, Fallback: 340},
	"OffsetMilliseconds":        {Min: -10000, Max: 10000, Fallback: 0},
	"NotificationHistoryDays":   {Min: 1, Max: 30, Fallback: 7},
	"FileShelfMaxItems":         {Min: 5, Max: 100, Fallback: 24},
	"FileShelfTtlHours":         {Min: 0, Max: 720, Fallback: 0},
	"ClipboardMaxItems":         {Min: 5, Max: 200, Fallback: 50},
	"ClipboardMaxItemBytes":     {Min: 1024, Max: 262144, Fallback: 65536},
	"NotificationInboxMaxItems": {Min: 10, Max: 200, Fallback: 80},
	"IslandTopGap":              {Min: 0, Max: 32, Fallback: 3},
	"CapsuleCornerRadius":       {Min: 8, Max: 32, Fallback: 21},
	"NotificationVolume":        {Min: 0, Max: 100, Fallback: 35},
	"TodoVolume":                {Min: 0, Max: 100, Fallback: 45},
	"DeviceVolume":              {Min: 0, Max: 100, Fallback: 55},
	"TimerVolume":               {Min: 0, Max: 100, Fallback: 55},
}

// CanonicalMotionBounds is the single source of truth on the Go side for Motion.* numeric ranges.
var CanonicalMotionBounds = map[string]NumericBound{
	"Radius":           {Min: 8, Max: 48, Fallback: 30},
	"Duration":         {Min: 250, Max: 1200, Fallback: 480},
	"CollapseDuration": {Min: 150, Max: 700, Fallback: 440},
	"Gap":              {Min: 0, Max: 24, Fallback: 8},
}

// CanonicalSpringBounds is the single source of truth on the Go side for Motion.Spring.* numeric ranges.
var CanonicalSpringBounds = map[string]NumericBound{
	"Stiffness": {Min: 100, Max: 1000, Fallback: 380},
	"Damping":   {Min: 10, Max: 80, Fallback: 28},
	"Mass":      {Min: 0.3, Max: 2.0, Fallback: 0.8},
}

var canonicalNumericBoundKeys = []string{
	"CompactWidth",
	"AutoCompactMaxWidth",
	"FontSize",
	"IslandOpacity",
	"TopFraction",
	"CenterX",
	"TaskbarPosition",
	"TaskbarWidth",
	"OffsetMilliseconds",
	"NotificationHistoryDays",
	"FileShelfMaxItems",
	"FileShelfTtlHours",
	"ClipboardMaxItems",
	"ClipboardMaxItemBytes",
	"NotificationInboxMaxItems",
	"IslandTopGap",
	"NotificationVolume",
	"TodoVolume",
	"DeviceVolume",
	"TimerVolume",
}

var flatImHintToNested = map[string]string{
	"WeChatMessageHintsEnabled":   "wechat",
	"WeComMessageHintsEnabled":    "wecom",
	"FeishuMessageHintsEnabled":   "feishu",
	"DingTalkMessageHintsEnabled": "dingtalk",
}

var systemStateHintSubKeys = []string{
	"CapsLockHintEnabled",
	"NumLockHintEnabled",
	"MicrophoneMuteHintEnabled",
	"TouchpadHintEnabled",
}

// CoreDefaultsMap returns a fresh deep copy of the canonical settings.json defaults.
func CoreDefaultsMap() map[string]any {
	out := make(map[string]any)
	_ = json.Unmarshal([]byte(coreDefaultsJSON), &out)
	return out
}

var musicCustomLayoutStylePairs = [][2]string{
	{"TransportTheme", "transportTheme"},
	{"ProgressBarStyle", "barStyle"},
	{"ProgressBarThumb", "thumbStyle"},
	{"ProgressBarThumbEnabled", "thumbEnabled"},
	{"ProgressBarThumbSpin", "thumbSpin"},
}

// IslandMaterialKeys lists the five island material keys covered by the normalization contract.
var IslandMaterialKeys = [...]string{
	"ClassicCapsuleMaterial",
	"IslandMaterial",
	"MiniMaterial",
	"MiniExpandedMaterial",
	"PopupMaterial",
}

func canonicalizeEnumToken(raw string) string {
	s := strings.ToLower(strings.TrimSpace(raw))
	return strings.NewReplacer("-", "", "_", "", " ", "").Replace(s)
}

// NormalizeMusicCardMode maps canonical or legacy MusicCardMode values to Split/LyricsOnly/PlayerOnly.
func NormalizeMusicCardMode(raw string) (string, bool) {
	switch canonicalizeEnumToken(raw) {
	case "split":
		return "Split", true
	case "lyricsonly", "lyrics":
		return "LyricsOnly", true
	case "playeronly", "player":
		return "PlayerOnly", true
	default:
		return "Split", false
	}
}

// NormalizeIslandMaterial maps canonical or legacy island material values to the five 6.0 materials.
func NormalizeIslandMaterial(raw string) (string, bool) {
	switch canonicalizeEnumToken(raw) {
	case "liquidglass", "glass", "lumen", "lightfield", "luminous", "luminousglass":
		return "LiquidGlass", true
	case "monetfrost", "mica", "micaalt":
		return "MonetFrost", true
	case "monetglass", "monetblur":
		return "MonetGlass", true
	case "colorcard":
		return "ColorCard", true
	case "soliddark", "solidlight", "obsidian", "smokedcrystal", "acrylic", "acrylicclassic":
		return "SolidDark", true
	default:
		return "LiquidGlass", false
	}
}

func normalizeTransportTheme(name string) string {
	switch name {
	case "Ripple":
		return "Reef"
	case "Glaze":
		return "Mist"
	case "Reef", "Sand", "Mist", "InkIsle", "Tide", "Whitespace", "Halo", "Layered":
		return name
	default:
		return "Layered"
	}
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
	case []string:
		cp := make([]any, len(x))
		for i, val := range x {
			cp[i] = val
		}
		return cp
	case [4]float64:
		return []any{x[0], x[1], x[2], x[3]}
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
		if depth == 0 {
			if v == nil && strings.HasSuffix(k, "SoundSource") {
				continue
			}
			if k == "CapsuleCornerRadius" && v == nil {
				continue
			}
			if k == "IslandModuleOrder" {
				if v == nil || jsonValueKind(v) == "array" {
					dst[k] = cloneJSONValue(v)
				}
				continue
			}
		}
		if existing, ok := dst[k]; ok {
			dstChild, dstIsMap := existing.(map[string]any)
			srcChild, srcIsMap := v.(map[string]any)
			if dstIsMap && srcIsMap {
				mergePartialSettingsDepth(dstChild, srcChild, depth+1)
				continue
			}
			if k == "Curve" && (v == nil || jsonValueKind(v) == "array") && (existing == nil || jsonValueKind(existing) == "array") {
				dst[k] = cloneJSONValue(v)
				continue
			}
			if jsonValueKind(existing) != jsonValueKind(v) {
				// Type mismatch against canonical default: keep existing default.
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
	case json.Number:
		if f, err := n.Float64(); err == nil && !math.IsNaN(f) && !math.IsInf(f, 0) {
			return f, true
		}
	}
	return 0, false
}

func clampToBound(target map[string]any, key string, b NumericBound) {
	f, ok := asFiniteFloat(target[key])
	if !ok {
		target[key] = b.Fallback
		return
	}
	target[key] = clamp(f, b.Min, b.Max)
}

func ensureSubMap(root map[string]any, key string) map[string]any {
	if sub, ok := root[key].(map[string]any); ok {
		return sub
	}
	sub := make(map[string]any)
	root[key] = sub
	return sub
}

// 旧配置可能只有文件路径。必须在原始输入中判断来源是否缺失，合并后已经填入默认的 Builtin。
func normalizeSoundSources(merged, input map[string]any) {
	for _, prefix := range []string{"Notification", "Todo", "Device", "Timer"} {
		key := prefix + "SoundSource"
		if source, _ := input[key].(string); source == "Builtin" || source == "Custom" {
			continue
		}
		merged[key] = "Builtin"
		if path, _ := merged[prefix+"SoundPath"].(string); path != "" {
			merged[key] = "Custom"
		}
	}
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
	if rawCurve, exists := merged["MotionCurve"]; exists {
		if rawCurve == nil || jsonValueKind(rawCurve) == "array" {
			motion["Curve"] = cloneJSONValue(rawCurve)
		}
		delete(merged, "MotionCurve")
	}
	if _, ok := motion["Lock"].(bool); !ok {
		motion["Lock"] = false
	}
	for _, key := range []string{"Radius", "Duration", "CollapseDuration", "Gap"} {
		clampToBound(motion, key, CanonicalMotionBounds[key])
	}
	for _, key := range []string{"Stiffness", "Damping", "Mass"} {
		clampToBound(spring, key, CanonicalSpringBounds[key])
	}

	// Clamp top-level canonical numeric fields using the shared bounds table.
	for _, key := range canonicalNumericBoundKeys {
		clampToBound(merged, key, CanonicalNumericBounds[key])
	}
	normalizeSoundSources(merged, in)
	if hd, ok := merged["HiddenDisplay"].(string); !ok || (hd != "None" && hd != "Strip") {
		merged["HiddenDisplay"] = "Strip"
	}
	if sm, ok := merged["IslandSizeMode"].(string); !ok || sm != "Classic" {
		merged["IslandSizeMode"] = "Classic"
	}
	if mode, ok := merged["MusicCardMode"].(string); ok {
		norm, _ := NormalizeMusicCardMode(mode)
		merged["MusicCardMode"] = norm
	} else {
		merged["MusicCardMode"] = "Split"
	}
	for _, key := range IslandMaterialKeys {
		if raw, ok := merged[key].(string); ok {
			norm, _ := NormalizeIslandMaterial(raw)
			merged[key] = norm
		} else {
			merged[key] = "LiquidGlass"
		}
	}
	if _, ok := merged["FileShelfAutoClearAfterDrag"].(bool); !ok {
		merged["FileShelfAutoClearAfterDrag"] = false
	}
	{
		b := CanonicalNumericBounds["CapsuleCornerRadius"]
		if r, ok := asFiniteFloat(merged["CapsuleCornerRadius"]); !ok || r <= 0 {
			merged["CapsuleCornerRadius"] = b.Fallback
		} else {
			merged["CapsuleCornerRadius"] = clamp(r, b.Min, b.Max)
		}
	}

	// Ensure DesktopWidgetSizes is always a map.
	if _, ok := merged["DesktopWidgetSizes"].(map[string]any); !ok {
		merged["DesktopWidgetSizes"] = map[string]any{}
	}

	// Ensure DesktopWidgetGlass is always normalized within canonical bounds.
	{
		g := ensureSubMap(merged, "DesktopWidgetGlass")
		mode, _ := g["backdropMode"].(string)
		if mode != "wallpaper" && mode != "live" {
			mode = "wallpaper"
		}
		g["backdropMode"] = mode
		clampGlass := func(key string, lo, hi, fb float64) {
			if v, ok := asFiniteFloat(g[key]); ok {
				g[key] = clamp(v, lo, hi)
			} else {
				g[key] = fb
			}
		}
		clampGlass("refraction", 0, 1, 0.65)
		clampGlass("dispersion", 0, 1, 0.35)
		clampGlass("blur", 0, 1, 0.55)
		clampGlass("saturation", 0, 2, 1.35)
		clampGlass("specularAngle", 0, 360, 135)
		clampGlass("tintStrength", 0, 1, 0.32)
		clampGlass("liveCaptureFps", 15, 60, 30)
		clampGlass("marginLeft", 0, 160, 16)
		clampGlass("marginTop", 0, 160, 16)
		clampGlass("marginRight", 0, 160, 16)
		clampGlass("marginBottom", 0, 160, 16)
		if _, ok := g["borderEnabled"].(bool); !ok {
			g["borderEnabled"] = true
		}
		if _, ok := g["pauseOnOccluded"].(bool); !ok {
			g["pauseOnOccluded"] = true
		}
		if cp, ok := g["cornerPreset"].(string); !ok || (cp != "small" && cp != "medium" && cp != "large") {
			g["cornerPreset"] = "medium"
		}
		if wt, ok := g["widgetTheme"].(string); !ok || (wt != "default" && wt != "macos") {
			g["widgetTheme"] = "default"
		}
		if _, ok := g["customFontFamily"].(string); !ok {
			g["customFontFamily"] = ""
		}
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

	// 2b. Floating <-> dragToSideDock / dockMode="Side" mutual exclusion (aligned with C++ Model::configure).
	floating, _ := merged["Floating"].(bool)
	dragSide, _ := merged["dragToSideDock"].(bool)
	if dockMode == "Side" {
		dragSide = true
		floating = false
	} else if floating && dragSide {
		dragSide = false
	}
	merged["Floating"] = floating
	merged["dragToSideDock"] = dragSide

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

	// 4. Bidirectional ImAggregator <-> *MessageHintsEnabled sync and numeric bounds normalization.
	imMap := ensureSubMap(merged, "ImAggregator")
	inImMap, _ := func() (map[string]any, bool) {
		if in == nil {
			return nil, false
		}
		m, ok := in["ImAggregator"].(map[string]any)
		return m, ok
	}()
	for flatKey, nestedKey := range flatImHintToNested {
		flatVal, flatOk := merged[flatKey].(bool)
		nestedVal, nestedOk := imMap[nestedKey].(bool)
		_, flatExplicit := in[flatKey]
		nestedExplicit := false
		if inImMap != nil {
			_, nestedExplicit = inImMap[nestedKey]
		}
		val := nestedVal
		switch {
		case nestedExplicit && nestedOk:
			val = nestedVal
		case flatExplicit && flatOk:
			val = flatVal
		case nestedOk:
			val = nestedVal
		case flatOk:
			val = flatVal
		}
		imMap[nestedKey] = val
		merged[flatKey] = val
	}
	imCfg := DefaultImAggregatorConfig()
	if v, ok := imMap["enabled"].(bool); ok {
		imCfg.Enabled = v
	}
	if v, ok := imMap["uiaReadBody"].(bool); ok {
		imCfg.UiaReadBody = v
	}
	if v, ok := imMap["wechat"].(bool); ok {
		imCfg.WeChat = v
	}
	if v, ok := imMap["qq"].(bool); ok {
		imCfg.QQ = v
	}
	if v, ok := imMap["discord"].(bool); ok {
		imCfg.Discord = v
	}
	if v, ok := imMap["telegram"].(bool); ok {
		imCfg.Telegram = v
	}
	if v, ok := imMap["dingtalk"].(bool); ok {
		imCfg.DingTalk = v
	}
	if v, ok := imMap["feishu"].(bool); ok {
		imCfg.Feishu = v
	}
	if v, ok := imMap["wecom"].(bool); ok {
		imCfg.WeCom = v
	}
	if f, ok := asFiniteFloat(imMap["dedupeWindowSeconds"]); ok {
		imCfg.DedupeWindowSeconds = int(math.Round(f))
	}
	if f, ok := asFiniteFloat(imMap["uiaTimeoutMs"]); ok {
		imCfg.UiaTimeoutMs = int(math.Round(f))
	}
	if f, ok := asFiniteFloat(imMap["uiaThrottleMs"]); ok {
		imCfg.UiaThrottleMs = int(math.Round(f))
	}
	if f, ok := asFiniteFloat(imMap["maxConversations"]); ok {
		imCfg.MaxConversations = int(math.Round(f))
	}
	imCfg.Normalize()
	imMap["enabled"] = imCfg.Enabled
	imMap["uiaReadBody"] = imCfg.UiaReadBody
	imMap["wechat"] = imCfg.WeChat
	imMap["qq"] = imCfg.QQ
	imMap["discord"] = imCfg.Discord
	imMap["telegram"] = imCfg.Telegram
	imMap["dingtalk"] = imCfg.DingTalk
	imMap["feishu"] = imCfg.Feishu
	imMap["wecom"] = imCfg.WeCom
	imMap["dedupeWindowSeconds"] = float64(imCfg.DedupeWindowSeconds)
	imMap["uiaTimeoutMs"] = float64(imCfg.UiaTimeoutMs)
	imMap["uiaThrottleMs"] = float64(imCfg.UiaThrottleMs)
	imMap["maxConversations"] = float64(imCfg.MaxConversations)

	return merged
}

// ApplyPartialSettingUpdate applies a single settings update (matching C++ Model::configure)
// with recursive deep-merge for nested objects and bidirectional alias synchronization.
func ApplyPartialSettingUpdate(settings map[string]any, key string, value any) map[string]any {
	return ApplyPartialSettingUpdateWithOptions(settings, key, value, false)
}

// ApplyPartialSettingUpdateWithOptions applies a single settings update with optional
// syncReducedMotion flag (matching C++ Model::configure for Animation).
func ApplyPartialSettingUpdateWithOptions(settings map[string]any, key string, value any, syncReducedMotion bool) map[string]any {
	next := NormalizeSyncedSettingsMap(settings)
	switch key {
	case "NotificationSoundPath", "TodoSoundPath", "DeviceSoundPath", "TimerSoundPath":
		if path, ok := value.(string); ok {
			next[key] = path
			delete(next, strings.TrimSuffix(key, "Path")+"Source")
		}
	case "ProgressBarThumbSelection":
		if shape, ok := value.(string); ok {
			layout := ensureSubMap(next, "MusicCustomLayout")
			enabled := shape != "None"
			if enabled {
				next["ProgressBarThumb"] = shape
				layout["thumbStyle"] = shape
			}
			next["ProgressBarThumbEnabled"] = enabled
			layout["thumbEnabled"] = enabled
		}
	case "taskbar", "sideDock", "idleFallback", "Motion", "DesktopWidgetSizes", "DesktopWidgetGlass",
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
			if key == "ImAggregator" {
				for flatKey, nestedKey := range flatImHintToNested {
					if b, ok := dst[nestedKey].(bool); ok {
						next[flatKey] = b
					}
				}
			}
			if key == "MusicCustomLayout" {
				if enabled, ok := dst["enabled"].(bool); ok && enabled {
					for _, pair := range musicCustomLayoutStylePairs {
						settingKey, memberKey := pair[0], pair[1]
						if memberVal, exists := dst[memberKey]; exists {
							if settingKey == "TransportTheme" {
								if s, ok := memberVal.(string); ok {
									next[settingKey] = normalizeTransportTheme(s)
								}
							} else {
								next[settingKey] = cloneJSONValue(memberVal)
							}
						}
					}
				}
			}
		}
	case "TransportTheme", "ProgressBarStyle", "ProgressBarThumb", "ProgressBarThumbEnabled", "ProgressBarThumbSpin":
		normVal := cloneJSONValue(value)
		if key == "TransportTheme" {
			if s, ok := normVal.(string); ok {
				normVal = normalizeTransportTheme(s)
			}
		}
		next[key] = normVal
		layout := ensureSubMap(next, "MusicCustomLayout")
		for _, pair := range musicCustomLayoutStylePairs {
			if pair[0] == key {
				layout[pair[1]] = cloneJSONValue(normVal)
				break
			}
		}
	case "MotionCurve":
		if value == nil || jsonValueKind(value) == "array" {
			ensureSubMap(next, "Motion")["Curve"] = cloneJSONValue(value)
		}
		delete(next, "MotionCurve")
	case "Animation":
		if b, ok := value.(bool); ok {
			next["Animation"] = b
			if syncReducedMotion {
				next["ReduceMotionEnabled"] = !b
			}
		}
	case "LocalFolders":
		if jsonValueKind(value) == "array" {
			next["LocalFolders"] = cloneJSONValue(value)
			next["LocalFoldersConfigured"] = true
		}
	case "MotionRadius", "MotionDuration", "MotionCollapseDuration", "MotionGap",
		"MotionLock", "SpringStiffness", "SpringDamping", "SpringMass":
		next[key] = cloneJSONValue(value)
	case "dockMode":
		if s, ok := value.(string); ok {
			next["dockMode"] = s
			next["TaskbarModeEnabled"] = (s == "Taskbar")
			if s == "Side" {
				next["dragToSideDock"] = true
				next["Floating"] = false
			}
		}
	case "dragToSideDock":
		if b, ok := value.(bool); ok {
			next["dragToSideDock"] = b
			if b {
				next["Floating"] = false
			} else if cur, _ := next["dockMode"].(string); cur == "Side" {
				next["dockMode"] = "Top"
			}
		}
	case "Floating":
		if b, ok := value.(bool); ok {
			next["Floating"] = b
			if b {
				next["dragToSideDock"] = false
				if cur, _ := next["dockMode"].(string); cur == "Side" {
					next["dockMode"] = "Top"
				}
			}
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
			next["TaskbarDockAlign"] = "Free"
			tb := ensureSubMap(next, "taskbar")
			tb["positionPct"] = clamped
			tb["alignMode"] = "Free"
		}
	case "SystemStateHintsEnabled":
		if b, ok := value.(bool); ok {
			next["SystemStateHintsEnabled"] = b
			for _, sub := range systemStateHintSubKeys {
				next[sub] = b
			}
		}
	case "WeChatMessageHintsEnabled", "WeComMessageHintsEnabled",
		"FeishuMessageHintsEnabled", "DingTalkMessageHintsEnabled":
		if b, ok := value.(bool); ok {
			next[key] = b
			ensureSubMap(next, "ImAggregator")[flatImHintToNested[key]] = b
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
	switch p.ThemeMode {
	case "System", "Light", "Dark":
		next["SettingsTheme"] = p.ThemeMode
	default:
		if p.Dark {
			next["SettingsTheme"] = "Dark"
		} else if cur, _ := next["SettingsTheme"].(string); cur == "Dark" {
			next["SettingsTheme"] = "Light"
		}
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
	prevFolders, _ := next["LocalFolders"].([]any)
	foldersChanged := len(prevFolders) != len(folders)
	if !foldersChanged {
		for i := range folders {
			if s, ok := prevFolders[i].(string); !ok || s != p.LocalFolders[i] {
				foldersChanged = true
				break
			}
		}
	}
	next["LocalFolders"] = folders
	if len(folders) > 0 || foldersChanged {
		next["LocalFoldersConfigured"] = true
	}
	return NormalizeSyncedSettingsMap(next)
}

// SyncSettingsToPreferences projects shared dual-store fields from a settings.json
// map back into Preferences (preferences.json) so both stores stay consistent.
func SyncSettingsToPreferences(settings map[string]any, base Preferences) Preferences {
	return projectPreferences(NormalizeSyncedSettingsMap(settings), base)
}

// MirrorAcknowledgedSetting projects just one IPC acknowledgement. A full state
// snapshot may predate other successful replies and must not be reapplied here.
func MirrorAcknowledgedSetting(key string, value any, base Preferences) (Preferences, bool) {
	return MirrorAcknowledgedSettingWithOptions(key, value, false, base)
}

// MirrorAcknowledgedSettingWithOptions projects one IPC acknowledgement, including
// Animation with syncReducedMotion mirroring to Preferences.ReducedMotion.
func MirrorAcknowledgedSettingWithOptions(key string, value any, syncReducedMotion bool, base Preferences) (Preferences, bool) {
	if key == "Animation" && syncReducedMotion {
		if b, ok := value.(bool); ok {
			p := base
			p.ReducedMotion = !b
			return p, true
		}
		return base, false
	}
	switch key {
	case "SettingsTheme", "ControlCenterMonetEnabled", "Translation", "WordHighlight",
		"OnlineSongInfo", "BrowserMediaEnabled", "OffsetMilliseconds", "ReduceMotionEnabled",
		"AlwaysOnTop", "TodoRemindersEnabled", "LocalFolders":
		return projectPreferences(map[string]any{key: value}, base), true
	}
	return base, false
}

func projectPreferences(s map[string]any, base Preferences) Preferences {
	p := base
	if theme, ok := s["SettingsTheme"].(string); ok {
		switch theme {
		case "Dark":
			p.ThemeMode = "Dark"
			p.Dark = true
		case "Light":
			p.ThemeMode = "Light"
			p.Dark = false
		case "System":
			p.ThemeMode = "System"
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
	if arr, ok := s["LocalFolders"].([]string); ok {
		p.LocalFolders = append([]string(nil), arr...)
	} else if arr, ok := s["LocalFolders"].([]any); ok {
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
// On State C (invalid UTF-8, truncated JSON, literal null, or non-object root),
// it marks the path corrupt via MarkCorrupt so subsequent writes cannot silently
// overwrite the user's file with defaults.
func LoadSettingsMap(dataDir string) (map[string]any, error) {
	path := filepath.Join(dataDir, "settings.json")
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		ClearCorrupt(path)
		return CoreDefaultsMap(), nil
	}
	if err != nil {
		reason := "设置文件读取失败，原文件已保留：" + err.Error()
		MarkCorrupt(path, reason)
		return nil, ErrPrefs(reason)
	}
	in := make(map[string]any)
	if _, err := UnmarshalJSONObject(raw, &in); err != nil {
		reason := "设置文件读取失败，原文件已保留：" + err.Error()
		MarkCorrupt(path, reason)
		return nil, ErrPrefs(reason)
	}
	ClearCorrupt(path)
	return NormalizeSyncedSettingsMap(in), nil
}

// Validate the current bytes too: another process may have changed the file
// after startup. Do not run migration/recovery during a write preflight.
func checkPreferencesBeforeSync(path string) error {
	if err := CheckWritable(path); err != nil {
		return err
	}
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return err
	}
	var p Preferences
	if len(raw) <= 1024*1024 {
		root, decodeErr := UnmarshalJSONObject(raw, &p)
		if decodeErr == nil && ((p.Schema >= 1 && p.Schema <= 3) || (p.Schema == 0 && hasValidPreferenceField(root))) {
			return nil
		}
	}
	reason := "偏好文件异常或版本不受支持，原文件已保留"
	MarkCorrupt(path, reason)
	return ErrPrefs(reason)
}

// SavePreferenceMirror updates preferences without writing native settings.
func SavePreferenceMirror(path string, p *Preferences) error {
	if err := checkPreferencesBeforeSync(path); err != nil {
		return err
	}
	return Save(path, p)
}

// SaveSyncedDualStore preflights both stores, then atomically replaces each file.
// The two separate renames are not a single filesystem transaction.
func SaveSyncedDualStore(dataDir string, p Preferences, settings map[string]any) error {
	settingsPath := filepath.Join(dataDir, "settings.json")
	prefsPath := filepath.Join(dataDir, "preferences.json")
	if err := CheckWritable(settingsPath); err != nil {
		return err
	}
	if err := checkPreferencesBeforeSync(prefsPath); err != nil {
		return err
	}
	if raw, err := os.ReadFile(settingsPath); err == nil {
		if _, uerr := UnmarshalJSONObject(raw, nil); uerr != nil {
			reason := "设置文件异常，原文件已保留：" + uerr.Error()
			MarkCorrupt(settingsPath, reason)
			return ErrPrefs(reason)
		}
	} else if !os.IsNotExist(err) {
		reason := "设置文件读取失败，原文件已保留：" + err.Error()
		MarkCorrupt(settingsPath, reason)
		return ErrPrefs(reason)
	}
	normalized := NormalizeSyncedSettingsMap(settings)
	syncedPrefs := SyncSettingsToPreferences(normalized, p)
	if err := atomicSave(settingsPath, normalized); err != nil {
		return err
	}
	return Save(prefsPath, &syncedPrefs)
}
