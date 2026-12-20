package ui

import (
	"fmt"
	"math"
	"strings"
	"testing"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

type contrastCheck struct {
	name      string
	fg        uint32
	bg        uint32
	threshold float64
}

func blendOver(fg uint32, alpha float64, bg uint32) uint32 {
	mixCh := func(shift uint32) uint32 {
		f := float64((fg >> shift) & 0xFF)
		b := float64((bg >> shift) & 0xFF)
		v := math.Round(f*alpha + b*(1-alpha))
		if v < 0 {
			v = 0
		} else if v > 255 {
			v = 255
		}
		return uint32(v)
	}
	return (mixCh(16) << 16) | (mixCh(8) << 8) | mixCh(0)
}

func checkContrastPairs(paletteName string, checks []contrastCheck) []string {
	var failures []string
	for _, chk := range checks {
		ratio := contrastRatio(chk.fg, chk.bg)
		if ratio < chk.threshold {
			failures = append(failures, fmt.Sprintf(
				"%s | %s: #%06X vs #%06X = %.2f:1 (want >= %.1f:1)",
				paletteName, chk.name, chk.fg, chk.bg, ratio, chk.threshold,
			))
		}
	}
	return failures
}

func assertContrastPairs(t *testing.T, paletteName string, checks []contrastCheck) {
	t.Helper()
	if failures := checkContrastPairs(paletteName, checks); len(failures) > 0 {
		t.Fatalf("WCAG contrast violations in %s:\n%s", paletteName, strings.Join(failures, "\n"))
	}
}

func shell60ContrastChecks(tok tokens60, textMin, uiMin float64, checkControlSurfaces bool) []contrastCheck {
	spec := tok.spec
	surfaces := []struct {
		name  string
		color uint32
	}{
		{"BgSurface", tok.surface},
		{"BgCanvas", tok.canvas},
		{"BgSidebar", tok.sidebar},
		{"BgInset", tok.inset},
	}
	texts := []struct {
		name  string
		color uint32
	}{
		{"TextPrimary", tok.text},
		{"TextSecondary", tok.secondary},
		{"TextTertiary", tok.muted},
	}
	semantics := []struct {
		name  string
		color uint32
	}{
		{"SemFocus", tok.focus},
		{"SemWater", tok.water},
		{"SemHealth", tok.green},
		{"SemWarning", tok.orange},
		{"SemCritical", tok.red},
		{"SemMusic", tok.music},
	}

	var checks []contrastCheck
	for _, txt := range texts {
		for _, surf := range surfaces {
			checks = append(checks, contrastCheck{
				name:      txt.name + " on " + surf.name,
				fg:        txt.color,
				bg:        surf.color,
				threshold: textMin,
			})
		}
	}

	checks = append(checks,
		contrastCheck{"TextPrimary on BgControl", tok.text, tok.control, textMin},
		contrastCheck{"TextSecondary on BgControl", tok.secondary, tok.control, textMin},
		contrastCheck{"TextPrimary on BgControlSelected", tok.text, tok.controlSelected, textMin},
		contrastCheck{"AccentTextOn on Accent", tok.onBlue, tok.blue, textMin},
		contrastCheck{"Accent on rowActive", tok.blue, tok.rowActive, textMin},
	)
	for _, surf := range surfaces {
		checks = append(checks, contrastCheck{
			name:      "Accent on " + surf.name,
			fg:        tok.blue,
			bg:        surf.color,
			threshold: textMin,
		})
	}

	chipSurfaces := []struct {
		name  string
		color uint32
	}{
		{"BgSurface", tok.surface},
		{"BgInset", tok.inset},
	}
	for _, sem := range semantics {
		for _, surf := range chipSurfaces {
			checks = append(checks, contrastCheck{
				name:      sem.name + " on " + surf.name,
				fg:        sem.color,
				bg:        surf.color,
				threshold: textMin,
			})
			chipBg := blendOver(sem.color, spec.SemTagBgAlpha(), surf.color)
			checks = append(checks, contrastCheck{
				name:      sem.name + " on tinted chip (" + surf.name + ")",
				fg:        sem.color,
				bg:        chipBg,
				threshold: textMin,
			})
			iconBg := blendOver(sem.color, spec.SemIconBgAlpha(), surf.color)
			checks = append(checks, contrastCheck{
				name:      sem.name + " on icon bg (" + surf.name + ")",
				fg:        sem.color,
				bg:        iconBg,
				threshold: uiMin,
			})
		}
	}

	// Sponsor UI tokens: SponsorRose (heart badge, transfer note banner), SemHealth (WeChat),
	// and Accent (Alipay) rendered on BgSurface and BgInset. High Contrast mode uses opaque
	// surfaces without translucent tints, while standard modes also verify tinted chips.
	for _, surf := range chipSurfaces {
		checks = append(checks, contrastCheck{
			name:      "SponsorRose on " + surf.name,
			fg:        tok.sponsorRose,
			bg:        surf.color,
			threshold: textMin,
		})
		if textMin < 7.0 {
			roseChipBg := blendOver(tok.sponsorRose, spec.SemTagBgAlpha(), surf.color)
			roseIconBg := blendOver(tok.sponsorRose, spec.SemIconBgAlpha(), surf.color)
			accentChipBg := blendOver(tok.blue, spec.SemTagBgAlpha(), surf.color)
			checks = append(checks,
				contrastCheck{"SponsorRose on tinted chip (" + surf.name + ")", tok.sponsorRose, roseChipBg, textMin},
				contrastCheck{"SponsorRose on icon bg (" + surf.name + ")", tok.sponsorRose, roseIconBg, uiMin},
				contrastCheck{"Accent on tinted chip (" + surf.name + ")", tok.blue, accentChipBg, textMin},
			)
		}
	}

	uiSurfaces := []struct {
		name  string
		color uint32
	}{
		{"BgSurface", tok.surface},
		{"BgCanvas", tok.canvas},
		{"BgInset", tok.inset},
	}
	for _, surf := range uiSurfaces {
		borderComp := blendOver(spec.BorderSurface.RGB, spec.BorderSurface.Alpha, surf.color)
		dividerComp := blendOver(spec.Divider.RGB, spec.Divider.Alpha, surf.color)
		checks = append(checks,
			contrastCheck{"SwitchTrackOff vs " + surf.name, tok.switchOff, surf.color, uiMin},
			contrastCheck{"BorderSurface vs " + surf.name, borderComp, surf.color, uiMin},
			contrastCheck{"Divider vs " + surf.name, dividerComp, surf.color, uiMin},
			contrastCheck{"Border vs " + surf.name, tok.border, surf.color, uiMin},
			contrastCheck{"FocusRing vs " + surf.name, tok.blue, surf.color, uiMin},
		)
	}
	checks = append(checks,
		contrastCheck{"SwitchThumb vs SwitchTrackOff", tok.onBlue, tok.switchOff, uiMin},
		contrastCheck{"SwitchThumb vs SwitchTrackOn", tok.onBlue, tok.blue, uiMin},
	)
	if checkControlSurfaces {
		checks = append(checks,
			contrastCheck{"BgControl vs BgSurface", tok.control, tok.surface, uiMin},
			contrastCheck{"BgControlSelected vs BgControl", tok.controlSelected, tok.control, uiMin},
		)
	}
	return checks
}

func schemeContrastChecks(s themes.Scheme, textMin, uiMin float64) []contrastCheck {
	return []contrastCheck{
		{"OnSurface on Surface", s.OnSurface, s.Surface, textMin},
		{"OnSurface on Container", s.OnSurface, s.Container, textMin},
		{"OnSurface on High", s.OnSurface, s.High, textMin},
		{"OnSurfaceVariant on Surface", s.OnSurfaceVariant, s.Surface, textMin},
		{"OnSurfaceVariant on Container", s.OnSurfaceVariant, s.Container, textMin},
		{"OnSurfaceVariant on High", s.OnSurfaceVariant, s.High, textMin},
		{"OnPrimary on Primary", s.OnPrimary, s.Primary, textMin},
		{"OnPrimaryContainer on PrimaryContainer", s.OnPrimaryContainer, s.PrimaryContainer, textMin},
		{"OnSecondaryContainer on SecondaryContainer", s.OnSecondaryContainer, s.SecondaryContainer, textMin},
		{"OnTertiaryContainer on TertiaryContainer", s.OnTertiaryContainer, s.TertiaryContainer, textMin},
		{"Primary on Surface", s.Primary, s.Surface, textMin},
		{"Primary on Container", s.Primary, s.Container, textMin},
		{"Error on Surface", s.Error, s.Surface, textMin},
		{"Error on Container", s.Error, s.Container, textMin},
		{"Outline vs Surface", s.Outline, s.Surface, uiMin},
		{"Outline vs Container", s.Outline, s.Container, uiMin},
		{"Outline vs High", s.Outline, s.High, uiMin},
		{"OutlineVariant vs Surface", s.OutlineVariant, s.Surface, uiMin},
		{"OutlineVariant vs Container", s.OutlineVariant, s.Container, uiMin},
		{"OutlineVariant vs High", s.OutlineVariant, s.High, uiMin},
		{"Focus (Primary) vs Surface", s.Primary, s.Surface, uiMin},
		{"Focus (Primary) vs Container", s.Primary, s.Container, uiMin},
	}
}

func TestShell60WCAGContrast(t *testing.T) {
	for _, tc := range []struct {
		name string
		dark bool
	}{
		{"Shell60 Light", false},
		{"Shell60 Dark", true},
	} {
		p := prefs.Default()
		p.Dark = tc.dark
		pal := BuildPalette(&p, nil, nil)
		tok := theme60(&pal)
		assertContrastPairs(t, tc.name, shell60ContrastChecks(tok, 4.5, 3.0, true))
	}
}

func TestFallbackSchemeWCAGContrast(t *testing.T) {
	for _, tc := range []struct {
		name string
		dark bool
	}{
		{"fallbackScheme Light", false},
		{"fallbackScheme Dark", true},
	} {
		assertContrastPairs(t, tc.name, schemeContrastChecks(fallbackScheme(tc.dark), 4.5, 3.0))
	}
}

func TestHighContrastPaletteAndOSPreference(t *testing.T) {
	for _, tc := range []struct {
		name string
		dark bool
	}{
		{"HighContrast Light", false},
		{"HighContrast Dark", true},
	} {
		p := prefs.Default()
		p.Dark = tc.dark

		// 1. OS HighContrast activates HighContrast even when setting is false and dynamic color is enabled.
		palOS := BuildPalette(&p, map[string]any{"ControlCenterDynamicColorEnabled": true}, nil, true)
		if !palOS.HighContrast {
			t.Fatalf("%s: BuildPalette ignored osHighContrast=true", tc.name)
		}
		if palOS.Scheme != highContrastScheme(tc.dark) {
			t.Fatalf("%s: BuildPalette did not apply highContrastScheme when osHighContrast=true", tc.name)
		}

		// 2. DynamicColorHighContrast setting also activates HighContrast.
		palSetting := BuildPalette(&p, map[string]any{"DynamicColorHighContrast": true}, nil, false)
		if !palSetting.HighContrast {
			t.Fatalf("%s: BuildPalette ignored DynamicColorHighContrast=true", tc.name)
		}
		if palSetting.Scheme != highContrastScheme(tc.dark) {
			t.Fatalf("%s: BuildPalette did not apply highContrastScheme when DynamicColorHighContrast=true", tc.name)
		}

		// 3. Scheme meets >= 7.0:1 text and >= 4.5:1 border contrast.
		assertContrastPairs(t, tc.name+" Scheme", schemeContrastChecks(palOS.Scheme, 7.0, 4.5))

		// 4. theme60 disables shadows and transparency and meets >= 7.0:1 text / >= 4.5:1 UI contrast.
		tok := theme60(&palOS)
		if tok.spec.HasSurfaceShadow || tok.spec.HasSelectedShadow {
			t.Fatalf("%s: theme60 left shadows enabled in HighContrast mode", tc.name)
		}
		if tok.spec.ShadowSurface.Alpha != 0 || tok.spec.ShadowSelected.Alpha != 0 {
			t.Fatalf("%s: theme60 left non-zero shadow alpha in HighContrast mode", tc.name)
		}
		if tok.spec.BorderSurface.Alpha != 1 || tok.spec.Divider.Alpha != 1 ||
			tok.spec.BgRowHover.Alpha != 1 || tok.spec.BgRowActive.Alpha != 1 {
			t.Fatalf("%s: theme60 left translucent surface/border tokens in HighContrast mode", tc.name)
		}
		assertContrastPairs(t, tc.name+" theme60", shell60ContrastChecks(tok, 7.0, 4.5, false))
	}
}

func TestViewsPropagateOSHighContrastPreference(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.SetPreferences(ui.Preferences{HighContrast: true})
	tt.Frame()
	if !a.Palette.HighContrast {
		t.Fatal("View did not propagate c.Preferences().HighContrast to App.Palette")
	}
}

func TestContrastGuardReportsLowContrastFailures(t *testing.T) {
	failures := checkContrastPairs("RegressionCheck", []contrastCheck{
		{"LowContrastText", 0x7F7F7F, 0xFFFFFF, 4.5},
		{"LowContrastControl", 0xE3E4E8, 0xFFFFFF, 3.0},
	})
	if len(failures) != 2 {
		t.Fatalf("expected 2 contrast guard failures, got %d: %v", len(failures), failures)
	}
	if !strings.Contains(failures[0], "LowContrastText") || !strings.Contains(failures[0], "4.00:1") {
		t.Fatalf("unexpected text failure message: %s", failures[0])
	}
	if !strings.Contains(failures[1], "LowContrastControl") || !strings.Contains(failures[1], "1.27:1") {
		t.Fatalf("unexpected control failure message: %s", failures[1])
	}
}
