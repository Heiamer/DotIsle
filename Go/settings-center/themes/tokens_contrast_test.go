package themes

import (
	"math"
	"testing"
)

func srgbToLinear(channel uint8) float64 {
	c := float64(channel) / 255.0
	if c <= 0.04045 {
		return c / 12.92
	}
	return math.Pow((c+0.055)/1.055, 2.4)
}

func relativeLuminance(rgb uint32) float64 {
	r := srgbToLinear(uint8((rgb >> 16) & 0xFF))
	g := srgbToLinear(uint8((rgb >> 8) & 0xFF))
	b := srgbToLinear(uint8(rgb & 0xFF))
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

func compositeOver(fg AlphaColor60, bg uint32) uint32 {
	alpha := fg.Alpha
	if alpha < 0 {
		alpha = 0
	}
	if alpha > 1 {
		alpha = 1
	}
	blend := func(shift uint) uint32 {
		f := float64((fg.RGB >> shift) & 0xFF)
		b := float64((bg >> shift) & 0xFF)
		v := math.Round(f*alpha + b*(1-alpha))
		if v < 0 {
			v = 0
		}
		if v > 255 {
			v = 255
		}
		return uint32(v) << shift
	}
	return blend(16) | blend(8) | blend(0)
}

func TestTokens60WCAG22Contrast(t *testing.T) {
	cases := []struct {
		name     string
		pal      Palette60
		textMin  float64
		uiMin    float64
		knobOff  uint32
		isHighHC bool
	}{
		{
			name:    "Shell60Light",
			pal:     Tokens60(false),
			textMin: 4.5,
			uiMin:   3.0,
			knobOff: 0xFFFFFF,
		},
		{
			name:    "Shell60Dark",
			pal:     Tokens60(true),
			textMin: 4.5,
			uiMin:   3.0,
			knobOff: 0xFFFFFF,
		},
		{
			name:     "Shell60HighContrastLight",
			pal:      HighContrastTokens60(false),
			textMin:  7.0,
			uiMin:    4.5,
			knobOff:  0xFFFFFF,
			isHighHC: true,
		},
		{
			name:     "Shell60HighContrastDark",
			pal:      HighContrastTokens60(true),
			textMin:  7.0,
			uiMin:    4.5,
			knobOff:  0x000000,
			isHighHC: true,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			p := tc.pal
			if tc.isHighHC {
				if p.HasSurfaceShadow || p.HasSelectedShadow {
					t.Fatalf("high contrast palette must disable shadows: HasSurfaceShadow=%v HasSelectedShadow=%v", p.HasSurfaceShadow, p.HasSelectedShadow)
				}
				if p.BorderSurface.Alpha != 1.0 || p.Divider.Alpha != 1.0 {
					t.Fatalf("high contrast borders/dividers must be opaque: border=%.2f divider=%.2f", p.BorderSurface.Alpha, p.Divider.Alpha)
				}
			}

			rowActive := compositeOver(p.BgRowActive, p.BgSurface)
			surfaces := []struct {
				name string
				rgb  uint32
			}{
				{"BgSurface", p.BgSurface},
				{"BgInset", p.BgInset},
				{"BgControl", p.BgControl},
				{"BgControlSelected", p.BgControlSelected},
				{"BgSidebar", p.BgSidebar},
				{"RowActive", rowActive},
			}

			textTokens := []struct {
				name string
				rgb  uint32
			}{
				{"TextPrimary", p.TextPrimary},
				{"TextSecondary", p.TextSecondary},
				{"TextTertiary", p.TextTertiary},
				{"Accent", p.Accent},
			}
			for _, tt := range textTokens {
				for _, s := range surfaces {
					cr := contrastRatio(tt.rgb, s.rgb)
					if cr < tc.textMin {
						t.Errorf("SC 1.4.3 fail: %s (#%06X) on %s (#%06X) = %.2f:1, want >= %.1f:1",
							tt.name, tt.rgb, s.name, s.rgb, cr, tc.textMin)
					}
				}
			}

			if cr := contrastRatio(p.AccentTextOn, p.Accent); cr < tc.textMin {
				t.Errorf("SC 1.4.3 fail: AccentTextOn (#%06X) on Accent (#%06X) = %.2f:1, want >= %.1f:1",
					p.AccentTextOn, p.Accent, cr, tc.textMin)
			}

			semantics := []struct {
				name string
				rgb  uint32
			}{
				{"SemFocus", p.SemFocus},
				{"SemWater", p.SemWater},
				{"SemHealth", p.SemHealth},
				{"SemWarning", p.SemWarning},
				{"SemCritical", p.SemCritical},
				{"SemMusic", p.SemMusic},
			}
			for _, sem := range semantics {
				for _, s := range []struct {
					name string
					rgb  uint32
				}{
					{"BgSurface", p.BgSurface},
					{"BgInset", p.BgInset},
					{"BgControl", p.BgControl},
				} {
					cr := contrastRatio(sem.rgb, s.rgb)
					if cr < tc.textMin {
						t.Errorf("SC 1.4.3 fail: %s (#%06X) on %s (#%06X) = %.2f:1, want >= %.1f:1",
							sem.name, sem.rgb, s.name, s.rgb, cr, tc.textMin)
					}
				}
				tagBg := compositeOver(AlphaColor60{RGB: sem.rgb, Alpha: p.SemTagBgAlpha()}, p.BgSurface)
				if cr := contrastRatio(sem.rgb, tagBg); cr < tc.textMin {
					t.Errorf("SC 1.4.3 fail: %s (#%06X) on SemTagBg (#%06X, alpha=%.2f) = %.2f:1, want >= %.1f:1",
						sem.name, sem.rgb, tagBg, p.SemTagBgAlpha(), cr, tc.textMin)
				}
				tint18 := compositeOver(AlphaColor60{RGB: sem.rgb, Alpha: 0.18}, p.BgSurface)
				if cr := contrastRatio(sem.rgb, tint18); cr < tc.textMin {
					t.Errorf("SC 1.4.3 fail: %s (#%06X) on 18%% tint (#%06X) = %.2f:1, want >= %.1f:1",
						sem.name, sem.rgb, tint18, cr, tc.textMin)
				}
			}

			borderOnSurface := compositeOver(p.BorderSurface, p.BgSurface)
			borderOnCanvas := compositeOver(p.BorderSurface, p.BgCanvas)
			uiChecks := []struct {
				name   string
				fg, bg uint32
			}{
				{"BorderSurface on BgSurface", borderOnSurface, p.BgSurface},
				{"BorderSurface on BgCanvas", borderOnCanvas, p.BgCanvas},
				{"SwitchTrackOff on BgSurface", p.SwitchTrackOff, p.BgSurface},
				{"SwitchTrackOff on BgInset", p.SwitchTrackOff, p.BgInset},
				{"SwitchTrackOff on BgControl", p.SwitchTrackOff, p.BgControl},
				{"Accent focus ring on BgSurface", p.Accent, p.BgSurface},
				{"Accent focus ring on BgControl", p.Accent, p.BgControl},
				{"Accent focus ring on BgInset", p.Accent, p.BgInset},
				{"ToggleKnobOff on SwitchTrackOff", tc.knobOff, p.SwitchTrackOff},
				{"ToggleKnobOn on Accent", p.AccentTextOn, p.Accent},
			}
			for _, check := range uiChecks {
				cr := contrastRatio(check.fg, check.bg)
				if cr < tc.uiMin {
					t.Errorf("SC 1.4.11 fail: %s (#%06X vs #%06X) = %.2f:1, want >= %.1f:1",
						check.name, check.fg, check.bg, cr, tc.uiMin)
				}
			}
		})
	}
}
