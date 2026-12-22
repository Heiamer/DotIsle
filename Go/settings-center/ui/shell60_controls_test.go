package ui

import (
	"bytes"
	"math"
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func contrastLinearChannel(c uint8) float64 {
	s := float64(c) / 255.0
	if s <= 0.04045 {
		return s / 12.92
	}
	return math.Pow((s+0.055)/1.055, 2.4)
}

func contrastRelativeLuminance(rgb uint32) float64 {
	r := uint8((rgb >> 16) & 0xFF)
	g := uint8((rgb >> 8) & 0xFF)
	b := uint8(rgb & 0xFF)
	return 0.2126*contrastLinearChannel(r) + 0.7152*contrastLinearChannel(g) + 0.0722*contrastLinearChannel(b)
}

func contrastRatioRGB(fg, bg uint32) float64 {
	l1 := contrastRelativeLuminance(fg)
	l2 := contrastRelativeLuminance(bg)
	if l1 < l2 {
		l1, l2 = l2, l1
	}
	return (l1 + 0.05) / (l2 + 0.05)
}

// TestView60ActiveHeaderOmitsMaximize exercises the real view60 entry point across
// active desktop pages and the Settings overlay to verify no dead maximize button exists.
func TestView60ActiveHeaderOmitsMaximize(t *testing.T) {
	pages := []struct {
		name string
		page int
	}{
		{"PageIsland60", PageIsland60},
		{"PageOverview60", PageOverview60},
		{"PageFocus60", PageFocus60},
	}
	for _, tc := range pages {
		t.Run(tc.name, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.Page = tc.page
			a.State["pendingPage"] = ""
			tt := ui.NewTester(a.view60, 1220, 760)
			tt.SetPreferences(ui.Preferences{ReduceMotion: true})
			tt.Frame()

			if _, ok := tt.AccessByRole(ui.RoleButton, "minimize"); !ok {
				t.Fatalf("%s: view60 header missing minimize button", tc.name)
			}
			if _, ok := tt.AccessByRole(ui.RoleButton, "close"); !ok {
				t.Fatalf("%s: view60 header missing close button", tc.name)
			}
			if _, ok := tt.AccessByRole(ui.RoleButton, "maximize"); ok {
				t.Fatalf("%s: view60 active header must not expose dead maximize button", tc.name)
			}
		})
	}

	t.Run("PageSettings", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageIsland60
		a.State["pendingPage"] = ""
		a.openSettings(TabRoot)
		tt := ui.NewTester(a.view60, 1220, 760)
		tt.SetPreferences(ui.Preferences{ReduceMotion: true})
		tt.Frame()

		if _, ok := tt.AccessByRole(ui.RoleButton, "关闭设置"); !ok {
			t.Fatal("settings header missing 关闭设置 button")
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "minimize"); !ok {
			t.Fatal("settings header missing minimize button")
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "close"); !ok {
			t.Fatal("settings header missing close button")
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "maximize"); ok {
			t.Fatal("settings header must not expose dead maximize button")
		}
	})
}

// TestView60IslandPageOmitsCoreModulePlaceboToggles exercises the real view60 -> island20Page
// -> islandModulesGroup20 path to ensure music/focus have no placebo toggles while native
// modules keep working toggles and all modules keep drag handles.
func TestView60IslandPageOmitsCoreModulePlaceboToggles(t *testing.T) {
	a := applyTestApp60(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.view60, 1220, 1200)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	for _, label := range []string{"音乐与歌词", "专注与喝水提醒"} {
		if _, ok := tt.AccessByRole(ui.RoleButton, label); ok {
			t.Errorf("view60 PageIsland60 must not expose placebo toggle button %q", label)
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "拖动调整"+label+"顺序"); !ok {
			t.Errorf("view60 PageIsland60 missing drag handle for core module %q", label)
		}
	}
	if !tt.HasText("核心常驻") {
		t.Fatal("view60 PageIsland60 missing '核心常驻' status badge for core modules")
	}

	var devToggle ui.AccessInfo
	for _, label := range []string{"设备连接与电量", "验证码与消息", "AI 额度监控（可选扩展）"} {
		info, ok := tt.AccessByRole(ui.RoleButton, label)
		if !ok {
			t.Errorf("view60 PageIsland60 missing native-backed module toggle %q", label)
			continue
		}
		if label == "设备连接与电量" {
			devToggle = info
		}
	}

	// Verify clicking a real native-backed toggle updates the island draft.
	// Use the RoleButton bounds because label60 renders a non-interactive Text node with the same text.
	if devToggle.Bounds.W <= 0 || devToggle.Bounds.H <= 0 {
		t.Fatalf("devices toggle has non-visible bounds: %+v", devToggle.Bounds)
	}
	before := a.islandDraft.modules["devices"]
	tt.ClickAt(devToggle.Bounds.X+devToggle.Bounds.W/2, devToggle.Bounds.Y+devToggle.Bounds.H/2)
	tt.Frame()
	if a.islandDraft.modules["devices"] == before {
		t.Fatalf("clicking devices toggle did not flip draft state (remained %v)", before)
	}
	if !a.islandDraft.dirty {
		t.Fatal("clicking devices toggle did not mark islandDraft dirty")
	}
}

// TestRenderedControlsContrast60 verifies WCAG 2.2 contrast for the actual foreground/background
// pairs rendered by active Shell 6.0 controls across Light, Dark, HC Light, and HC Dark themes.
func TestRenderedControlsContrast60(t *testing.T) {
	modes := []struct {
		name      string
		dark      bool
		hc        bool
		minText   float64
		minVisual float64
	}{
		{"Light", false, false, 4.5, 3.0},
		{"Dark", true, false, 4.5, 3.0},
		{"HighContrastLight", false, true, 7.0, 4.5},
		{"HighContrastDark", true, true, 7.0, 4.5},
	}

	for _, mode := range modes {
		t.Run(mode.name, func(t *testing.T) {
			p := prefs.Default()
			p.Dark = mode.dark
			pal := BuildPaletteWithPreferences(&p, map[string]any{"DynamicColorHighContrast": false}, map[string]any{}, ui.Preferences{
				HighContrast: mode.hc,
				ReduceMotion: true,
			})
			tok := theme60(&pal)

			checks := []struct {
				name string
				fg   uint32
				bg   uint32
				min  float64
			}{
				// coui20.go brand badge, island20.go play button, focus_todos60.go check icon, chip60 filled
				{"onBlue_on_blue_icons_and_buttons", tok.onBlue, tok.blue, mode.minText},
				// island60.go slider60 knob dot inside blue fill
				{"slider60_knob_on_blue", tok.onBlue, tok.blue, mode.minVisual},
				// shell60.go toggle60 thumb on active and inactive tracks
				{"toggle60_thumb_on", toggleThumbColor60(&tok, true), tok.blue, mode.minVisual},
				{"toggle60_thumb_off", toggleThumbColor60(&tok, false), tok.switchOff, mode.minVisual},
				// coui20.go & settings_panel.go search capsule text/icon on t.inset
				{"search_text_on_inset", tok.text, tok.inset, mode.minText},
				{"search_icon_on_inset", tok.secondary, tok.inset, mode.minText},
			}
			for _, chk := range checks {
				ratio := contrastRatioRGB(chk.fg, chk.bg)
				if ratio < chk.min {
					t.Errorf("%s %s (#%06X on #%06X): contrast %.2f:1 < %.1f:1",
						mode.name, chk.name, chk.fg, chk.bg, ratio, chk.min)
				}
			}

			// Guard specifically against the dark-mode 2.30:1 white-on-blue regression.
			if mode.dark && !mode.hc {
				if whiteOnBlue := contrastRatioRGB(0xFFFFFF, tok.blue); whiteOnBlue >= 3.0 {
					t.Fatalf("expected hardcoded white on dark blue (#%06X) to be < 3.0:1, got %.2f:1", tok.blue, whiteOnBlue)
				}
			}
		})
	}

	// Render real view60 frames in Dark and HighContrast Dark with active media and completed todo
	// to verify no runtime panics or duplicate keys in active controls.
	for _, hc := range []bool{false, true} {
		a := newTestApp(t)
		a.Shell60 = true
		a.Prefs.Dark = true
		a.Page = PageIsland60
		a.State["pendingPage"] = ""
		a.State["title"] = "Night Drive"
		a.State["artist"] = "DotIsle"
		a.State["playing"] = true
		a.State["todos"] = []any{
			map[string]any{"id": "todo-done-1", "title": "已完成待办", "completed": true},
		}
		tt := ui.NewTester(a.view60, 1220, 760)
		tt.SetPreferences(ui.Preferences{HighContrast: hc, ReduceMotion: true})
		tt.Frame()
		a.Page = PageFocus60
		tt.Frame()
	}
}

func TestCaptionButtons60OmitsMaximize(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	tok := theme60(&a.Palette)
	tt := ui.NewTester(func(c *ui.Context) {
		a.captionButtons60(c, &tok, 1220)
	}, 1220, 64)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.AccessByRole(ui.RoleButton, "minimize"); !ok {
		t.Fatal("captionButtons60 missing minimize button")
	}
	if _, ok := tt.AccessByRole(ui.RoleButton, "close"); !ok {
		t.Fatal("captionButtons60 missing close button")
	}
	if _, ok := tt.AccessByRole(ui.RoleButton, "maximize"); ok {
		t.Fatal("captionButtons60 must not expose dead maximize button on fixed-size window")
	}
}

func TestIslandModules60NativeToggleMapping(t *testing.T) {
	for _, key := range []string{"devices", "verification", "quota"} {
		if !islandModuleHasNativeToggle60(key) {
			t.Errorf("islandModuleHasNativeToggle60(%q) = false, want true", key)
		}
	}
	for _, key := range []string{"music", "focus"} {
		if islandModuleHasNativeToggle60(key) {
			t.Errorf("islandModuleHasNativeToggle60(%q) = true, want false", key)
		}
	}

	a := applyTestApp60(t)
	tok := theme60(&a.Palette)
	tt := ui.NewTester(func(c *ui.Context) {
		a.islandModules60(c, &tok, 0, 0, 440, 380)
	}, 460, 400)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	// Native-backed modules must render working toggles.
	for _, label := range []string{"设备连接与电量", "验证码与消息", "AI 额度监控（可选扩展）"} {
		if _, ok := tt.AccessByRole(ui.RoleButton, label); !ok {
			t.Errorf("missing native-backed module toggle %q", label)
		}
	}
	// Core modules (music, focus) must not render placebo toggles, while retaining drag handles and status badge.
	for _, label := range []string{"音乐与歌词", "专注与喝水提醒"} {
		if _, ok := tt.AccessByRole(ui.RoleButton, label); ok {
			t.Errorf("core module %q must not expose placebo toggle button", label)
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "拖动调整"+label+"顺序"); !ok {
			t.Errorf("core module %q missing drag handle for IslandModuleOrder", label)
		}
	}
	if !tt.HasText("核心常驻") {
		t.Fatal("core modules missing clear status badge '核心常驻'")
	}
}

func TestShell60HidesWallpaperAndFontScopeControls(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	// 1. Custom wallpaper section must return immediately without rendering controls.
	var bgEndY float32
	ttBg := ui.NewTester(func(c *ui.Context) {
		bgEndY = a.backgroundSettingsBody(c, &a.Palette, 0, 20, 680)
	}, 720, 600)
	ttBg.SetPreferences(ui.Preferences{ReduceMotion: true})
	ttBg.Frame()
	if bgEndY != 20 {
		t.Fatalf("backgroundSettingsBody in Shell60 returned y=%v, want unchanged 20", bgEndY)
	}
	if ttBg.HasText("自定义图片背景") {
		t.Fatal("Shell60 must hide unbacked custom wallpaper section")
	}
	if _, ok := ttBg.Find("更换背景图片"); ok {
		t.Fatal("Shell60 must not render wallpaper picker button")
	}

	// 2. Window settings must omit FontScope chips while keeping working IslandFontFamily picker.
	ttWin := ui.NewTester(func(c *ui.Context) {
		a.windowBody(c, &a.Palette, 0, 0, 680)
	}, 720, 1800)
	ttWin.SetPreferences(ui.Preferences{ReduceMotion: true})
	ttWin.Frame()
	if ttWin.HasText("字体作用范围") {
		t.Fatal("Shell60 must not render dead FontScope heading")
	}
	for _, chip := range []string{"字体范围仅灵动岛", "字体范围仅控制中心", "字体范围两者"} {
		if _, ok := ttWin.Find(chip); ok {
			t.Errorf("Shell60 must not render dead FontScope chip %q", chip)
		}
	}
	if !ttWin.HasText("灵动岛字体") {
		t.Fatal("Shell60 must clearly label IslandFontFamily card as '灵动岛字体'")
	}
	if _, ok := ttWin.Find("选择字体"); !ok {
		t.Fatal("Shell60 must preserve working IslandFontFamily font picker button")
	}
}

func TestHighContrastWiringAndOpaqueTokens60(t *testing.T) {
	for _, dark := range []bool{false, true} {
		p := prefs.Default()
		p.Dark = dark
		settings := map[string]any{"DynamicColorHighContrast": false}
		state := map[string]any{}

		// OS HighContrast alone must activate HighContrast even when setting is false.
		pal := BuildPaletteWithPreferences(&p, settings, state, ui.Preferences{HighContrast: true})
		if !pal.HighContrast {
			t.Fatalf("dark=%v: OS HighContrast did not set pal.HighContrast=true", dark)
		}
		tok := theme60(&pal)
		want := themes.HighContrastTokens60(dark)
		if !tok.highContrast {
			t.Fatalf("dark=%v: tokens60.highContrast = false, want true", dark)
		}
		if tok.spec != want {
			t.Fatalf("dark=%v: theme60 did not select HighContrastTokens60", dark)
		}
		if tok.spec.HasSurfaceShadow || tok.spec.HasSelectedShadow {
			t.Fatalf("dark=%v: high contrast tokens must disable shadows", dark)
		}
		if tok.spec.BorderSurface.Alpha != 1.0 || tok.spec.Divider.Alpha != 1.0 {
			t.Fatalf("dark=%v: high contrast borders/dividers must be opaque", dark)
		}
	}

	// Verify live view60 reacts to c.Preferences().HighContrast without DynamicColorHighContrast setting.
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	a.settings()["DynamicColorHighContrast"] = false
	tt := ui.NewTester(a.view60, 1220, 760)
	tt.SetPreferences(ui.Preferences{HighContrast: true, ReduceMotion: true})
	tt.Frame()
	if !a.Palette.HighContrast {
		t.Fatal("view60 ignored c.Preferences().HighContrast=true")
	}
	if !a.Palette.ReducedMotion {
		t.Fatal("view60 ignored c.Preferences().ReduceMotion=true")
	}
}

func TestPreferencesThreeStateCompatibility(t *testing.T) {
	t.Run("clean", func(t *testing.T) {
		path := filepath.Join(t.TempDir(), "preferences.json")
		loaded, err := prefs.Load(path)
		if err != nil {
			t.Fatalf("clean Load failed: %v", err)
		}
		if loaded.Schema != 3 || len(loaded.Backgrounds) != 6 {
			t.Fatalf("unexpected clean defaults: %+v", loaded)
		}
	})

	t.Run("upgrade_legacy_fontscope_and_backgrounds", func(t *testing.T) {
		path := filepath.Join(t.TempDir(), "preferences.json")
		legacy := `{
  "schema": 3,
  "dark": true,
  "fontScope": "Island",
  "backgrounds": [
    {"path": "C:\\Users\\demo\\wall.png", "enabled": true, "opacity": 0.45, "brightness": 1.1, "blur": 12, "mode": "Contain"}
  ]
}`
		if err := os.WriteFile(path, []byte(legacy), 0o644); err != nil {
			t.Fatal(err)
		}
		loaded, err := prefs.Load(path)
		if err != nil {
			t.Fatalf("upgrade Load failed: %v", err)
		}
		if !loaded.Dark || loaded.FontScope != "Island" {
			t.Fatalf("legacy fields lost on upgrade: dark=%v fontScope=%q", loaded.Dark, loaded.FontScope)
		}
		if len(loaded.Backgrounds) != 6 || loaded.Backgrounds[0].Path != `C:\Users\demo\wall.png` || loaded.Backgrounds[0].Mode != "Contain" {
			t.Fatalf("legacy backgrounds not preserved cleanly: %+v", loaded.Backgrounds[0])
		}
	})

	t.Run("corrupt_preserves_original_bytes", func(t *testing.T) {
		path := filepath.Join(t.TempDir(), "preferences.json")
		raw := []byte("{corrupt-json-payload")
		if err := os.WriteFile(path, raw, 0o644); err != nil {
			t.Fatal(err)
		}
		if _, err := prefs.Load(path); err == nil {
			t.Fatal("corrupt Load unexpectedly succeeded")
		}
		after, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		if !bytes.Equal(after, raw) {
			t.Fatalf("corrupt file was modified: got %q, want %q", after, raw)
		}
	})
}
