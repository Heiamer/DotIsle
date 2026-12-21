package ui

import (
	"bytes"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func TestShell60CaptionButtonsOmitMaximize(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.Find("maximize"); ok {
		t.Fatal("Shell60 captionButtons60 must not render dead maximize button")
	}
	if _, ok := tt.Find("minimize"); !ok {
		t.Fatal("Shell60 captionButtons60 must render minimize button")
	}
	if _, ok := tt.Find("close"); !ok {
		t.Fatal("Shell60 captionButtons60 must render close button")
	}
}

func TestShell60IslandModulesNativeTogglesOnlyAndCleanToast(t *testing.T) {
	// Verify native toggle allowlist helper directly.
	for _, key := range []string{"devices", "verification", "quota"} {
		if !islandModuleHasNativeToggle60(key) {
			t.Fatalf("expected %q to have a native-backed toggle", key)
		}
	}
	for _, key := range []string{"music", "focus"} {
		if islandModuleHasNativeToggle60(key) {
			t.Fatalf("core module %q must not expose a placebo toggle", key)
		}
	}

	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["aiQuota"] = map[string]any{
		"settings": map[string]any{"enabled": false, "fiveHour": float64(20), "weekly": float64(10), "relayCurrency": "USD"},
	}
	a.ensureIslandDraft60()

	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	// All 5 modules must remain draggable for IslandModuleOrder reordering.
	for _, key := range []string{"music", "devices", "verification", "focus", "quota"} {
		label := islandModuleLabels60[key][0]
		if _, ok := tt.Find("拖动调整" + label + "顺序"); !ok {
			t.Fatalf("missing drag handle for module %q", key)
		}
	}

	// Only native-backed modules expose switches.
	for _, key := range []string{"devices", "verification", "quota"} {
		label := islandModuleLabels60[key][0]
		if _, ok := tt.Find(label); !ok {
			t.Fatalf("missing visibility toggle for native-backed module %q (%s)", key, label)
		}
	}
	for _, key := range []string{"music", "focus"} {
		label := islandModuleLabels60[key][0]
		if _, ok := tt.Find(label); ok {
			t.Fatalf("core module %q (%s) must not expose an interactive visibility switch", key, label)
		}
	}
	if !tt.HasText("核心常驻") {
		t.Fatal("core modules music/focus must show a clear status badge")
	}

	// Reordering preserves all 5 keys and dispatches exact IPC keys without legacy local-only toast.
	a.moveIslandModule60(0, 2)
	if len(a.islandDraft.order) != 5 {
		t.Fatalf("expected 5 modules in IslandModuleOrder, got %v", a.islandDraft.order)
	}
	sent := map[string]any{}
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "update" {
			payload := value.(map[string]any)
			sent[payload["key"].(string)] = payload["value"]
		}
		return map[string]any{"success": true}, nil
	}
	a.applyIsland60()
	order, ok := sent["IslandModuleOrder"].([]string)
	if !ok || !slices.Equal(order, a.islandDraft.order) {
		t.Fatalf("IslandModuleOrder IPC = %#v, want %v", sent["IslandModuleOrder"], a.islandDraft.order)
	}
	if strings.Contains(a.toast, "音乐和专注可见性保存在控制中心") {
		t.Fatalf("applyIsland60 toast still contains misleading local-only suffix: %q", a.toast)
	}
	if a.toast != "原生设置已应用" {
		t.Fatalf("applyIsland60 toast = %q, want %q", a.toast, "原生设置已应用")
	}

	// Fire-and-forget onCommand path must also omit the misleading suffix.
	a.onRequest = nil
	a.onCommand = func(string, any) {}
	a.applyIsland60()
	if strings.Contains(a.toast, "音乐和专注可见性保存在控制中心") {
		t.Fatalf("preview toast still contains misleading suffix: %q", a.toast)
	}
}

func TestShell60HidesWallpaperAndFontScopeChips(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true

	// Appearance tab (tab 0): custom wallpaper uploader must be hidden in Shell60.
	a.Page = PageSettings
	a.SettingsTab = 0
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	if tt.HasText("自定义图片背景") {
		t.Fatal("Shell60 System Settings must not display custom wallpaper card")
	}
	if _, ok := tt.Find("更换背景图片"); ok {
		t.Fatal("Shell60 System Settings must not expose wallpaper picker button")
	}

	// Window/appearance tab (tab 4): FontScope chips must be removed while IslandFontFamily picker remains.
	a.SettingsTab = 4
	tt.Frame()
	for _, forbidden := range []string{"字体作用范围", "仅灵动岛", "仅控制中心", "两者"} {
		if tt.HasText(forbidden) {
			t.Fatalf("unbacked FontScope UI text %q must not be rendered", forbidden)
		}
	}
	if !tt.HasText("灵动岛字体") {
		t.Fatal("expected IslandFontFamily card label '灵动岛字体'")
	}
	if _, ok := tt.Find("选择字体"); !ok {
		t.Fatal("expected working IslandFontFamily font picker button '选择字体'")
	}
}

func TestShell60HighContrastPreferenceORAndOpaquePalette(t *testing.T) {
	p := prefs.Default()
	settings := map[string]any{"DynamicColorHighContrast": false}
	state := map[string]any{}

	// BuildPalette ORs OS HighContrast even when settings["DynamicColorHighContrast"] is false.
	pal := BuildPalette(&p, settings, state, true)
	if !pal.HighContrast {
		t.Fatal("BuildPalette must OR osHighContrast=true into pal.HighContrast")
	}
	tok := theme60(&pal)
	wantLightHC := themes.HighContrastTokens60(false)
	if tok.spec != wantLightHC {
		t.Fatalf("theme60 light high contrast spec mismatch: got %+v, want %+v", tok.spec, wantLightHC)
	}
	if tok.spec.HasSurfaceShadow || tok.spec.HasSelectedShadow {
		t.Fatal("high contrast theme60 must disable shadows")
	}

	// Dark High Contrast via theme60.
	palDark := BuildPalette(&p, map[string]any{"SettingsTheme": "Dark", "DynamicColorHighContrast": false}, state, true)
	if !palDark.HighContrast || !palDark.Dark {
		t.Fatalf("expected Dark+HighContrast palette, got %+v", palDark)
	}
	tokDark := theme60(&palDark)
	wantDarkHC := themes.HighContrastTokens60(true)
	if tokDark.spec != wantDarkHC {
		t.Fatalf("theme60 dark high contrast spec mismatch: got %+v, want %+v", tokDark.spec, wantDarkHC)
	}

	// Live view60 must pick up c.Preferences().HighContrast without restarting.
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageOverview60
	a.settings()["DynamicColorHighContrast"] = false
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, HighContrast: false})
	tt.Frame()
	if a.Palette.HighContrast {
		t.Fatal("expected HighContrast=false when both setting and OS preference are false")
	}
	tt.SetPreferences(ui.Preferences{ReduceMotion: true, HighContrast: true})
	tt.Frame()
	if !a.Palette.HighContrast {
		t.Fatal("view60 must OR c.Preferences().HighContrast into a.Palette.HighContrast")
	}
	if tt.Image().RGBAAt(10, 10).A != 255 {
		t.Fatal("Shell60 HighContrast canvas must be opaque")
	}
}

func TestShell60PreferencesThreeStateCompatibility(t *testing.T) {
	// 1. Clean install: absent preferences.json yields valid defaults without error.
	cleanPath := filepath.Join(t.TempDir(), "preferences.json")
	cleanPrefs, err := prefs.Load(cleanPath)
	if err != nil {
		t.Fatalf("clean load failed: %v", err)
	}
	if cleanPrefs.Schema != 3 || len(cleanPrefs.Backgrounds) != 6 {
		t.Fatalf("unexpected clean defaults: %+v", cleanPrefs)
	}

	// 2. Upgrade: legacy preferences.json with FontScope and Backgrounds deserializes cleanly.
	upgradePath := filepath.Join(t.TempDir(), "preferences.json")
	legacyJSON := `{
  "schema": 3,
  "dark": true,
  "fontScope": "Island",
  "backgrounds": [
    {"path": "C:/wallpapers/legacy.png", "enabled": true, "opacity": 0.65, "brightness": 1.1, "blur": 12, "mode": "Contain"}
  ]
}`
	if err := os.WriteFile(upgradePath, []byte(legacyJSON), 0o600); err != nil {
		t.Fatal(err)
	}
	upgraded, err := prefs.Load(upgradePath)
	if err != nil {
		t.Fatalf("upgrade load with legacy FontScope & Backgrounds failed: %v", err)
	}
	if !upgraded.Dark || upgraded.FontScope != "Island" || upgraded.Backgrounds[0].Path != "C:/wallpapers/legacy.png" || upgraded.Backgrounds[0].Mode != "Contain" {
		t.Fatalf("upgrade load lost legacy fields: %+v", upgraded)
	}

	// 3. Corrupt config: malformed JSON returns error, falls back to defaults, and preserves original bytes.
	corruptPath := filepath.Join(t.TempDir(), "preferences.json")
	corruptBytes := []byte("{invalid-json-payload")
	if err := os.WriteFile(corruptPath, corruptBytes, 0o600); err != nil {
		t.Fatal(err)
	}
	fallback, err := prefs.Load(corruptPath)
	if err == nil {
		t.Fatal("corrupt preferences.json must return an error")
	}
	if fallback.Schema != 3 {
		t.Fatalf("corrupt fallback schema = %d, want 3", fallback.Schema)
	}
	afterBytes, readErr := os.ReadFile(corruptPath)
	if readErr != nil {
		t.Fatal(readErr)
	}
	if !bytes.Equal(afterBytes, corruptBytes) {
		t.Fatalf("corrupt preferences.json was modified: got %q, want %q", afterBytes, corruptBytes)
	}
}
