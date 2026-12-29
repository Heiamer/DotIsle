package ui

import (
	"dotisle/settings/i18n"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"math"
)

// The opt-in beta uses hue from the source, with bounded saturation and lightness.
// Text and controls keep readable contrast; large surfaces carry the pastel tint.
func pastelScheme(seed uint32, dark bool) themes.Scheme {
	h := colorHue(seed)
	s := fallbackScheme(dark)
	if dark {
		s.Surface, s.Container, s.High = hueColor(h, .12, .09), hueColor(h, .14, .14), hueColor(h, .16, .20)
		s.Primary, s.OnPrimary = hueColor(h, .42, .80), hueColor(h, .20, .13)
		s.SecondaryContainer, s.OnSecondaryContainer = hueColor(h, .23, .25), 0xf3f4f6
		s.PrimaryContainer, s.OnPrimaryContainer = hueColor(h, .25, .24), 0xf3f4f6
		s.Outline, s.OutlineVariant = hueColor(h, .13, .39), hueColor(h, .12, .27)
	} else {
		s.Surface, s.Container, s.High = hueColor(h, .40, .93), hueColor(h, .32, .985), hueColor(h, .38, .955)
		s.Primary, s.OnPrimary = hueColor(h, .40, .32), 0xffffff
		s.SecondaryContainer, s.OnSecondaryContainer = hueColor(h, .44, .87), 0x25272c
		s.PrimaryContainer, s.OnPrimaryContainer = hueColor(h, .44, .87), 0x25272c
		s.Outline, s.OutlineVariant = hueColor(h, .18, .66), hueColor(h, .25, .83)
	}
	s.TertiaryContainer, s.OnTertiaryContainer = s.SecondaryContainer, s.OnSecondaryContainer
	return s
}

func colorHue(rgb uint32) float64 {
	r, g, b := float64(rgb>>16&255)/255, float64(rgb>>8&255)/255, float64(rgb&255)/255
	hi, lo := max(r, g, b), min(r, g, b)
	d := hi - lo
	if d < .04 {
		return 210
	}
	h := (g - b) / d
	if hi == g {
		h = (b-r)/d + 2
	} else if hi == b {
		h = (r-g)/d + 4
	}
	return math.Mod(h*60+360, 360)
}

func hueColor(h, s, l float64) uint32 {
	chroma := (1 - math.Abs(2*l-1)) * s
	x := chroma * (1 - math.Abs(math.Mod(h/60, 2)-1))
	m := l - chroma/2
	var r, g, b float64
	switch {
	case h < 60:
		r, g = chroma, x
	case h < 120:
		r, g = x, chroma
	case h < 180:
		g, b = chroma, x
	case h < 240:
		g, b = x, chroma
	case h < 300:
		r, b = x, chroma
	default:
		r, b = chroma, x
	}
	return uint32(math.Round((r+m)*255))<<16 | uint32(math.Round((g+m)*255))<<8 | uint32(math.Round((b+m)*255))
}

func centerColorSeed(settings, state map[string]any, dark bool) uint32 {
	return centerColorSeedForApp(nil, settings, state, dark)
}

func centerColorSeedForApp(a *App, settings, state map[string]any, dark bool) uint32 {
	custom := uint32(0x9abfe8)
	if text, ok := settings["ControlCenterCustomColor"].(string); ok {
		if rgb, valid := parseHexColor(text); valid {
			custom = rgb
		}
	}
	switch settings["ControlCenterColorSource"] {
	case "Custom":
		return custom
	case "", "Content":
		if value, ok := stateFloat(state, "artworkSeed"); ok && value >= 0 && value <= 0xffffffff {
			return uint32(value) & 0xffffff
		}
		if a != nil {
			if seed := a.coverSeedIfLoaded(); seed != 0 {
				return seed
			}
		} else if seed := cachedCoverSeed(state); seed != 0 {
			return seed
		}
	}
	if value, ok := stateFloat(state, "systemAccent"); ok && value >= 0 && value <= 0xffffffff {
		return uint32(value) & 0xffffff
	}
	return custom
}

func (a *App) pastelSettings(p *Palette, x, y, w float32) float32 {
	on := a.leafBool("ControlCenterDynamicColorEnabled", false)
	Panel(p, x, y, w, 88, p.Scheme.Container)
	appearanceToggleRow(p, "ControlCenterDynamicColorEnabled", x, y, w, 88, tr(i18n.KeyUiPastelTheme9d180a2c), tr(i18n.KeyUiPastelThemeEbf9167a), on, func() { a.pushNative("ControlCenterDynamicColorEnabled", !on) })
	textY := y + (88-LineHeight(14)-4-LineHeight(12))/2
	// TODO(mygo 1.0): .Top(textY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(p.Scheme.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+102), style.Top(textY), style.Width(38), style.Height(LineHeight(14)), style.Radius(7), style.Background(Col(p.Scheme.SecondaryContainer))).IgnoreInput(true)
	CenteredText("Beta", x+102, textY, 38, LineHeight(14), 10, p.Scheme.OnSecondaryContainer, true).IgnoreInput(true)
	y += 108
	if !on {
		return y
	}
	y = leafChoices(p, x, y, w, tr(i18n.KeyUiPastelTheme36c04ae0), [][2]string{{tr(i18n.KeyUiPastelTheme5c9ca5b1), "Content"}, {tr(i18n.KeyUiPagesIsland6a5656af), "System"}, {tr(i18n.KeyUiFocusSession60C493338e), "Custom"}}, a.leafString("ControlCenterColorSource", "Content"), func(source string) { a.pushNative("ControlCenterColorSource", source) })
	if a.leafString("ControlCenterColorSource", "Content") == "Custom" {
		y = leafChoices(p, x, y, w, tr(i18n.KeyUiPastelThemeB0716841), [][2]string{{tr(i18n.KeyUiPastelTheme4d23e8f3), "#9ABFE8"}, {tr(i18n.KeyUiPastelTheme32f191cc), "#A9D8C2"}, {tr(i18n.KeyUiPastelTheme218edfc8), "#E4B4CD"}}, a.leafString("ControlCenterCustomColor", "#9ABFE8"), func(color string) { a.pushNative("ControlCenterCustomColor", color) })
	}
	return y
}
