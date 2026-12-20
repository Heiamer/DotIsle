package themes

import "testing"

func TestTokens60LightAndDarkPalettes(t *testing.T) {
	light := Tokens60(false)
	dark := Tokens60(true)

	if light.Dark {
		t.Fatal("Tokens60(false) should have Dark=false")
	}
	if !dark.Dark {
		t.Fatal("Tokens60(true) should have Dark=true")
	}
	if light.BgCanvas != 0xF0F1F3 || light.BgSidebar != 0xEAECEF || light.BgSurface != 0xFFFFFF {
		t.Fatalf("unexpected light surfaces: canvas=%#x sidebar=%#x surface=%#x", light.BgCanvas, light.BgSidebar, light.BgSurface)
	}
	if dark.BgCanvas != 0x000000 || dark.BgSidebar != 0x0A0A0C || dark.BgSurface != 0x1C1C1E {
		t.Fatalf("unexpected dark surfaces: canvas=%#x sidebar=%#x surface=%#x", dark.BgCanvas, dark.BgSidebar, dark.BgSurface)
	}
	if light.Accent != 0x0058D6 || dark.Accent != 0x5AAEFF {
		t.Fatalf("unexpected accents: light=%#x dark=%#x", light.Accent, dark.Accent)
	}
	if light.HasSurfaceShadow || dark.HasSurfaceShadow {
		t.Fatalf("ColorOS 17 cards must be zero-shadow: light=%v dark=%v", light.HasSurfaceShadow, dark.HasSurfaceShadow)
	}
	if RadiusCard60 != 20 {
		t.Fatalf("RadiusCard60 want 20, got %v", RadiusCard60)
	}
	if MinFontSize60 < 12 {
		t.Fatalf("MinFontSize60 must be >= 12, got %v", MinFontSize60)
	}
	stack := UIFontStack60()
	if len(stack) == 0 {
		t.Fatal("UIFontStack60 must not be empty")
	}
	for _, f := range stack {
		if f == "Microsoft YaHei UI" {
			t.Fatal("UIFontStack60 must not include Microsoft YaHei UI")
		}
	}
}
