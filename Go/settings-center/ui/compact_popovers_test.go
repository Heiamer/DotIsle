package ui

import (
	"math"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func TestCompactSearchKeyboardAndDismissal(t *testing.T) {
	a := newTestApp(t)
	a.Page = PageOverview60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	before := tt.Image().RGBAAt(100, 400)
	if err := tt.Click("搜索与跳转"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	card, ok := tt.Find("搜索卡片")
	if !ok || card.W > 400 || card.H > 380 || card.X < 500 {
		t.Fatal("search is not a compact anchored card", card)
	}
	if tt.Image().RGBAAt(100, 400) != before {
		t.Fatal("search dimmed the page")
	}
	tt.Key(0, ui.KeyDown)
	tt.Frame()
	tt.Key(0, ui.KeyEnter)
	tt.Frame()
	if a.paletteOpen || a.Page == PageOverview60 {
		t.Fatal("keyboard navigation failed", a.Page, a.paletteSelected)
	}
	tt.Key(ui.Ctrl, ui.KeyK)
	tt.Frame()
	tt.Type("专注")
	tt.Frame()
	if len(a.paletteMatches()) == 0 {
		t.Fatal("search did not find focus matches", a.paletteMatches())
	}
	tt.Key(0, ui.KeyEnter)
	tt.Frame()
	if a.paletteOpen {
		t.Fatal("filtered navigation did not close palette")
	}
	tt.Key(ui.Ctrl, ui.KeyK)
	tt.Frame()
	tt.ClickAt(200, 400)
	tt.Frame()
	if a.paletteOpen {
		t.Fatal("outside click did not dismiss search")
	}
}

func TestCompactColorPickerDragAndHexStaySynchronized(t *testing.T) {
	a := newTestApp(t)
	tt := ui.NewTester(a.View, 1200, 800)
	a.openPicker("TodoDefaultColor", "待办颜色", 0x0485F7, 0xF3D79B)
	tt.Frame()
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	card, ok := tt.Find("颜色卡片")
	if !ok || card.W != 360 || card.H != 540 {
		t.Fatal("unexpected color card bounds", card)
	}
	pad, ok := tt.Find("饱和度与明度")
	if !ok {
		t.Fatal("HSV pad missing")
	}
	tt.Press(pad.X+pad.W*.25, pad.Y+pad.H*.25)
	tt.Frame()
	if math.Abs(a.picker.hsv.s-.25) > .01 || math.Abs(a.picker.hsv.v-.75) > .01 {
		t.Fatal("pointer was not normalized in local coordinates", a.picker.hsv)
	}
	tt.Move(pad.X+pad.W+40, pad.Y+pad.H+40)
	tt.Frame()
	if a.picker.hsv.s != 1 || a.picker.hsv.v != 0 {
		t.Fatal("drag lost capture at the edge", a.picker.hsv)
	}
	tt.Release(pad.X+pad.W+40, pad.Y+pad.H+40)
	tt.Frame()
	if err := tt.Click("HEX 色值"); err != nil {
		t.Fatal(err)
	}
	tt.Key(ui.Ctrl, ui.KeyA)
	tt.Type("#0485F7")
	tt.Frame()
	if a.picker.hsv.rgb() != 0x0485F7 {
		t.Fatal("HEX did not update HSV", a.picker.hex, a.picker.hsv)
	}
	if err := tt.Click("恢复默认颜色"); err != nil {
		t.Fatal(err)
	}
	tt.Frame()
	if a.picker.hex != "#F3D79B" {
		t.Fatal("reset did not restore the setting default")
	}
	tt.ClickAt(100, 400)
	tt.Frame()
	if a.picker != nil {
		t.Fatal("outside click did not save and dismiss the picker")
	}
}

func TestCompactColorPickerRejectsInvalidHexAndEscapeCancels(t *testing.T) {
	a := newTestApp(t)
	tt := ui.NewTester(a.View, 1200, 800)
	a.openPicker("TodoDefaultColor", "待办颜色", 0x0485F7, 0xF3D79B)
	tt.Frame()
	if err := tt.Click("HEX 色值"); err != nil {
		t.Fatal(err)
	}
	tt.Key(ui.Ctrl, ui.KeyA)
	tt.Type("#XYZ")
	tt.Frame()
	tt.ClickAt(100, 400)
	tt.Frame()
	if a.picker == nil || a.picker.err == "" {
		t.Fatal("invalid HEX was accepted")
	}
	tt.Key(0, ui.KeyEscape)
	tt.Frame()
	if a.picker != nil {
		t.Fatal("Escape did not cancel the draft")
	}
}

func TestCompactColorPickerDarkAndHighContrastTokens(t *testing.T) {
	// Dark mode must use theme60 dark surface tokens instead of hardcoded white.
	a := newTestApp(t)
	a.Prefs.Dark = true
	a.settings()["SettingsTheme"] = "Dark"
	tt := ui.NewTester(a.View, 1200, 800)
	a.openPicker("TodoDefaultColor", "待办颜色", 0x0485F7, 0xF3D79B)
	tt.Frame()
	tt.Advance(400 * time.Millisecond)
	tt.Frame()

	card, ok := tt.Find("颜色卡片")
	if !ok || card.W != 360 || card.H != 540 {
		t.Fatalf("unexpected dark mode color card bounds: ok=%v rect=%+v", ok, card)
	}
	// Sample inside card margin (below top corner radius, left of HSV pad).
	px := tt.Image().RGBAAt(int(card.X)+6, int(card.Y)+80)
	if px.R > 80 || px.G > 80 || px.B > 80 {
		t.Fatalf("expected dark surface background on color picker card, got rgba=%+v", px)
	}
	// Trigger invalid HEX error alert and verify error state stays visible.
	if err := tt.Click("HEX 色值"); err != nil {
		t.Fatal(err)
	}
	tt.Key(ui.Ctrl, ui.KeyA)
	tt.Type("#BAD")
	tt.Frame()
	tt.ClickAt(100, 400)
	tt.Frame()
	if a.picker == nil || a.picker.err == "" {
		t.Fatal("expected invalid HEX error in dark mode")
	}

	// High Contrast mode must render cleanly with theme60 high-contrast surface/borders.
	hcApp := newTestApp(t)
	hcTT := ui.NewTester(hcApp.View, 1200, 800)
	hcTT.SetPreferences(ui.Preferences{HighContrast: true})
	hcApp.openPicker("TodoDefaultColor", "待办颜色", 0x0485F7, 0xF3D79B)
	hcTT.Frame()
	hcTT.Advance(400 * time.Millisecond)
	hcTT.Frame()
	hcCard, ok := hcTT.Find("颜色卡片")
	if !ok || hcCard.W != 360 || hcCard.H != 540 {
		t.Fatalf("unexpected high contrast color card bounds: ok=%v rect=%+v", ok, hcCard)
	}
	if _, ok := hcTT.Find("随机颜色"); !ok {
		t.Fatal("shuffle button missing in high contrast mode")
	}
	if _, ok := hcTT.Find("HEX 色值"); !ok {
		t.Fatal("HEX input missing in high contrast mode")
	}
}

func TestCompactColorPickerBoundsClampedAt800x600(t *testing.T) {
	a := newTestApp(t)
	tt := ui.NewTester(a.View, 800, 600)
	a.openPicker("TodoDefaultColor", "待办颜色", 0x0485F7, 0xF3D79B)
	tt.Frame()
	tt.Advance(400 * time.Millisecond)
	tt.Frame()

	card, ok := tt.Find("颜色卡片")
	if !ok {
		t.Fatal("color card missing at 800x600")
	}
	wantH := min(float32(540), max(float32(420), 600-TitlebarH-24))
	if math.Abs(float64(card.H-wantH)) > 1 {
		t.Fatalf("expected clamped card height %.1f at 800x600, got %.1f (rect=%+v)", wantH, card.H, card)
	}
	if card.Y < TitlebarH+7.5 || card.Y+card.H > 600-15.5 {
		t.Fatalf("color card violates viewport margins at 800x600: rect=%+v", card)
	}

	pad, okPad := tt.Find("饱和度与明度")
	hue, okHue := tt.Find("色相")
	shuffle, okShuffle := tt.Find("随机颜色")
	hexField, okHex := tt.Find("HEX 色值")
	if !okPad || !okHue || !okShuffle || !okHex {
		t.Fatalf("missing child controls at 800x600: pad=%v hue=%v shuffle=%v hex=%v", okPad, okHue, okShuffle, okHex)
	}
	if pad.Y+pad.H >= hue.Y || pad.Y+pad.H >= shuffle.Y {
		t.Fatalf("HSV pad overlaps lower controls at 800x600: pad=%+v hue=%+v shuffle=%+v", pad, hue, shuffle)
	}
	if hue.Y+hue.H >= hexField.Y || shuffle.Y+shuffle.H >= hexField.Y {
		t.Fatalf("hue/shuffle overlaps HEX input at 800x600: hue=%+v shuffle=%+v hex=%+v", hue, shuffle, hexField)
	}
	if hexField.Y+hexField.H > card.Y+card.H {
		t.Fatalf("HEX input clips past card bottom at 800x600: hex=%+v card=%+v", hexField, card)
	}
}
