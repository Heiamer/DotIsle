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
	if light.BgCanvas != 0xF0F1F2 || light.BgSidebar != 0xFAFAFA || light.BgSurface != 0xFFFFFF {
		t.Fatalf("unexpected light surfaces: canvas=%#x sidebar=%#x surface=%#x", light.BgCanvas, light.BgSidebar, light.BgSurface)
	}
	if dark.BgCanvas != 0x000000 || dark.BgSidebar != 0x0A0A0C || dark.BgSurface != 0x1A1A1A {
		t.Fatalf("unexpected dark surfaces: canvas=%#x sidebar=%#x surface=%#x", dark.BgCanvas, dark.BgSidebar, dark.BgSurface)
	}
	if light.Accent != 0x0060CE || dark.Accent != 0x66A6FF {
		t.Fatalf("unexpected accents: light=%#x dark=%#x", light.Accent, dark.Accent)
	}
	if light.HasSurfaceShadow || dark.HasSurfaceShadow {
		t.Fatalf("ColorOS 17 cards must be zero-shadow: light=%v dark=%v", light.HasSurfaceShadow, dark.HasSurfaceShadow)
	}
	if RadiusCard60 != 24 {
		t.Fatalf("RadiusCard60 want 24, got %v", RadiusCard60)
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
