// Neutral design tokens and responsive geometry for the native control center.
// Dynamic island and widget palettes are owned by their existing Rust modules.
package ui

import (
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

// Layout constants (center_layout.rs + views.rs), logical pixels.
const (
	TitlebarH   = 52
	TitleY      = 68
	SubtitleY   = 100
	ContentTop  = 132
	EditorTop   = 68
	TodoActionY = 68
	NavBottom   = 22
	NavHeight   = 72
	WindowW     = 1200
	WindowH     = 800
	WindowMinW  = 480
	WindowMinH  = 420

	// Figma 08, B–E window bounds in DIP.
	WindowW60 = 1220
	WindowH60 = 760
)

// textScale returns the active desktop text scale factor clamped to [1.0, 2.0].
func textScale(c *ui.Context) float32 {
	if c == nil {
		return 1
	}
	return clampTextScale(c.Preferences().TextScale)
}

func clampTextScale(scale float32) float32 {
	if scale <= 1 {
		return 1
	}
	if scale > 2 {
		return 2
	}
	return scale
}

// scaledSize scales a font size in DIP by the active text scale factor.
func scaledSize(c *ui.Context, base float32) float32 {
	return base * textScale(c)
}

// scaledMetric scales spacing and control dimensions proportionally with text scale.
func scaledMetric(c *ui.Context, base float32) float32 {
	return base * textScale(c)
}

// Settings tabs (settings_hub.rs routing).
const (
	TabRoot          = 255
	TabGroupFirst    = 240
	TabLayoutEditor  = 135
	TabIslandFirst   = 128
	TabIslandLast    = 134
	TabModuleManager = 9
)

type Palette struct {
	DynamicColor        bool
	Scheme              themes.Scheme
	Dark                bool
	HighContrast        bool
	ReducedMotion       bool
	BackgroundProminent themes.Scheme // placeholder for per-card variants
}

// stateAlpha is the panel hairline stroke alpha (light 0.075 / dark 0.045).
func (p *Palette) stateAlpha() float64 {
	if p.Dark {
		return 0.045
	}
	return 0.075
}

func mix(a, b uint32, t float64) uint32 {
	c := func(n uint32, v uint32) float64 { return float64((v >> n) & 255) }
	ch := func(n uint32) float64 { return c(n, a) + (c(n, b)-c(n, a))*t }
	rr := uint32(ch(16)+0.5) << 16
	gg := uint32(ch(8)+0.5) << 8
	bb := uint32(ch(0) + 0.5)
	return rr | gg | bb
}

func parseHexColor(s string) (uint32, bool) {
	if len(s) == 0 {
		return 0, false
	}
	if s[0] == '#' {
		s = s[1:]
	}
	if len(s) != 6 {
		return 0, false
	}
	var v uint32
	for i := 0; i < 6; i++ {
		d := s[i]
		var n uint32
		switch {
		case d >= '0' && d <= '9':
			n = uint32(d - '0')
		case d >= 'a' && d <= 'f':
			n = uint32(d-'a') + 10
		case d >= 'A' && d <= 'F':
			n = uint32(d-'A') + 10
		default:
			return 0, false
		}
		v = v<<4 | n
	}
	return v, true
}

// resolveSettingsDark mirrors native_sync.rs:158-162 — prefs.dark follows the
// island's SettingsTheme and settingsDark snapshot fields.
func resolveSettingsDark(p *prefs.Preferences, settings map[string]any, settingsDark any) bool {
	theme, _ := settings["SettingsTheme"].(string)
	switch theme {
	case "Dark":
		return true
	case "Light":
		return false
	default:
		if b, ok := settingsDark.(bool); ok {
			return b
		}
		return p.Dark
	}
}

// BuildPalette resolves the control center's own appearance and accent source.
func BuildPalette(p *prefs.Preferences, settings map[string]any, state map[string]any, osHighContrast ...bool) Palette {
	dark := resolveSettingsDark(p, settings, state["settingsDark"])
	high, _ := settings["DynamicColorHighContrast"].(bool)
	for _, hc := range osHighContrast {
		if hc {
			high = true
		}
	}
	s := fallbackScheme(dark)
	dynamic, _ := settings["ControlCenterDynamicColorEnabled"].(bool)
	if dynamic {
		s = pastelScheme(centerColorSeed(settings, state, dark), dark)
	}
	if high {
		s = highContrastScheme(dark)
	}
	reduced := p.ReducedMotion
	if enabled, ok := settings["Animation"].(bool); ok {
		reduced = !enabled
	}
	if rm, ok := settings["ReduceMotionEnabled"].(bool); ok {
		reduced = rm
	}
	return Palette{Scheme: s, Dark: dark, HighContrast: high, DynamicColor: dynamic, ReducedMotion: reduced, BackgroundProminent: s}
}

// fallbackScheme maps the authoritative themes.Tokens60 palette into themes.Scheme.
func fallbackScheme(dark bool) themes.Scheme {
	spec := themes.Tokens60(dark)
	outline := mix(spec.BgSurface, spec.BorderSurface.RGB, spec.BorderSurface.Alpha)
	primaryContainer := mix(spec.BgSurface, spec.BgRowActive.RGB, spec.BgRowActive.Alpha)
	return themes.Scheme{
		Primary:              spec.Accent,
		OnPrimary:            spec.AccentTextOn,
		PrimaryContainer:     primaryContainer,
		OnPrimaryContainer:   spec.TextPrimary,
		SecondaryContainer:   spec.BgControl,
		OnSecondaryContainer: spec.TextPrimary,
		TertiaryContainer:    spec.BgInset,
		OnTertiaryContainer:  spec.TextPrimary,
		Surface:              spec.BgCanvas,
		Container:            spec.BgSurface,
		High:                 spec.BgInset,
		OnSurface:            spec.TextPrimary,
		OnSurfaceVariant:     spec.TextSecondary,
		Outline:              spec.SwitchTrackOff,
		OutlineVariant:       outline,
		Error:                spec.SemCritical,
	}
}

// highContrastScheme provides >= 7.0:1 text and >= 4.5:1 border contrast for
// Windows High Contrast or DynamicColorHighContrast mode.
func highContrastScheme(dark bool) themes.Scheme {
	if dark {
		return themes.Scheme{
			Primary: 0x82c8ff, OnPrimary: 0x000000,
			PrimaryContainer: 0x00264d, OnPrimaryContainer: 0xffffff,
			SecondaryContainer: 0x1a1a1a, OnSecondaryContainer: 0xffffff,
			TertiaryContainer: 0x1a1a1a, OnTertiaryContainer: 0xffffff,
			Surface: 0x000000, Container: 0x000000, High: 0x141414,
			OnSurface: 0xffffff, OnSurfaceVariant: 0xe6e6e6,
			Outline: 0xa6a6a6, OutlineVariant: 0xa6a6a6, Error: 0xffaba4,
		}
	}
	return themes.Scheme{
		Primary: 0x003d8f, OnPrimary: 0xffffff,
		PrimaryContainer: 0xdcebff, OnPrimaryContainer: 0x000000,
		SecondaryContainer: 0xe6e6e6, OnSecondaryContainer: 0x000000,
		TertiaryContainer: 0xe6e6e6, OnTertiaryContainer: 0x000000,
		Surface: 0xffffff, Container: 0xffffff, High: 0xf0f0f0,
		OnSurface: 0x000000, OnSurfaceVariant: 0x1a1a1a,
		Outline: 0x4d4d4d, OutlineVariant: 0x4d4d4d, Error: 0x7d0000,
	}
}

// The overlay menu never reserves a permanent sidebar column.
func (a *App) sidebarWidth(_ float32) float32 { return 0 }
