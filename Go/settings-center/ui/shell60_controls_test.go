package ui

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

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
