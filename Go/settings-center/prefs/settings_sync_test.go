package prefs

import (
	"encoding/json"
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
	s = ApplyPartialSettingUpdate(s, "TaskbarPosition", 42.0)
	tb := s["taskbar"].(map[string]any)
	if tb["alignMode"] != "Left" || tb["positionPct"] != 42.0 {
		t.Fatalf("flat taskbar aliases did not sync to nested taskbar: %#v", tb)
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
