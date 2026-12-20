package ui

import (
	"testing"

	"dotisle/settings/themes"
)

func TestTheme60MatchesTokens60LightAndDark(t *testing.T) {
	for _, dark := range []bool{false, true} {
		spec := themes.Tokens60(dark)
		pal := Palette{Dark: dark, Scheme: fallbackScheme(dark)}
		got := theme60(&pal)
		if got.canvas != spec.BgCanvas || got.sidebar != spec.BgSidebar || got.surface != spec.BgSurface {
			t.Fatalf("dark=%v surface mismatch: got=(%#x,%#x,%#x) want=(%#x,%#x,%#x)",
				dark, got.canvas, got.sidebar, got.surface, spec.BgCanvas, spec.BgSidebar, spec.BgSurface)
		}
		if got.inset != spec.BgInset || got.control != spec.BgControl || got.controlSelected != spec.BgControlSelected {
			t.Fatalf("dark=%v control mismatch: got=(%#x,%#x,%#x) want=(%#x,%#x,%#x)",
				dark, got.inset, got.control, got.controlSelected, spec.BgInset, spec.BgControl, spec.BgControlSelected)
		}
		if got.text != spec.TextPrimary || got.secondary != spec.TextSecondary || got.muted != spec.TextTertiary {
			t.Fatalf("dark=%v text mismatch: got=(%#x,%#x,%#x) want=(%#x,%#x,%#x)",
				dark, got.text, got.secondary, got.muted, spec.TextPrimary, spec.TextSecondary, spec.TextTertiary)
		}
		if got.blue != spec.Accent || got.onBlue != spec.AccentTextOn || got.switchOff != spec.SwitchTrackOff {
			t.Fatalf("dark=%v accent mismatch: got=(%#x,%#x,%#x) want=(%#x,%#x,%#x)",
				dark, got.blue, got.onBlue, got.switchOff, spec.Accent, spec.AccentTextOn, spec.SwitchTrackOff)
		}
	}
}

func TestTheme60PreservesDynamicColorAndHighContrast(t *testing.T) {
	custom := themes.Scheme{
		Primary:            0x112233,
		OnPrimary:          0xFFFFFF,
		PrimaryContainer:   0x223344,
		SecondaryContainer: 0x334455,
		Surface:            0x101010,
		Container:          0x202020,
		High:               0x303030,
		OnSurface:          0xEEEEEE,
		OnSurfaceVariant:   0xCCCCCC,
		Outline:            0x555555,
		OutlineVariant:     0x444444,
		Error:              0xFF0000,
	}
	dyn := theme60(&Palette{Dark: false, DynamicColor: true, Scheme: custom})
	if dyn.blue != custom.Primary || dyn.canvas != custom.Surface || dyn.surface != custom.Container {
		t.Fatalf("DynamicColor override not preserved: got=(%#x,%#x,%#x)", dyn.blue, dyn.canvas, dyn.surface)
	}
	hc := theme60(&Palette{Dark: false, HighContrast: true, Scheme: custom})
	if hc.spec.HasSurfaceShadow {
		t.Fatal("HighContrast should disable surface shadows")
	}
	wantHCBorder := themes.HighContrastTokens60(false).BorderSurface.RGB
	if hc.border != wantHCBorder {
		t.Fatalf("HighContrast border mismatch: got=%#x want=%#x", hc.border, wantHCBorder)
	}
}

func TestFallbackSchemeDerivesFromTokens60(t *testing.T) {
	for _, dark := range []bool{false, true} {
		spec := themes.Tokens60(dark)
		s := fallbackScheme(dark)
		if s.Surface != spec.BgCanvas || s.Container != spec.BgSurface || s.High != spec.BgInset {
			t.Fatalf("dark=%v fallbackScheme surfaces do not match Tokens60", dark)
		}
		if s.OnSurface != spec.TextPrimary || s.OnSurfaceVariant != spec.TextSecondary {
			t.Fatalf("dark=%v fallbackScheme text colors do not match Tokens60", dark)
		}
		if s.Primary != spec.Accent || s.OnPrimary != spec.AccentTextOn || s.Error != spec.SemCritical {
			t.Fatalf("dark=%v fallbackScheme semantic colors do not match Tokens60", dark)
		}
	}
}

func TestClampSize60EnforcesMinimum12(t *testing.T) {
	if got := clampSize60(8); got != themes.MinFontSize60 {
		t.Fatalf("clampSize60(8) = %v, want %v", got, themes.MinFontSize60)
	}
	if got := clampSize60(11.5); got != themes.MinFontSize60 {
		t.Fatalf("clampSize60(11.5) = %v, want %v", got, themes.MinFontSize60)
	}
	if got := clampSize60(14); got != 14 {
		t.Fatalf("clampSize60(14) = %v, want 14", got)
	}
}
