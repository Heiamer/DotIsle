package themes

import (
	"math"
	"testing"
)

func srgbChannelLuminance(c uint8) float64 {
	v := float64(c) / 255.0
	if v <= 0.04045 {
		return v / 12.92
	}
	return math.Pow((v+0.055)/1.055, 2.4)
}

func relativeLuminance(rgb uint32) float64 {
	r := srgbChannelLuminance(uint8((rgb >> 16) & 0xFF))
	g := srgbChannelLuminance(uint8((rgb >> 8) & 0xFF))
	b := srgbChannelLuminance(uint8(rgb & 0xFF))
	return 0.2126*r + 0.7152*g + 0.0722*b
}

func contrastRatio(fg, bg uint32) float64 {
	l1 := relativeLuminance(fg)
	l2 := relativeLuminance(bg)
	if l1 < l2 {
		l1, l2 = l2, l1
	}
	return (l1 + 0.05) / (l2 + 0.05)
}

type contrastCase struct {
	name string
	fg   uint32
	bg   uint32
	min  float64
}

func paletteContrastCases(p Palette60, textMin, uiMin float64) []contrastCase {
	rowActive := BlendAlpha60(p.BgRowActive, p.BgSidebar)
	borderOnSurface := BlendAlpha60(p.BorderSurface, p.BgSurface)
	dividerOnSurface := BlendAlpha60(p.Divider, p.BgSurface)
	tagAlpha := p.SemTagBgAlpha()

	return []contrastCase{
		// Normal text (WCAG 2.2 SC 1.4.3 / High Contrast AAA)
		{"TextPrimary/BgSurface", p.TextPrimary, p.BgSurface, textMin},
		{"TextPrimary/BgCanvas", p.TextPrimary, p.BgCanvas, textMin},
		{"TextPrimary/BgSidebar", p.TextPrimary, p.BgSidebar, textMin},
		{"TextPrimary/BgControl", p.TextPrimary, p.BgControl, textMin},
		{"TextPrimary/BgControlSelected", p.TextPrimary, p.BgControlSelected, textMin},
		{"TextSecondary/BgSurface", p.TextSecondary, p.BgSurface, textMin},
		{"TextSecondary/BgSidebar", p.TextSecondary, p.BgSidebar, textMin},
		{"TextSecondary/BgInset", p.TextSecondary, p.BgInset, textMin},
		{"TextSecondary/BgControl", p.TextSecondary, p.BgControl, textMin},
		{"TextTertiary/BgSurface", p.TextTertiary, p.BgSurface, textMin},
		{"TextTertiary/BgSidebar", p.TextTertiary, p.BgSidebar, textMin},
		{"TextTertiary/BgInset", p.TextTertiary, p.BgInset, textMin},
		{"TextTertiary/BgControl", p.TextTertiary, p.BgControl, textMin},
		{"AccentTextOn/Accent", p.AccentTextOn, p.Accent, textMin},
		{"Accent/BgSurface", p.Accent, p.BgSurface, textMin},
		{"Accent/BgSidebar", p.Accent, p.BgSidebar, textMin},
		{"Accent/RowActive", p.Accent, rowActive, textMin},

		// Semantic text on surface and tinted chips
		{"SemFocus/BgSurface", p.SemFocus, p.BgSurface, textMin},
		{"SemWater/BgSurface", p.SemWater, p.BgSurface, textMin},
		{"SemHealth/BgSurface", p.SemHealth, p.BgSurface, textMin},
		{"SemWarning/BgSurface", p.SemWarning, p.BgSurface, textMin},
		{"SemCritical/BgSurface", p.SemCritical, p.BgSurface, textMin},
		{"SemMusic/BgSurface", p.SemMusic, p.BgSurface, textMin},
		{"SemFocus/ChipBg", p.SemFocus, BlendAlpha60(AlphaColor60{RGB: p.SemFocus, Alpha: tagAlpha}, p.BgSurface), textMin},
		{"SemWater/ChipBg", p.SemWater, BlendAlpha60(AlphaColor60{RGB: p.SemWater, Alpha: tagAlpha}, p.BgSurface), textMin},
		{"SemHealth/ChipBg", p.SemHealth, BlendAlpha60(AlphaColor60{RGB: p.SemHealth, Alpha: tagAlpha}, p.BgSurface), textMin},
		{"SemWarning/ChipBg", p.SemWarning, BlendAlpha60(AlphaColor60{RGB: p.SemWarning, Alpha: tagAlpha}, p.BgSurface), textMin},
		{"SemCritical/ChipBg", p.SemCritical, BlendAlpha60(AlphaColor60{RGB: p.SemCritical, Alpha: tagAlpha}, p.BgSurface), textMin},
		{"SemMusic/ChipBg", p.SemMusic, BlendAlpha60(AlphaColor60{RGB: p.SemMusic, Alpha: tagAlpha}, p.BgSurface), textMin},

		// Non-text UI boundaries, switch tracks & focus indicators (WCAG 2.2 SC 1.4.11)
		{"BorderSurface/BgSurface", borderOnSurface, p.BgSurface, uiMin},
		{"BorderSurface/BgCanvas", borderOnSurface, p.BgCanvas, uiMin},
		{"Divider/BgSurface", dividerOnSurface, p.BgSurface, uiMin},
		{"SwitchTrackOff/BgSurface", p.SwitchTrackOff, p.BgSurface, uiMin},
		{"SwitchTrackOff/BgInset", p.SwitchTrackOff, p.BgInset, uiMin},
		{"AccentFocus/BgControl", p.Accent, p.BgControl, uiMin},
		{"AccentFocus/BgSurface", p.Accent, p.BgSurface, uiMin},
	}
}

func TestTokens60WCAG22Contrast(t *testing.T) {
	suites := []struct {
		name    string
		palette Palette60
		textMin float64
		uiMin   float64
	}{
		{"Shell60Light", Tokens60(false), 4.5, 3.0},
		{"Shell60Dark", Tokens60(true), 4.5, 3.0},
		{"Shell60HighContrastLight", HighContrastTokens60(false), 7.0, 4.5},
		{"Shell60HighContrastDark", HighContrastTokens60(true), 7.0, 4.5},
	}

	for _, suite := range suites {
		t.Run(suite.name, func(t *testing.T) {
			for _, tc := range paletteContrastCases(suite.palette, suite.textMin, suite.uiMin) {
				got := contrastRatio(tc.fg, tc.bg)
				if got < tc.min {
					t.Errorf("%s: contrast(#%06X, #%06X) = %.2f:1, want >= %.1f:1",
						tc.name, tc.fg, tc.bg, got, tc.min)
				}
			}
		})
	}
}

func TestHighContrastTokens60OpaqueNoShadows(t *testing.T) {
	for _, dark := range []bool{false, true} {
		p := HighContrastTokens60(dark)
		if p.HasSurfaceShadow || p.HasSelectedShadow {
			t.Fatalf("dark=%v: high contrast palette must disable shadows", dark)
		}
		if p.BorderSurface.Alpha != 1.0 || p.Divider.Alpha != 1.0 {
			t.Fatalf("dark=%v: high contrast borders/dividers must be opaque (alpha=1.0), got border=%.2f divider=%.2f",
				dark, p.BorderSurface.Alpha, p.Divider.Alpha)
		}
		if p.BgRowActive.Alpha != 1.0 || p.BgRowHover.Alpha != 1.0 {
			t.Fatalf("dark=%v: high contrast row states must be opaque (alpha=1.0)", dark)
		}
	}
}
