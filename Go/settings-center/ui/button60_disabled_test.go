package ui

import (
	"bytes"
	"image"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestButton60DisabledPrimary(t *testing.T) {
	RegisterFonts()
	for _, tc := range []struct {
		name               string
		dark, highContrast bool
	}{
		{"light", false, false}, {"dark", true, false},
		{"high-contrast-light", false, true}, {"high-contrast-dark", true, true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			p := theme60(&Palette{Dark: tc.dark, HighContrast: tc.highContrast})
			calls := 0
			click := func() { calls++ }
			tt := ui.NewTester(func() {
				Button60(&p, "导出备份", 12, 12, 112, 34, "导出备份", "", ButtonKindPrimary, false, click)
				Button60(&p, "导入插件", 136, 12, 128, 38, "导入插件", "plus", ButtonKindPrimary, false, click)
				Button60(&p, "可用操作", 12, 62, 112, 34, "可用操作", "", ButtonKindPrimary, true, click)
				Button60(&p, "次要操作", 136, 62, 128, 34, "次要操作", "", ButtonKindSecondary, false, click)
			}, 276, 108)
			tt.SetPreferences(ui.Preferences{HighContrast: tc.highContrast, TextScale: 1})
			tt.Frame()
			recordUIFixFrame(t, "disabled-primary-"+tc.name, tt)
			rgb := func(img *image.RGBA, x, y int) uint32 {
				c := img.RGBAAt(x, y)
				return uint32(c.R)<<16 | uint32(c.G)<<8 | uint32(c.B)
			}
			minRatio := 4.5
			if tc.highContrast {
				minRatio = 7
			}
			for _, name := range []string{"导出备份", "导入插件"} {
				node, ok := tt.AccessByRole(ui.RoleButton, name)
				if !ok || !node.Disabled || node.Offscreen {
					t.Fatalf("%s must be visible and disabled", name)
				}
				r := node.Bounds
				img := tt.Image()
				bg := rgb(img, int(r.X)+6, int(r.Center().Y))
				if bg != p.inset || bg == p.blue {
					t.Fatalf("%s disabled fill=%06x, want neutral %06x", name, bg, p.inset)
				}
				// Sample only the inner text area, excluding borders and the optional plus icon.
				var glyphRatio float64
				for y := int(r.Center().Y) - 8; y < int(r.Center().Y)+8; y++ {
					for x := int(r.Center().X) - 16; x < int(r.Center().X)+20; x++ {
						glyphRatio = max(glyphRatio, contrastRatioRGB(rgb(img, x, y), bg))
					}
				}
				tokenRatio := contrastRatioRGB(p.muted, bg)
				t.Logf("%s token contrast %.2f, strongest glyph contrast %.2f", name, tokenRatio, glyphRatio)
				if tokenRatio < minRatio || glyphRatio < minRatio {
					t.Fatalf("%s needs contrast >= %.1f", name, minRatio)
				}
				before := bytes.Clone(img.Pix)
				tt.MoveTo(r.Center())
				tt.Frame()
				if !bytes.Equal(before, tt.Image().Pix) {
					t.Fatalf("%s changed on hover", name)
				}
				tt.ClickAt(r.Center())
				tt.Frame()
				if calls != 0 {
					t.Fatalf("%s fired a disabled action", name)
				}
			}
			secondary := p.surface
			if p.dark {
				secondary = p.control
			}
			if rgb(tt.Image(), 18, 79) != p.blue || rgb(tt.Image(), 142, 79) != secondary {
				t.Fatal("enabled primary or disabled secondary fill changed")
			}
			if err := tt.Click("可用操作"); err != nil || calls != 1 {
				t.Fatalf("enabled primary click: calls=%d err=%v", calls, err)
			}
		})
	}
}
