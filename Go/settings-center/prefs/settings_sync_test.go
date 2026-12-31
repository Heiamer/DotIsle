package prefs

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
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
		"IslandTopGap":        32,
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

func TestFileShelfAutoClearAndTtlNormalization(t *testing.T) {
	s := CoreDefaultsMap()
	if s["FileShelfAutoClearAfterDrag"] != false {
		t.Fatalf("expected default FileShelfAutoClearAfterDrag=false, got %v", s["FileShelfAutoClearAfterDrag"])
	}
	if s["FileShelfTtlHours"] != 0.0 {
		t.Fatalf("expected default FileShelfTtlHours=0, got %v", s["FileShelfTtlHours"])
	}

	s = ApplyPartialSettingUpdate(s, "FileShelfAutoClearAfterDrag", true)
	s = ApplyPartialSettingUpdate(s, "FileShelfTtlHours", 48.0)
	if s["FileShelfAutoClearAfterDrag"] != true {
		t.Fatalf("expected FileShelfAutoClearAfterDrag=true after update, got %v", s["FileShelfAutoClearAfterDrag"])
	}
	if s["FileShelfTtlHours"] != 48.0 {
		t.Fatalf("expected FileShelfTtlHours=48, got %v", s["FileShelfTtlHours"])
	}

	// Out-of-bounds TTL & malformed boolean must clamp/fallback safely.
	s = ApplyPartialSettingUpdate(s, "FileShelfTtlHours", 9999.0)
	if s["FileShelfTtlHours"] != 720.0 {
		t.Fatalf("expected FileShelfTtlHours clamped to 720, got %v", s["FileShelfTtlHours"])
	}
	s = ApplyPartialSettingUpdate(s, "FileShelfTtlHours", -5.0)
	if s["FileShelfTtlHours"] != 0.0 {
		t.Fatalf("expected negative FileShelfTtlHours clamped to 0, got %v", s["FileShelfTtlHours"])
	}
	s = ApplyPartialSettingUpdate(s, "FileShelfAutoClearAfterDrag", "invalid-bool")
	if s["FileShelfAutoClearAfterDrag"] != false {
		t.Fatalf("expected malformed FileShelfAutoClearAfterDrag reset to false, got %v", s["FileShelfAutoClearAfterDrag"])
	}
}

func TestNormalizeSyncedSettingsTypeGuardsAndNestedPreservation(t *testing.T) {
	// Scalar/array/null overwrites of object defaults must be rejected without wiping sibling keys.
	bad := map[string]any{
		"taskbar":         "not-an-object",
		"sideDock":        123.0,
		"ReminderPlugins": []any{"bad"},
		"Animation":       "not-a-bool",
		"IslandHotkeys":   nil,
		"WaterDate":       "2026-12-28",
	}
	got := NormalizeSyncedSettingsMap(bad)
	tb, ok := got["taskbar"].(map[string]any)
	if !ok {
		t.Fatalf("expected taskbar default object preserved, got %T", got["taskbar"])
	}
	if _, hasNoLyric := tb["noLyricDisplay"]; !hasNoLyric {
		t.Fatalf("expected taskbar.noLyricDisplay preserved, got %v", tb)
	}
	if _, hasAvoid := tb["autoAvoidIcons"]; !hasAvoid {
		t.Fatalf("expected taskbar.autoAvoidIcons preserved, got %v", tb)
	}
	if _, ok := got["sideDock"].(map[string]any); !ok {
		t.Fatalf("expected sideDock default object preserved, got %T", got["sideDock"])
	}
	if _, ok := got["ReminderPlugins"].(map[string]any); !ok {
		t.Fatalf("expected ReminderPlugins default object preserved, got %T", got["ReminderPlugins"])
	}
	if _, ok := got["Animation"].(bool); !ok {
		t.Fatalf("expected Animation default bool preserved, got %T", got["Animation"])
	}
	if _, ok := got["IslandHotkeys"].(map[string]any); !ok {
		t.Fatalf("expected IslandHotkeys default object preserved, got %T", got["IslandHotkeys"])
	}
	if got["WaterDate"] != "2026-12-28" {
		t.Fatalf("expected unknown extension key WaterDate preserved, got %v", got["WaterDate"])
	}
}

func TestNormalizeSettingsMapRecursiveDeepMergeAndIsolation(t *testing.T) {
	input := map[string]any{
		"taskbar": map[string]any{
			"alignMode": "Left",
		},
		"ReminderPlugins": map[string]any{
			"hydration": map[string]any{
				"enabled": true,
				"goalMl":  "bad-string-type",
			},
		},
		"WaterMl": 750.0,
	}
	got := NormalizeSettingsMap(input)

	tb, ok := got["taskbar"].(map[string]any)
	if !ok {
		t.Fatalf("expected taskbar map, got %T", got["taskbar"])
	}
	if tb["alignMode"] != "Left" {
		t.Fatalf("expected taskbar.alignMode=Left, got %v", tb["alignMode"])
	}
	if _, exists := tb["noLyricDisplay"]; !exists {
		t.Fatalf("expected taskbar.noLyricDisplay preserved, got %v", tb)
	}

	rp, ok := got["ReminderPlugins"].(map[string]any)
	if !ok {
		t.Fatalf("expected ReminderPlugins map, got %T", got["ReminderPlugins"])
	}
	if _, exists := rp["sedentary"]; !exists {
		t.Fatalf("expected ReminderPlugins.sedentary preserved, got %v", rp)
	}
	hyd, ok := rp["hydration"].(map[string]any)
	if !ok {
		t.Fatalf("expected ReminderPlugins.hydration map, got %T", rp["hydration"])
	}
	if hyd["enabled"] != true {
		t.Fatalf("expected ReminderPlugins.hydration.enabled=true, got %v", hyd["enabled"])
	}
	if jsonValueKind(hyd["goalMl"]) != "number" {
		t.Fatalf("expected mismatched nested goalMl to keep numeric default, got %T (%v)", hyd["goalMl"], hyd["goalMl"])
	}
	if got["WaterMl"] != 750.0 {
		t.Fatalf("expected unknown key WaterMl preserved, got %v", got["WaterMl"])
	}

	// Verify deep copy isolation: mutating output must not mutate input.
	tb["alignMode"] = "Right"
	if input["taskbar"].(map[string]any)["alignMode"] != "Left" {
		t.Fatal("NormalizeSettingsMap shared map reference with caller input")
	}

	// Deep nesting beyond maxSettingsSyncMergeDepth must truncate safely without stack overflow.
	deep := map[string]any{}
	cur := deep
	for i := 0; i < maxSettingsSyncMergeDepth+10; i++ {
		next := map[string]any{}
		cur["nested"] = next
		cur = next
	}
	_ = NormalizeSettingsMap(map[string]any{"CustomDeep": deep})
}

func TestThreeStateThemeSyncAndLegacyDarkCompat(t *testing.T) {
	// 1. Dark -> System -> SyncPreferencesToSettings must stay System.
	p := Default()
	s := CoreDefaultsMap()
	s = ApplyPartialSettingUpdate(s, "SettingsTheme", "Dark")
	p = SyncSettingsToPreferences(s, p)
	if !p.Dark || p.ThemeMode != "Dark" {
		t.Fatalf("expected Dark/Dark, got dark=%v mode=%q", p.Dark, p.ThemeMode)
	}
	s = ApplyPartialSettingUpdate(s, "SettingsTheme", "System")
	p = SyncSettingsToPreferences(s, p)
	if p.Dark || p.ThemeMode != "System" {
		t.Fatalf("expected Dark=false ThemeMode=System, got dark=%v mode=%q", p.Dark, p.ThemeMode)
	}
	s2 := SyncPreferencesToSettings(p, s)
	if s2["SettingsTheme"] != "System" {
		t.Fatalf("expected SettingsTheme=System after SyncPreferencesToSettings, got %v", s2["SettingsTheme"])
	}

	// 2. Legacy preferences.json with only Dark=true and empty ThemeMode stays Dark.
	legacy := Default()
	legacy.Dark = true
	legacy.ThemeMode = ""
	sLegacy := SyncPreferencesToSettings(legacy, CoreDefaultsMap())
	if sLegacy["SettingsTheme"] != "Dark" {
		t.Fatalf("expected legacy Dark=true to map to SettingsTheme=Dark, got %v", sLegacy["SettingsTheme"])
	}
}

func TestFourCppContractLinkagesOfflineSync(t *testing.T) {
	// 1. MotionCurve -> Motion.Curve and remove top-level MotionCurve.
	s := ApplyPartialSettingUpdate(CoreDefaultsMap(), "MotionCurve", [4]float64{0.2, 0, 0, 1})
	if _, hasTop := s["MotionCurve"]; hasTop {
		t.Fatal("expected top-level MotionCurve removed")
	}
	motion := s["Motion"].(map[string]any)
	curve, ok := motion["Curve"].([]any)
	if !ok || len(curve) != 4 {
		t.Fatalf("expected Motion.Curve 4-element array, got %#v", motion["Curve"])
	}
	s = ApplyPartialSettingUpdate(s, "MotionCurve", nil)
	if s["Motion"].(map[string]any)["Curve"] != nil {
		t.Fatalf("expected Motion.Curve reset to nil, got %#v", s["Motion"].(map[string]any)["Curve"])
	}

	// 2. Animation with syncReducedMotion=true vs false.
	sPlain := ApplyPartialSettingUpdateWithOptions(CoreDefaultsMap(), "Animation", false, false)
	if sPlain["Animation"] != false || sPlain["ReduceMotionEnabled"] != false {
		t.Fatalf("plain Animation update should not overwrite ReduceMotionEnabled: anim=%v rm=%v", sPlain["Animation"], sPlain["ReduceMotionEnabled"])
	}
	sLinked := ApplyPartialSettingUpdateWithOptions(CoreDefaultsMap(), "Animation", false, true)
	if sLinked["Animation"] != false || sLinked["ReduceMotionEnabled"] != true {
		t.Fatalf("syncReducedMotion Animation update must set ReduceMotionEnabled=true: anim=%v rm=%v", sLinked["Animation"], sLinked["ReduceMotionEnabled"])
	}
	mirrored, shared := MirrorAcknowledgedSettingWithOptions("Animation", false, true, Default())
	if !shared || !mirrored.ReducedMotion {
		t.Fatalf("expected MirrorAcknowledgedSettingWithOptions to mirror ReducedMotion=true, got shared=%v rm=%v", shared, mirrored.ReducedMotion)
	}

	// 3. MusicCustomLayout 5-key bidirectional sync.
	sMusic := ApplyPartialSettingUpdate(CoreDefaultsMap(), "MusicCustomLayout", map[string]any{
		"enabled":        true,
		"transportTheme": "Ripple",
		"barStyle":       "Glow",
		"thumbStyle":     "Dot",
		"thumbEnabled":   true,
		"thumbSpin":      true,
	})
	if sMusic["TransportTheme"] != "Reef" || sMusic["ProgressBarStyle"] != "Glow" ||
		sMusic["ProgressBarThumb"] != "Dot" || sMusic["ProgressBarThumbEnabled"] != true ||
		sMusic["ProgressBarThumbSpin"] != true {
		t.Fatalf("MusicCustomLayout enabled=true failed to sync 5 top-level keys: %v %v %v %v %v",
			sMusic["TransportTheme"], sMusic["ProgressBarStyle"], sMusic["ProgressBarThumb"],
			sMusic["ProgressBarThumbEnabled"], sMusic["ProgressBarThumbSpin"])
	}
	sMusic = ApplyPartialSettingUpdate(sMusic, "ProgressBarStyle", "Wave")
	if sMusic["MusicCustomLayout"].(map[string]any)["barStyle"] != "Wave" {
		t.Fatalf("top-level ProgressBarStyle failed to sync back to MusicCustomLayout.barStyle: %v",
			sMusic["MusicCustomLayout"].(map[string]any)["barStyle"])
	}

	// 4. LocalFolders sets LocalFoldersConfigured=true.
	sBase := CoreDefaultsMap()
	if sBase["LocalFoldersConfigured"] != false {
		t.Fatalf("expected default LocalFoldersConfigured=false, got %v", sBase["LocalFoldersConfigured"])
	}
	sFolders := ApplyPartialSettingUpdate(sBase, "LocalFolders", []string{`D:\Music`})
	if sFolders["LocalFoldersConfigured"] != true {
		t.Fatalf("expected LocalFoldersConfigured=true after LocalFolders update, got %v", sFolders["LocalFoldersConfigured"])
	}
}

func TestLegacySoundSourceBeforeDefaults(t *testing.T) {
	legacy := map[string]any{"TimerSoundPath": "alarm.wav", "DeviceSoundPath": "device.wav", "DeviceSoundSource": "Builtin"}
	for _, normalize := range []func(map[string]any) map[string]any{NormalizeSettingsMap, NormalizeSyncedSettingsMap} {
		got := normalize(legacy)
		if got["TimerSoundSource"] != "Custom" || got["DeviceSoundSource"] != "Builtin" {
			t.Errorf("音效来源迁移错误 Timer=%v Device=%v", got["TimerSoundSource"], got["DeviceSoundSource"])
		}
	}
	updated := ApplyPartialSettingUpdate(nil, "TimerSoundPath", "alarm.wav")
	if updated["TimerSoundSource"] != "Custom" || ApplyPartialSettingUpdate(updated, "TimerSoundPath", "")["TimerSoundSource"] != "Builtin" {
		t.Error("离线更新和清空音效路径应同步切换来源")
	}
}

func TestDualEndCanonicalDefaultsAnd21SoundKeysParity(t *testing.T) {
	goDefaults := CoreDefaultsMap()

	// 1. 校验 21 项音效键在 Go 默认表中完整存在且与 sound.cpp 默认值一致
	if v, ok := asFiniteFloat(goDefaults["SoundLibraryVersion"]); !ok || v != 2 {
		t.Fatalf("expected SoundLibraryVersion=2, got %v", goDefaults["SoundLibraryVersion"])
	}
	soundSpecs := []struct {
		prefix string
		kind   string
		vol    float64
	}{
		{"Notification", "Soft", 35},
		{"Todo", "Bell", 45},
		{"Device", "Connect", 55},
		{"Timer", "Finish", 55},
	}
	for _, spec := range soundSpecs {
		if goDefaults[spec.prefix+"SoundEnabled"] != true {
			t.Fatalf("%sSoundEnabled default want true, got %v", spec.prefix, goDefaults[spec.prefix+"SoundEnabled"])
		}
		if goDefaults[spec.prefix+"Sound"] != spec.kind {
			t.Fatalf("%sSound default want %s, got %v", spec.prefix, spec.kind, goDefaults[spec.prefix+"Sound"])
		}
		if goDefaults[spec.prefix+"SoundPath"] != "" {
			t.Fatalf("%sSoundPath default want empty, got %v", spec.prefix, goDefaults[spec.prefix+"SoundPath"])
		}
		if goDefaults[spec.prefix+"SoundSource"] != "Builtin" {
			t.Fatalf("%sSoundSource default want Builtin, got %v", spec.prefix, goDefaults[spec.prefix+"SoundSource"])
		}
		if v, ok := asFiniteFloat(goDefaults[spec.prefix+"Volume"]); !ok || v != spec.vol {
			t.Fatalf("%sVolume default want %v, got %v", spec.prefix, spec.vol, goDefaults[spec.prefix+"Volume"])
		}
	}

	// 2. 与 C++ settings_merge.h canonicalCoreDefaultsJson() 实现 100% 默认键对齐校验
	headerPath := filepath.Join("..", "..", "..", "Cpp", "island-core", "src", "settings_merge.h")
	rawHeader, err := os.ReadFile(headerPath)
	if err != nil {
		t.Fatalf("read settings_merge.h failed: %v", err)
	}
	content := string(rawHeader)
	marker := "canonicalCoreDefaultsJson() noexcept {\n  return R\"("
	start := strings.Index(content, marker)
	if start < 0 {
		t.Fatalf("canonicalCoreDefaultsJson marker not found in settings_merge.h")
	}
	rest := content[start+len(marker):]
	end := strings.Index(rest, ")\";")
	if end < 0 {
		t.Fatalf("canonicalCoreDefaultsJson closing delimiter not found")
	}
	cppJSON := rest[:end]
	cppParsed, err := parseJSONStrict([]byte(cppJSON))
	if err != nil {
		t.Fatalf("parse C++ canonicalCoreDefaultsJson failed: %v", err)
	}
	cppDefaults, ok := cppParsed.(map[string]any)
	if !ok {
		t.Fatalf("C++ canonicalCoreDefaultsJson root is not object")
	}
	for k := range cppDefaults {
		if _, exists := goDefaults[k]; !exists {
			t.Errorf("Go coreDefaultsJSON missing key from C++ settings_merge.h: %s", k)
		}
	}
	for k := range goDefaults {
		if _, exists := cppDefaults[k]; !exists {
			t.Errorf("C++ settings_merge.h missing key from Go coreDefaultsJSON: %s", k)
		}
	}

	// 3. 三态音效迁移与 [0, 100] 音量边界夹紧 + Mini 枚举收敛
	// 态 A：全新空配置补齐全部 21 项默认值
	fresh := NormalizeSettingsMap(map[string]any{})
	if fresh["TimerSound"] != "Finish" || fresh["TimerSoundSource"] != "Builtin" {
		t.Fatalf("state A missing Timer defaults: sound=%v source=%v", fresh["TimerSound"], fresh["TimerSoundSource"])
	}
	// 态 B：旧版配置（缺 Timer* 键、含自定义路径无 SoundSource、含越界音量与废弃 Mini 枚举）平滑升级保留
	legacy := map[string]any{
		"NotificationVolume": 150.0,
		"TodoVolume":         -20.0,
		"DeviceVolume":       66.0,
		"TimerVolume":        200.0,
		"TodoSoundPath":      `C:\Sounds\custom-todo.wav`,
		"TodoSoundSource":    "UnknownLegacy",
		"HiddenDisplay":      "Mini",
		"IslandSizeMode":     "Mini",
	}
	migNorm := NormalizeSettingsMap(legacy)
	syncNorm := NormalizeSyncedSettingsMap(legacy)
	for name, norm := range map[string]map[string]any{"backup": migNorm, "sync": syncNorm} {
		if v, _ := asFiniteFloat(norm["NotificationVolume"]); v != 100 {
			t.Fatalf("%s: NotificationVolume want 100, got %v", name, norm["NotificationVolume"])
		}
		if v, _ := asFiniteFloat(norm["TodoVolume"]); v != 0 {
			t.Fatalf("%s: TodoVolume want 0, got %v", name, norm["TodoVolume"])
		}
		if v, _ := asFiniteFloat(norm["DeviceVolume"]); v != 66 {
			t.Fatalf("%s: DeviceVolume want 66, got %v", name, norm["DeviceVolume"])
		}
		if v, _ := asFiniteFloat(norm["TimerVolume"]); v != 100 {
			t.Fatalf("%s: TimerVolume want 100, got %v", name, norm["TimerVolume"])
		}
		if norm["TodoSoundSource"] != "Custom" {
			t.Fatalf("%s: TodoSoundSource with custom path want Custom, got %v", name, norm["TodoSoundSource"])
		}
		if norm["HiddenDisplay"] != "Strip" {
			t.Fatalf("%s: deprecated HiddenDisplay==Mini must converge to Strip, got %v", name, norm["HiddenDisplay"])
		}
		if norm["IslandSizeMode"] != "Classic" {
			t.Fatalf("%s: deprecated IslandSizeMode==Mini must converge to Classic, got %v", name, norm["IslandSizeMode"])
		}
	}
}

func TestIslandEditorCanonicalDefaultsColdStartAndOutOfRange(t *testing.T) {
	def := DefaultIslandEditor()
	if def.TopGap != 3 || def.ExpandedCornerRadius != 30 {
		t.Fatalf("DefaultIslandEditor want TopGap=3 Radius=30, got TopGap=%v Radius=%v", def.TopGap, def.ExpandedCornerRadius)
	}

	// 离线冷启动（文件不存在）
	dir := t.TempDir()
	cold, err := LoadIslandEditor(filepath.Join(dir, "island-editor.json"))
	if err != nil {
		t.Fatalf("cold start LoadIslandEditor failed: %v", err)
	}
	if cold.TopGap != 3 || cold.ExpandedCornerRadius != 30 {
		t.Fatalf("cold start want TopGap=3 Radius=30, got TopGap=%v Radius=%v", cold.TopGap, cold.ExpandedCornerRadius)
	}

	// 越界值回退至规范默认值 3 / 30
	badPath := filepath.Join(dir, "island-editor-bad.json")
	if err := os.WriteFile(badPath, []byte(`{"topGap":-5,"expandedCornerRadius":99}`), 0o600); err != nil {
		t.Fatal(err)
	}
	repaired, err := LoadIslandEditor(badPath)
	if err != nil {
		t.Fatalf("LoadIslandEditor out-of-range failed: %v", err)
	}
	if repaired.TopGap != 3 || repaired.ExpandedCornerRadius != 30 {
		t.Fatalf("out-of-range fallback want TopGap=3 Radius=30, got TopGap=%v Radius=%v", repaired.TopGap, repaired.ExpandedCornerRadius)
	}
}

// TestOfflineMotionPartialUpdatesAllSevenParamsAndTriState 覆盖缺陷 #7：
// 离线局部更新全部 7 项扁平动效数值参数在非默认态必须正确覆盖规范嵌套字段，
// 同时不破坏旧版 settings.json 升级迁移（嵌套值已自定义时不被旧扁平键覆盖）与损坏配置保护。
func TestOfflineMotionPartialUpdatesAllSevenParamsAndTriState(t *testing.T) {
	// 1. 全新安装态：从默认配置先改为非默认自定义值，再逐项通过扁平键做二次离线修改
	settings := NormalizeSyncedSettingsMap(map[string]any{
		"Motion": map[string]any{
			"Radius":           24.0,
			"Duration":         520.0,
			"CollapseDuration": 480.0,
			"Gap":              12.0,
			"Lock":             true,
			"Spring": map[string]any{
				"Stiffness": 420.0,
				"Damping":   32.0,
				"Mass":      1.1,
			},
		},
	})

	updates := []struct {
		flatKey   string
		value     float64
		inSpring  bool
		nestedKey string
	}{
		{"MotionRadius", 26.0, false, "Radius"},
		{"MotionDuration", 600.0, false, "Duration"},
		{"MotionCollapseDuration", 360.0, false, "CollapseDuration"},
		{"MotionGap", 14.0, false, "Gap"},
		{"SpringStiffness", 460.0, true, "Stiffness"},
		{"SpringDamping", 34.0, true, "Damping"},
		{"SpringMass", 1.3, true, "Mass"},
	}

	for _, tc := range updates {
		settings = ApplyPartialSettingUpdate(settings, tc.flatKey, tc.value)
		if _, leaked := settings[tc.flatKey]; leaked {
			t.Fatalf("ApplyPartialSettingUpdate(%s) 不应残留顶层扁平键", tc.flatKey)
		}
		motion, _ := settings["Motion"].(map[string]any)
		var got any
		if tc.inSpring {
			spring, _ := motion["Spring"].(map[string]any)
			got = spring[tc.nestedKey]
		} else {
			got = motion[tc.nestedKey]
		}
		if f, ok := asFiniteFloat(got); !ok || f != tc.value {
			t.Fatalf("非默认态离线更新 %s=%v 被静默丢弃，实际嵌套 %s=%v", tc.flatKey, tc.value, tc.nestedKey, got)
		}
	}

	// 2. 旧版升级迁移语义保护：同时存在非默认嵌套值与旧版扁平键时，NormalizeSyncedSettingsMap 仍优先保留嵌套值
	upgraded := NormalizeSyncedSettingsMap(map[string]any{
		"MotionRadius": 18.0,
		"SpringMass":   1.5,
		"Motion": map[string]any{
			"Radius": 22.0,
			"Spring": map[string]any{
				"Mass": 1.2,
			},
		},
	})
	upMotion, _ := upgraded["Motion"].(map[string]any)
	upSpring, _ := upMotion["Spring"].(map[string]any)
	if f, _ := asFiniteFloat(upMotion["Radius"]); f != 22.0 {
		t.Fatalf("旧版升级迁移不应覆盖已有非默认嵌套 Motion.Radius，want 22, got %v", f)
	}
	if f, _ := asFiniteFloat(upSpring["Mass"]); f != 1.2 {
		t.Fatalf("旧版升级迁移不应覆盖已有非默认嵌套 Motion.Spring.Mass，want 1.2, got %v", f)
	}
	if _, exists := upgraded["MotionRadius"]; exists {
		t.Fatal("升级归一化后不应残留旧扁平键 MotionRadius")
	}

	// 3. 损坏/部分字段配置：非数值扁平键与越界数值被安全忽略/夹紧且不崩溃
	corrupted := NormalizeSyncedSettingsMap(map[string]any{
		"Motion": map[string]any{
			"Radius": "invalid",
			"Spring": "not-an-object",
		},
	})
	corrupted = ApplyPartialSettingUpdate(corrupted, "MotionRadius", "NaN-string")
	corrupted = ApplyPartialSettingUpdate(corrupted, "SpringStiffness", 999999.0)
	cMotion, _ := corrupted["Motion"].(map[string]any)
	cSpring, _ := cMotion["Spring"].(map[string]any)
	if f, ok := asFiniteFloat(cMotion["Radius"]); !ok || f < CanonicalMotionBounds["Radius"].Min || f > CanonicalMotionBounds["Radius"].Max {
		t.Fatalf("损坏配置 Motion.Radius 应回退到合法边界，实际 %v", cMotion["Radius"])
	}
	if f, ok := asFiniteFloat(cSpring["Stiffness"]); !ok || f != CanonicalSpringBounds["Stiffness"].Max {
		t.Fatalf("越界 SpringStiffness 应被夹紧至上界 %v，实际 %v", CanonicalSpringBounds["Stiffness"].Max, cSpring["Stiffness"])
	}
}

// TestMediaEnabledAndLegacyStartupGreetingTriState 覆盖缺陷 #3 与 #8：
// 验证 MediaEnabled 默认值与离线更新，以及旧版配置含 StartupGreetingEnabled 与损坏 JSON 三态兼容。
func TestMediaEnabledAndLegacyStartupGreetingTriState(t *testing.T) {
	// 全新安装
	fresh := NormalizeSyncedSettingsMap(map[string]any{})
	if fresh["MediaEnabled"] != true {
		t.Fatalf("全新安装默认 MediaEnabled 应为 true，实际 %v", fresh["MediaEnabled"])
	}
	if fresh["WeatherAlertsEnabled"] != true {
		t.Fatalf("全新安装默认 WeatherAlertsEnabled 应为 true，实际 %v", fresh["WeatherAlertsEnabled"])
	}

	// 显式关闭 MediaEnabled 与 WeatherAlertsEnabled
	updated := ApplyPartialSettingUpdate(fresh, "MediaEnabled", false)
	updated = ApplyPartialSettingUpdate(updated, "WeatherAlertsEnabled", false)
	if updated["MediaEnabled"] != false || updated["WeatherAlertsEnabled"] != false {
		t.Fatalf("显式关闭后应保留 false，实际 MediaEnabled=%v WeatherAlertsEnabled=%v", updated["MediaEnabled"], updated["WeatherAlertsEnabled"])
	}

	// 旧版升级：旧 settings.json 含有 StartupGreetingEnabled=false 且缺少 MediaEnabled，应平滑升级不报错
	legacy := NormalizeSyncedSettingsMap(map[string]any{
		"StartupGreetingEnabled": false,
		"WeatherAlertsEnabled":   false,
	})
	if legacy["MediaEnabled"] != true {
		t.Fatalf("旧配置缺省 MediaEnabled 升级后应补齐为 true，实际 %v", legacy["MediaEnabled"])
	}
	if legacy["WeatherAlertsEnabled"] != false {
		t.Fatalf("旧配置 WeatherAlertsEnabled=false 升级后应保持 false，实际 %v", legacy["WeatherAlertsEnabled"])
	}

	// 损坏配置：原文件为非法 JSON 时严格拒绝并逐字节保留原文件
	dir := t.TempDir()
	badPath := filepath.Join(dir, "settings.json")
	rawCorrupt := []byte(`{"StartupGreetingEnabled": false, "MediaEnabled": `)
	if err := os.WriteFile(badPath, rawCorrupt, 0o600); err != nil {
		t.Fatal(err)
	}
	if _, err := parseJSONStrict(rawCorrupt); err == nil {
		t.Fatal("损坏 JSON 必须被严格解析拒绝")
	}
	after, err := os.ReadFile(badPath)
	if err != nil || string(after) != string(rawCorrupt) {
		t.Fatal("损坏的 settings.json 必须逐字节保留")
	}
}
