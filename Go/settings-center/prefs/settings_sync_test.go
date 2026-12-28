package prefs

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

func TestPartialNestedTaskbarNoLyricDisplayPreservesSiblings(t *testing.T) {
	s := CoreDefaultsMap()
	updated := ApplyPartialSettingUpdate(s, "taskbar", map[string]any{
		"noLyricDisplay": map[string]any{
			"searching":         "Artist",
			"hideSearchingHint": true,
		},
	})

	tb, ok := updated["taskbar"].(map[string]any)
	if !ok {
		t.Fatalf("expected taskbar object")
	}
	if tb["alignMode"] != "Auto" {
		t.Fatalf("expected taskbar.alignMode preserved as Auto, got %v", tb["alignMode"])
	}
	nld, ok := tb["noLyricDisplay"].(map[string]any)
	if !ok {
		t.Fatalf("expected taskbar.noLyricDisplay object")
	}
	if nld["searching"] != "Artist" {
		t.Fatalf("expected searching=Artist, got %v", nld["searching"])
	}
	if nld["hideSearchingHint"] != true {
		t.Fatalf("expected hideSearchingHint=true, got %v", nld["hideSearchingHint"])
	}
	if nld["instrumental"] != "Title" || nld["notFound"] != "Title" {
		t.Fatalf("sibling noLyricDisplay keys were overwritten: %#v", nld)
	}
}

func TestMergePartialSettingsTypeGuardRejectsNullAndWrongTypes(t *testing.T) {
	dst := CoreDefaultsMap()
	MergePartialSettingsObject(dst, map[string]any{
		"taskbar":            nil,
		"Motion":             "corrupted-string",
		"DesktopWidgetGlass": 12345.0,
		"sideDock":           []any{"wrong", "array"},
		"Animation":          nil,
		"CompactWidth":       "not-a-number",
		"SelectedSources":    map[string]any{"bad": true},
	})

	if _, ok := dst["taskbar"].(map[string]any); !ok {
		t.Fatalf("expected taskbar nested object preserved against null, got %#v", dst["taskbar"])
	}
	if _, ok := dst["Motion"].(map[string]any); !ok {
		t.Fatalf("expected Motion nested object preserved against string, got %#v", dst["Motion"])
	}
	if _, ok := dst["DesktopWidgetGlass"].(map[string]any); !ok {
		t.Fatalf("expected DesktopWidgetGlass nested object preserved against number, got %#v", dst["DesktopWidgetGlass"])
	}
	if _, ok := dst["sideDock"].(map[string]any); !ok {
		t.Fatalf("expected sideDock nested object preserved against array, got %#v", dst["sideDock"])
	}
	if b, ok := dst["Animation"].(bool); !ok || !b {
		t.Fatalf("expected Animation bool preserved against null, got %#v", dst["Animation"])
	}
	if w, ok := dst["CompactWidth"].(float64); !ok || w != 260 {
		t.Fatalf("expected CompactWidth preserved against string, got %#v", dst["CompactWidth"])
	}
	if _, ok := dst["SelectedSources"].([]any); !ok {
		t.Fatalf("expected SelectedSources array preserved against map, got %#v", dst["SelectedSources"])
	}

	// 嵌套子对象内出现 null 或错类型，也必须保留默认嵌套对象与同级字段
	MergePartialSettingsObject(dst, map[string]any{
		"taskbar": map[string]any{
			"noLyricDisplay": nil,
			"alignMode":      999.0,
		},
		"Motion": map[string]any{
			"Spring": "not-an-object",
			"Radius": 36,
		},
	})
	tb := dst["taskbar"].(map[string]any)
	nld, ok := tb["noLyricDisplay"].(map[string]any)
	if !ok || nld["searching"] != "Title" {
		t.Fatalf("expected taskbar.noLyricDisplay preserved against nested null, got %#v", tb["noLyricDisplay"])
	}
	if tb["alignMode"] != "Auto" {
		t.Fatalf("expected taskbar.alignMode preserved against number, got %#v", tb["alignMode"])
	}
	motion := dst["Motion"].(map[string]any)
	if _, ok := motion["Spring"].(map[string]any); !ok {
		t.Fatalf("expected Motion.Spring preserved against string, got %#v", motion["Spring"])
	}
	if r, ok := asFiniteFloat(motion["Radius"]); !ok || r != 36 {
		t.Fatalf("expected valid numeric update Motion.Radius=36 to apply, got %#v", motion["Radius"])
	}

	// IslandModuleOrder 默认为 null，允许设置为数组，也允许显式重置回 null
	MergePartialSettingsObject(dst, map[string]any{
		"IslandModuleOrder": []any{"music", "devices", "verification", "focus", "quota"},
	})
	if _, ok := dst["IslandModuleOrder"].([]any); !ok {
		t.Fatalf("expected IslandModuleOrder array to apply over default null, got %#v", dst["IslandModuleOrder"])
	}
	MergePartialSettingsObject(dst, map[string]any{
		"IslandModuleOrder": nil,
	})
	if dst["IslandModuleOrder"] != nil {
		t.Fatalf("expected IslandModuleOrder to reset back to nil, got %#v", dst["IslandModuleOrder"])
	}
}

func TestMotionLockAndFlatAliasesMigrateAndDeduplicate(t *testing.T) {
	s := CoreDefaultsMap()
	s = ApplyPartialSettingUpdate(s, "MotionRadius", 26.0)
	s = ApplyPartialSettingUpdate(s, "MotionDuration", 510.0)
	s = ApplyPartialSettingUpdate(s, "MotionCollapseDuration", 430.0)
	s = ApplyPartialSettingUpdate(s, "MotionGap", 10.0)
	s = ApplyPartialSettingUpdate(s, "MotionLock", true)
	s = ApplyPartialSettingUpdate(s, "SpringStiffness", 410.0)
	s = ApplyPartialSettingUpdate(s, "SpringDamping", 30.0)
	s = ApplyPartialSettingUpdate(s, "SpringMass", 0.9)

	for _, flatKey := range []string{
		"MotionRadius", "MotionDuration", "MotionCollapseDuration", "MotionGap",
		"MotionLock", "SpringStiffness", "SpringDamping", "SpringMass",
	} {
		if _, exists := s[flatKey]; exists {
			t.Fatalf("flat alias %q should be removed after migration", flatKey)
		}
	}

	motion := s["Motion"].(map[string]any)
	if motion["Radius"] != 26.0 || motion["Duration"] != 510.0 ||
		motion["CollapseDuration"] != 430.0 || motion["Gap"] != 10.0 ||
		motion["Lock"] != true {
		t.Fatalf("unexpected Motion object: %#v", motion)
	}
	spring := motion["Spring"].(map[string]any)
	if spring["Stiffness"] != 410.0 || spring["Damping"] != 30.0 || spring["Mass"] != 0.9 {
		t.Fatalf("unexpected Motion.Spring object: %#v", spring)
	}
}

func TestBidirectionalDockAndTaskbarAliases(t *testing.T) {
	s := CoreDefaultsMap()
	s = ApplyPartialSettingUpdate(s, "dockMode", "Taskbar")
	if s["TaskbarModeEnabled"] != true {
		t.Fatalf("dockMode=Taskbar must set TaskbarModeEnabled=true")
	}

	s = ApplyPartialSettingUpdate(s, "TaskbarDockAlign", "Left")
	tbAlign := s["taskbar"].(map[string]any)
	if tbAlign["alignMode"] != "Left" || s["TaskbarDockAlign"] != "Left" {
		t.Fatalf("TaskbarDockAlign did not sync to nested taskbar: %#v", tbAlign)
	}
	s = ApplyPartialSettingUpdate(s, "TaskbarPosition", 42.0)
	tb := s["taskbar"].(map[string]any)
	if tb["positionPct"] != 42.0 || s["TaskbarPosition"] != 42.0 {
		t.Fatalf("flat TaskbarPosition did not sync to nested taskbar: %#v", tb)
	}
	if s["TaskbarDockAlign"] != "Free" || tb["alignMode"] != "Free" {
		t.Fatalf("TaskbarPosition must force TaskbarDockAlign and taskbar.alignMode to Free: flat=%v nested=%v", s["TaskbarDockAlign"], tb["alignMode"])
	}

	s = ApplyPartialSettingUpdate(s, "taskbar", map[string]any{
		"alignMode":   "Right",
		"positionPct": 68.0,
	})
	if s["TaskbarDockAlign"] != "Right" || s["TaskbarPosition"] != 68.0 {
		t.Fatalf("nested taskbar updates did not sync to flat aliases: align=%v pos=%v", s["TaskbarDockAlign"], s["TaskbarPosition"])
	}

	s = ApplyPartialSettingUpdate(s, "TaskbarModeEnabled", false)
	if s["dockMode"] != "Top" {
		t.Fatalf("TaskbarModeEnabled=false must reset dockMode from Taskbar to Top, got %v", s["dockMode"])
	}
}

func TestDualStoreRoundTripAndReloadConsistency(t *testing.T) {
	dir := t.TempDir()
	basePrefs := Default()
	settings := CoreDefaultsMap()

	// Apply updates spanning all 25 drifted key categories
	settings = ApplyPartialSettingUpdate(settings, "SettingsTheme", "Dark")
	settings = ApplyPartialSettingUpdate(settings, "ControlCenterMonetEnabled", false)
	settings = ApplyPartialSettingUpdate(settings, "Translation", false)
	settings = ApplyPartialSettingUpdate(settings, "WordHighlight", false)
	settings = ApplyPartialSettingUpdate(settings, "OnlineSongInfo", false)
	settings = ApplyPartialSettingUpdate(settings, "BrowserMediaEnabled", true)
	settings = ApplyPartialSettingUpdate(settings, "OffsetMilliseconds", 250.0)
	settings = ApplyPartialSettingUpdate(settings, "ReduceMotionEnabled", true)
	settings = ApplyPartialSettingUpdate(settings, "AlwaysOnTop", false)
	settings = ApplyPartialSettingUpdate(settings, "TodoRemindersEnabled", false)
	settings = ApplyPartialSettingUpdate(settings, "LocalFolders", []any{"C:\\Music", "D:\\Tracks"})
	settings = ApplyPartialSettingUpdate(settings, "DesktopWidgetSizes", map[string]any{"w1": "2x2"})
	settings = ApplyPartialSettingUpdate(settings, "MotionLock", true)
	settings = ApplyPartialSettingUpdate(settings, "sideDock", map[string]any{"edge": "Right", "yRatio": 0.6})
	settings = ApplyPartialSettingUpdate(settings, "taskbar", map[string]any{
		"alignMode":      "Left",
		"positionPct":    30.0,
		"noLyricDisplay": map[string]any{"customText": "DotIsle"},
	})

	if err := SaveSyncedDualStore(dir, basePrefs, settings); err != nil {
		t.Fatalf("SaveSyncedDualStore failed: %v", err)
	}

	reloadedSettings, err := LoadSettingsMap(dir)
	if err != nil {
		t.Fatalf("LoadSettingsMap failed: %v", err)
	}
	reloadedPrefs, err := Load(filepath.Join(dir, "preferences.json"))
	if err != nil {
		t.Fatalf("Load preferences failed: %v", err)
	}

	if !reloadedPrefs.Dark || reloadedPrefs.Monet || reloadedPrefs.Translation ||
		reloadedPrefs.WordHighlight || reloadedPrefs.Online || !reloadedPrefs.IncludeBrowser ||
		reloadedPrefs.OffsetMs != 250 || !reloadedPrefs.ReducedMotion ||
		reloadedPrefs.AlwaysOnTop || reloadedPrefs.ReminderSound ||
		len(reloadedPrefs.LocalFolders) != 2 {
		t.Fatalf("dual-store preferences drift detected: %+v", reloadedPrefs)
	}

	// Idempotent second normalization
	reNormalized := NormalizeSyncedSettingsMap(reloadedSettings)
	b1, _ := json.Marshal(reloadedSettings)
	b2, _ := json.Marshal(reNormalized)
	if string(b1) != string(b2) {
		t.Fatalf("settings reload is not idempotent:\n%s\nvs\n%s", string(b1), string(b2))
	}

	// Projecting preferences back into settings keeps shared fields aligned
	projected := SyncPreferencesToSettings(reloadedPrefs, CoreDefaultsMap())
	if projected["SettingsTheme"] != "Dark" || projected["OffsetMilliseconds"] != 250.0 ||
		projected["BrowserMediaEnabled"] != true || projected["ReduceMotionEnabled"] != true {
		t.Fatalf("SyncPreferencesToSettings drift: %#v", projected)
	}
}

func TestExplicitZeroAndAutoSurviveAliasSync(t *testing.T) {
	s := NormalizeSyncedSettingsMap(map[string]any{
		"TaskbarPosition":  0.0,
		"taskbar":          map[string]any{"positionPct": 42.0, "alignMode": "Left"},
		"TaskbarDockAlign": "Auto",
	})
	if s["TaskbarPosition"] != 0.0 {
		t.Fatalf("explicit TaskbarPosition=0 was clobbered: %v", s["TaskbarPosition"])
	}
	tb := s["taskbar"].(map[string]any)
	if tb["positionPct"] != 0.0 {
		t.Fatalf("nested positionPct should follow explicit 0, got %v", tb["positionPct"])
	}
	if s["TaskbarDockAlign"] != "Auto" || tb["alignMode"] != "Auto" {
		t.Fatalf("explicit TaskbarDockAlign=Auto was clobbered: flat=%v nested=%v", s["TaskbarDockAlign"], tb["alignMode"])
	}
}

func TestMotionMigrationDoesNotOverrideNestedAndClampsLikeCpp(t *testing.T) {
	s := NormalizeSyncedSettingsMap(map[string]any{
		"MotionDuration": 100.0,
		"Motion": map[string]any{
			"Duration":         510.0,
			"CollapseDuration": 90.0,
			"Spring":           map[string]any{"Stiffness": 50.0, "Damping": 4.0, "Mass": 0.1},
		},
	})
	motion := s["Motion"].(map[string]any)
	if motion["Duration"] != 510.0 {
		t.Fatalf("nested Duration should win over flat alias, got %v", motion["Duration"])
	}
	if motion["CollapseDuration"] != 150.0 {
		t.Fatalf("CollapseDuration should clamp to 150, got %v", motion["CollapseDuration"])
	}
	spring := motion["Spring"].(map[string]any)
	if spring["Stiffness"] != 100.0 || spring["Damping"] != 10.0 || spring["Mass"] != 0.3 {
		t.Fatalf("spring clamps drifted from C++: %#v", spring)
	}
}

func sha256HexBytes(b []byte) string {
	sum := sha256.Sum256(b)
	return hex.EncodeToString(sum[:])
}

func TestLoadSettingsMapStateABCAndSha256Immutability(t *testing.T) {
	// State A: missing settings.json returns canonical defaults and allows save.
	dirA := t.TempDir()
	gotA, err := LoadSettingsMap(dirA)
	if err != nil {
		t.Fatalf("State A LoadSettingsMap failed: %v", err)
	}
	if gotA["CompactWidth"] != 260.0 || gotA["FontSize"] != 14.0 {
		t.Fatalf("State A defaults mismatch: CompactWidth=%v FontSize=%v", gotA["CompactWidth"], gotA["FontSize"])
	}
	if IsCorrupt(filepath.Join(dirA, "settings.json")) {
		t.Fatal("State A must not mark settings.json corrupt")
	}
	if err := SaveSyncedDualStore(dirA, Default(), gotA); err != nil {
		t.Fatalf("State A SaveSyncedDualStore failed: %v", err)
	}

	// State B: legacy config with UTF-8 BOM + flat MotionRadius + unknown user key upgrades cleanly.
	dirB := t.TempDir()
	legacyRaw := append([]byte{0xEF, 0xBB, 0xBF}, []byte(`{"SettingsTheme":"Dark","CompactWidth":312,"MotionRadius":22,"WaterMl":750}`)...)
	if err := os.WriteFile(filepath.Join(dirB, "settings.json"), legacyRaw, 0o600); err != nil {
		t.Fatal(err)
	}
	gotB, err := LoadSettingsMap(dirB)
	if err != nil {
		t.Fatalf("State B LoadSettingsMap failed: %v", err)
	}
	if gotB["SettingsTheme"] != "Dark" || gotB["CompactWidth"] != 312.0 || gotB["WaterMl"] != 750.0 {
		t.Fatalf("State B lost legacy fields: theme=%v width=%v water=%v", gotB["SettingsTheme"], gotB["CompactWidth"], gotB["WaterMl"])
	}
	if _, hasFlat := gotB["MotionRadius"]; hasFlat {
		t.Fatal("State B should migrate and remove legacy flat MotionRadius")
	}
	if gotB["Motion"].(map[string]any)["Radius"] != 22.0 {
		t.Fatalf("State B Motion.Radius mismatch: %v", gotB["Motion"].(map[string]any)["Radius"])
	}

	// State C: corrupt JSON / literal null / non-object / invalid UTF-8 must mark corrupt,
	// block SaveSyncedDualStore, and keep exact SHA-256 bytes immutable.
	stateCCases := []struct {
		name string
		raw  []byte
	}{
		{"truncated_json", []byte(`{"SettingsTheme":"Dark","CompactWidth":320`)},
		{"literal_null", []byte("null")},
		{"bom_literal_null", append([]byte{0xEF, 0xBB, 0xBF}, []byte("null")...)},
		{"array_root", []byte(`[1,2,3]`)},
		{"invalid_utf8", []byte("{\"SettingsTheme\":\"\xff\xfe\"}")},
	}
	for _, tc := range stateCCases {
		t.Run(tc.name, func(t *testing.T) {
			dirC := t.TempDir()
			settingsPath := filepath.Join(dirC, "settings.json")
			if err := os.WriteFile(settingsPath, tc.raw, 0o600); err != nil {
				t.Fatal(err)
			}
			beforeHash := sha256HexBytes(tc.raw)

			if _, err := LoadSettingsMap(dirC); err == nil {
				t.Fatalf("State C (%s): LoadSettingsMap must fail", tc.name)
			}
			if !IsCorrupt(settingsPath) {
				t.Fatalf("State C (%s): expected MarkCorrupt to guard settings.json", tc.name)
			}
			if err := CheckWritable(settingsPath); err == nil {
				t.Fatalf("State C (%s): CheckWritable must refuse write", tc.name)
			}
			if err := SaveSyncedDualStore(dirC, Default(), CoreDefaultsMap()); err == nil {
				t.Fatalf("State C (%s): SaveSyncedDualStore must refuse overwriting corrupt settings.json", tc.name)
			}

			afterRaw, err := os.ReadFile(settingsPath)
			if err != nil {
				t.Fatal(err)
			}
			if afterHash := sha256HexBytes(afterRaw); afterHash != beforeHash {
				t.Fatalf("State C (%s): settings.json SHA-256 mutated! before=%s after=%s", tc.name, beforeHash, afterHash)
			}
		})
	}
}

func TestCanonicalNumericBoundsClampingParity(t *testing.T) {
	lowInput := map[string]any{
		"CompactWidth":        100.0,
		"AutoCompactMaxWidth": 100.0,
		"FontSize":            4.0,
		"IslandOpacity":       5.0,
		"TopFraction":         -0.5,
		"CenterX":             0.0,
		"TaskbarWidth":        100.0,
		"IslandTopGap":        -3.0,
		"CapsuleCornerRadius": 2.0,
	}
	lowNorm := NormalizeSyncedSettingsMap(lowInput)
	lowMig := NormalizeSettingsMap(lowInput)
	expectLow := map[string]float64{
		"CompactWidth":        180,
		"AutoCompactMaxWidth": 260,
		"FontSize":            10,
		"IslandOpacity":       20,
		"TopFraction":         0,
		"CenterX":             0.05,
		"TaskbarWidth":        220,
		"IslandTopGap":        0,
		"CapsuleCornerRadius": 8,
	}
	for k, want := range expectLow {
		gotSync, ok1 := asFiniteFloat(lowNorm[k])
		gotMig, ok2 := asFiniteFloat(lowMig[k])
		if !ok1 || !ok2 || gotSync != want || gotMig != want {
			t.Fatalf("low clamp mismatch for %s: sync=%v mig=%v want=%v", k, lowNorm[k], lowMig[k], want)
		}
	}

	highInput := map[string]any{
		"CompactWidth":        999.0,
		"AutoCompactMaxWidth": 999.0,
		"FontSize":            99.0,
		"IslandOpacity":       250.0,
		"TopFraction":         1.5,
		"CenterX":             1.5,
		"TaskbarWidth":        999.0,
		"IslandTopGap":        99.0,
		"CapsuleCornerRadius": 99.0,
	}
	highNorm := NormalizeSyncedSettingsMap(highInput)
	highMig := NormalizeSettingsMap(highInput)
	expectHigh := map[string]float64{
		"CompactWidth":        420,
		"AutoCompactMaxWidth": 600,
		"FontSize":            28,
		"IslandOpacity":       100,
		"TopFraction":         0.95,
		"CenterX":             0.95,
		"TaskbarWidth":        640,
		"IslandTopGap":        24,
		"CapsuleCornerRadius": 32,
	}
	for k, want := range expectHigh {
		gotSync, ok1 := asFiniteFloat(highNorm[k])
		gotMig, ok2 := asFiniteFloat(highMig[k])
		if !ok1 || !ok2 || gotSync != want || gotMig != want {
			t.Fatalf("high clamp mismatch for %s: sync=%v mig=%v want=%v", k, highNorm[k], highMig[k], want)
		}
	}
}

func TestLinkageRulesParityWithCppModelConfigure(t *testing.T) {
	// 1. Floating <-> dragToSideDock / dockMode="Side" mutual exclusion
	s := CoreDefaultsMap()
	s = ApplyPartialSettingUpdate(s, "dockMode", "Side")
	if s["dragToSideDock"] != true || s["Floating"] != false {
		t.Fatalf("dockMode=Side must set dragToSideDock=true, Floating=false; got drag=%v float=%v", s["dragToSideDock"], s["Floating"])
	}
	s = ApplyPartialSettingUpdate(s, "Floating", true)
	if s["Floating"] != true || s["dragToSideDock"] != false || s["dockMode"] != "Top" {
		t.Fatalf("Floating=true must disable dragToSideDock and exit Side dock; got float=%v drag=%v dock=%v", s["Floating"], s["dragToSideDock"], s["dockMode"])
	}
	s = ApplyPartialSettingUpdate(s, "dragToSideDock", true)
	if s["dragToSideDock"] != true || s["Floating"] != false {
		t.Fatalf("dragToSideDock=true must disable Floating; got drag=%v float=%v", s["dragToSideDock"], s["Floating"])
	}
	s = ApplyPartialSettingUpdate(s, "dockMode", "Side")
	s = ApplyPartialSettingUpdate(s, "dragToSideDock", false)
	if s["dockMode"] != "Top" {
		t.Fatalf("dragToSideDock=false while dockMode=Side must reset dockMode to Top; got %v", s["dockMode"])
	}

	// 2. SystemStateHintsEnabled cascade vs single sub-key update
	s = ApplyPartialSettingUpdate(s, "SystemStateHintsEnabled", false)
	for _, sub := range systemStateHintSubKeys {
		if s[sub] != false {
			t.Fatalf("SystemStateHintsEnabled=false must cascade to %s, got %v", sub, s[sub])
		}
	}
	s = ApplyPartialSettingUpdate(s, "CapsLockHintEnabled", true)
	if s["CapsLockHintEnabled"] != true || s["NumLockHintEnabled"] != false {
		t.Fatalf("single sub-key update must only change itself: caps=%v num=%v", s["CapsLockHintEnabled"], s["NumLockHintEnabled"])
	}

	// 3. ImAggregator <-> flat *MessageHintsEnabled bidirectional sync + bounds clamping
	s = ApplyPartialSettingUpdate(s, "WeChatMessageHintsEnabled", true)
	if s["ImAggregator"].(map[string]any)["wechat"] != true {
		t.Fatalf("flat WeChatMessageHintsEnabled=true must sync to ImAggregator.wechat")
	}
	s = ApplyPartialSettingUpdate(s, "ImAggregator", map[string]any{
		"wechat":              false,
		"wecom":               false,
		"dedupeWindowSeconds": 999.0,
		"maxConversations":    1.0,
	})
	im := s["ImAggregator"].(map[string]any)
	if s["WeChatMessageHintsEnabled"] != false || s["WeComMessageHintsEnabled"] != false {
		t.Fatalf("ImAggregator patch must sync back to flat *MessageHintsEnabled: wechat=%v wecom=%v", s["WeChatMessageHintsEnabled"], s["WeComMessageHintsEnabled"])
	}
	if im["dedupeWindowSeconds"] != 120.0 || im["maxConversations"] != 4.0 {
		t.Fatalf("ImAggregator numeric bounds not clamped: dedupe=%v maxConv=%v", im["dedupeWindowSeconds"], im["maxConversations"])
	}
}

func TestDualStoreRejectsExternalPreferenceDamageBeforeEitherWrite(t *testing.T) {
	dir := t.TempDir()
	if err := SaveSyncedDualStore(dir, Default(), CoreDefaultsMap()); err != nil {
		t.Fatal(err)
	}
	path := filepath.Join(dir, "settings.json")
	before, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	pref := filepath.Join(dir, "preferences.json")
	if err := os.WriteFile(pref, []byte("null"), 0600); err != nil {
		t.Fatal(err)
	}
	next := ApplyPartialSettingUpdate(CoreDefaultsMap(), "CompactWidth", 320.0)
	if err := SaveSyncedDualStore(dir, Default(), next); err == nil {
		t.Fatal("accepted corrupt preferences")
	}
	for name, want := range map[string]string{path: string(before), pref: "null"} {
		if got, err := os.ReadFile(name); err != nil || string(got) != want {
			t.Fatalf("overwrote %s: %v", name, err)
		}
	}
}
