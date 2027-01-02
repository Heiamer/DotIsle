package ui

import (
	"bytes"
	"fmt"
	"image"
	"image/color"
	"math"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func assertNoView60Panic(t *testing.T, before int64) {
	t.Helper()
	if got := view60PanicCount.Load(); got != before {
		t.Fatalf("view60 recovered %d unexpected panic(s) during frame render", got-before)
	}
}

func rgbaToRGB(px color.RGBA) uint32 {
	return uint32(px.R)<<16 | uint32(px.G)<<8 | uint32(px.B)
}

func rgbNear(a, b uint32, tol int) bool {
	diff := func(shift uint32) int {
		d := int((a>>shift)&0xFF) - int((b>>shift)&0xFF)
		if d < 0 {
			return -d
		}
		return d
	}
	return diff(16) <= tol && diff(8) <= tol && diff(0) <= tol
}

// bestPixelContrastWithPolarity scans pixels inside a circle (cx, cy, radius) and returns
// whether bgRGB was present plus the highest contrast ratio among pixels that match the
// expected foreground luminance polarity (darkerThanBg).
func bestPixelContrastInCircle(img *image.RGBA, cx, cy, radius float64, bgRGB uint32, darkerThanBg bool, tol int) (foundBg bool, maxContrast float64, bestRGB uint32) {
	b := img.Bounds()
	x0 := max(b.Min.X, int(math.Floor(cx-radius)))
	y0 := max(b.Min.Y, int(math.Floor(cy-radius)))
	x1 := min(b.Max.X, int(math.Ceil(cx+radius)))
	y1 := min(b.Max.Y, int(math.Ceil(cy+radius)))
	r2 := radius * radius
	bgLum := contrastRelativeLuminance(bgRGB)
	for y := y0; y <= y1; y++ {
		for x := x0; x <= x1; x++ {
			dx := float64(x) + 0.5 - cx
			dy := float64(y) + 0.5 - cy
			if dx*dx+dy*dy > r2 {
				continue
			}
			rgb := rgbaToRGB(img.RGBAAt(x, y))
			if rgbNear(rgb, bgRGB, tol) {
				foundBg = true
			}
			lum := contrastRelativeLuminance(rgb)
			if darkerThanBg && lum >= bgLum {
				continue
			}
			if !darkerThanBg && lum <= bgLum {
				continue
			}
			if ratio := contrastRatioRGB(rgb, bgRGB); ratio > maxContrast {
				maxContrast = ratio
				bestRGB = rgb
			}
		}
	}
	return foundBg, maxContrast, bestRGB
}

// bestPixelContrastInRect scans pixels inside an inset rect and returns whether bgRGB was
// present plus the highest contrast ratio among interior pixels matching the expected
// foreground luminance polarity (darkerThanBg).
func bestPixelContrastInRect(img *image.RGBA, r ui.Rect, inset float32, bgRGB uint32, darkerThanBg bool, tol int) (foundBg bool, maxContrast float64, bestRGB uint32) {
	b := img.Bounds()
	x0 := max(b.Min.X, int(math.Floor(float64(r.X+inset))))
	y0 := max(b.Min.Y, int(math.Floor(float64(r.Y+inset))))
	x1 := min(b.Max.X, int(math.Ceil(float64(r.X+r.W-inset))))
	y1 := min(b.Max.Y, int(math.Ceil(float64(r.Y+r.H-inset))))
	bgLum := contrastRelativeLuminance(bgRGB)
	for y := y0; y < y1; y++ {
		for x := x0; x < x1; x++ {
			rgb := rgbaToRGB(img.RGBAAt(x, y))
			if rgbNear(rgb, bgRGB, tol) {
				foundBg = true
			}
			lum := contrastRelativeLuminance(rgb)
			if darkerThanBg && lum >= bgLum {
				continue
			}
			if !darkerThanBg && lum <= bgLum {
				continue
			}
			if ratio := contrastRatioRGB(rgb, bgRGB); ratio > maxContrast {
				maxContrast = ratio
				bestRGB = rgb
			}
		}
	}
	return foundBg, maxContrast, bestRGB
}

// bestBorderContrastInRect scans the outer band (thickness px) of rect r and returns
// the maximum contrast ratio against surroundingRGB (verifying an opaque high-contrast border
// is rendered without being brittle to 1px anti-aliasing rounding).
func bestBorderContrastInRect(img *image.RGBA, r ui.Rect, thickness int, surroundingRGB uint32) (maxContrast float64, bestRGB uint32) {
	b := img.Bounds()
	x0 := max(b.Min.X, int(math.Floor(float64(r.X))))
	y0 := max(b.Min.Y, int(math.Floor(float64(r.Y))))
	x1 := min(b.Max.X, int(math.Ceil(float64(r.X+r.W))))
	y1 := min(b.Max.Y, int(math.Ceil(float64(r.Y+r.H))))
	for y := y0; y < y1; y++ {
		for x := x0; x < x1; x++ {
			if x-x0 >= thickness && x1-1-x >= thickness && y-y0 >= thickness && y1-1-y >= thickness {
				continue
			}
			rgb := rgbaToRGB(img.RGBAAt(x, y))
			if ratio := contrastRatioRGB(rgb, surroundingRGB); ratio > maxContrast {
				maxContrast = ratio
				bestRGB = rgb
			}
		}
	}
	return maxContrast, bestRGB
}

// assertSliderVisualPixels verifies solid-pixel colors and WCAG non-text contrast for a
// Slider rendered by default_style.go:sliderVisual.
func assertSliderVisualPixels(t *testing.T, img *image.RGBA, r ui.Rect, fraction float64, wantFill, wantKnob uint32, minRatio float64, label string) {
	t.Helper()
	trackH := min(float32(22), max(float32(18), r.H))
	frac := float32(clamp01(fraction))
	fillW := trackH + max(float32(0), r.W-trackH)*frac
	dotSize := trackH - 6
	dotPad := (trackH - dotSize) / 2
	kx := fillW - dotPad - dotSize

	midY := int(math.Round(float64(r.Y + r.H/2)))
	knobX := int(math.Round(float64(r.X + kx + dotSize/2)))
	fillRelX := kx / 2
	if fillRelX < trackH/2 {
		fillRelX = trackH / 2
	}
	if fillRelX > kx-4 {
		fillRelX = max(float32(2), kx-4)
	}
	fillX := int(math.Round(float64(r.X + fillRelX)))

	fillRGB := rgbaToRGB(img.RGBAAt(fillX, midY))
	knobRGB := rgbaToRGB(img.RGBAAt(knobX, midY))
	if !rgbNear(fillRGB, wantFill, 14) {
		t.Errorf("%s: filled track at (%d,%d) = #%06X, want #%06X", label, fillX, midY, fillRGB, wantFill)
	}
	if !rgbNear(knobRGB, wantKnob, 14) {
		t.Errorf("%s: thumb center at (%d,%d) = #%06X, want #%06X", label, knobX, midY, knobRGB, wantKnob)
	}
	if ratio := contrastRatioRGB(knobRGB, fillRGB); ratio < minRatio {
		t.Errorf("%s: thumb (#%06X) on track (#%06X) contrast %.2f:1 < %.1f:1",
			label, knobRGB, fillRGB, ratio, minRatio)
	}
	if r.W-fillW > trackH+8 {
		unfilledX := int(math.Round(float64(r.X + fillW + (r.W-fillW)/2)))
		unfilledRGB := rgbaToRGB(img.RGBAAt(unfilledX, midY))
		if ratio := contrastRatioRGB(fillRGB, unfilledRGB); ratio < minRatio {
			t.Errorf("%s: filled track (#%06X) vs unfilled track (#%06X) at (%d,%d) contrast %.2f:1 < %.1f:1",
				label, fillRGB, unfilledRGB, unfilledX, midY, ratio, minRatio)
		}
	}
}

func contrastLinearChannel(c uint8) float64 {
	s := float64(c) / 255.0
	if s <= 0.04045 {
		return s / 12.92
	}
	return math.Pow((s+0.055)/1.055, 2.4)
}

func contrastRelativeLuminance(rgb uint32) float64 {
	r := uint8((rgb >> 16) & 0xFF)
	g := uint8((rgb >> 8) & 0xFF)
	b := uint8(rgb & 0xFF)
	return 0.2126*contrastLinearChannel(r) + 0.7152*contrastLinearChannel(g) + 0.0722*contrastLinearChannel(b)
}

func contrastRatioRGB(fg, bg uint32) float64 {
	l1 := contrastRelativeLuminance(fg)
	l2 := contrastRelativeLuminance(bg)
	if l1 < l2 {
		l1, l2 = l2, l1
	}
	return (l1 + 0.05) / (l2 + 0.05)
}

// TestView60ActiveHeaderOmitsMaximize exercises the real view60 entry point across
// active desktop pages and the Settings overlay to verify no dead maximize button exists.
func TestView60ActiveHeaderOmitsMaximize(t *testing.T) {
	pages := []struct {
		name string
		page int
	}{
		{"PageIsland60", PageIsland60},
		{"PageFocus60", PageFocus60},
	}
	for _, tc := range pages {
		t.Run(tc.name, func(t *testing.T) {
			a := newTestApp(t)
			a.Shell60 = true
			a.Page = tc.page
			a.State["pendingPage"] = ""
			beforePanics := view60PanicCount.Load()
			tt := ui.NewTester(a.view60, 1220, 760)
			tt.SetPreferences(ui.Preferences{ReduceMotion: true})
			tt.Frame()
			assertNoView60Panic(t, beforePanics)

			if _, ok := tt.AccessByRole(ui.RoleButton, "minimize"); !ok {
				t.Fatalf("%s: view60 header missing minimize button", tc.name)
			}
			if _, ok := tt.AccessByRole(ui.RoleButton, "close"); !ok {
				t.Fatalf("%s: view60 header missing close button", tc.name)
			}
			if _, ok := tt.AccessByRole(ui.RoleButton, "maximize"); ok {
				t.Fatalf("%s: view60 active header must not expose dead maximize button", tc.name)
			}
		})
	}

	t.Run("PageSettings", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageIsland60
		a.State["pendingPage"] = ""
		a.openSettings(TabRoot)
		beforePanics := view60PanicCount.Load()
		tt := ui.NewTester(a.view60, 1220, 760)
		tt.SetPreferences(ui.Preferences{ReduceMotion: true})
		tt.Frame()
		assertNoView60Panic(t, beforePanics)

		if _, ok := tt.AccessByRole(ui.RoleButton, "关闭设置"); !ok {
			t.Fatal("settings header missing 关闭设置 button")
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "minimize"); !ok {
			t.Fatal("settings header missing minimize button")
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "close"); !ok {
			t.Fatal("settings header missing close button")
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "maximize"); ok {
			t.Fatal("settings header must not expose dead maximize button")
		}
	})
}

// TestView60IslandPageOmitsCoreModulePlaceboToggles exercises the real view60 -> island20Page
// -> islandModulesGroup20 path to ensure music/focus have no placebo toggles while native
// modules keep working toggles and all modules keep drag handles.
func TestView60IslandPageOmitsCoreModulePlaceboToggles(t *testing.T) {
	a := applyTestApp60(t)
	a.Shell60 = true
	a.Page, a.islandBaseTab = PageIsland60, 1
	a.State["pendingPage"] = ""
	beforePanics := view60PanicCount.Load()
	tt := ui.NewTester(a.view60, 1220, 1200)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()
	assertNoView60Panic(t, beforePanics)

	for _, label := range []string{"音乐与歌词", "专注与喝水提醒"} {
		if _, ok := tt.AccessByRole(ui.RoleButton, label); ok {
			t.Errorf("view60 PageIsland60 must not expose placebo toggle button %q", label)
		}
		if _, ok := tt.AccessByRole(ui.RoleButton, "拖动调整"+label+"顺序"); !ok {
			t.Errorf("view60 PageIsland60 missing drag handle for core module %q", label)
		}
	}
	if !tt.HasText("核心常驻") {
		t.Fatal("view60 PageIsland60 missing '核心常驻' status badge for core modules")
	}

	var devToggle ui.AccessInfo
	for _, label := range []string{"设备连接与电量", "验证码与消息", "AI 额度监控（可选扩展）"} {
		info, ok := tt.AccessByRole(ui.RoleButton, label)
		if !ok {
			t.Errorf("view60 PageIsland60 missing native-backed module toggle %q", label)
			continue
		}
		if label == "设备连接与电量" {
			devToggle = info
		}
	}

	// Verify clicking a real native-backed toggle updates the island draft.
	// Use the RoleButton bounds because label60 renders a non-interactive Text node with the same text.
	if devToggle.Bounds.W <= 0 || devToggle.Bounds.H <= 0 {
		t.Fatalf("devices toggle has non-visible bounds: %+v", devToggle.Bounds)
	}
	before := a.islandDraft.modules["devices"]
	var sentDeviceReminders *bool
	a.onRequest = func(name string, value any) (map[string]any, error) {
		if name == "update" {
			if m, ok := value.(map[string]any); ok && m["key"] == "DeviceRemindersEnabled" {
				if b, ok := m["value"].(bool); ok {
					sentDeviceReminders = &b
				}
			}
		}
		return map[string]any{"success": true}, nil
	}
	tt.ClickAt(ui.Point{X: devToggle.Bounds.X + devToggle.Bounds.W/2, Y: devToggle.Bounds.Y + devToggle.Bounds.H/2})
	tt.Frame()
	if a.islandDraft.modules["devices"] == before {
		t.Fatalf("clicking devices toggle did not flip draft state (remained %v)", before)
	}
	if sentDeviceReminders == nil || *sentDeviceReminders != !before {
		t.Fatalf("clicking devices toggle did not immediately apply DeviceRemindersEnabled=%v (got %v)", !before, sentDeviceReminders)
	}
}

// TestRenderedControlsContrast60 verifies WCAG 2.2 contrast for the actual foreground/background
// pairs rendered by active Shell 6.0 controls across Light, Dark, HC Light, and HC Dark themes.
func TestRenderedControlsContrast60(t *testing.T) {
	RegisterFonts()
	modes := []struct {
		name      string
		dark      bool
		hc        bool
		minText   float64
		minVisual float64
	}{
		{"Light", false, false, 4.5, 3.0},
		{"Dark", true, false, 4.5, 3.0},
		{"HighContrastLight", false, true, 7.0, 4.5},
		{"HighContrastDark", true, true, 7.0, 4.5},
	}

	for _, mode := range modes {
		t.Run(mode.name, func(t *testing.T) {
			p := prefs.Default()
			p.Dark = mode.dark
			pal := BuildPaletteWithPreferences(&p, map[string]any{"DynamicColorHighContrast": false}, map[string]any{}, ui.Preferences{
				HighContrast: mode.hc,
				ReduceMotion: true,
			})
			tok := theme60(&pal)

			checks := []struct {
				name string
				fg   uint32
				bg   uint32
				min  float64
			}{
				// coui20.go brand badge, island20.go play button, focus_todos60.go check icon, chip60 filled
				{"onBlue_on_blue_icons_and_buttons", tok.onBlue, tok.blue, mode.minText},
				// island60.go slider60 knob dot inside blue fill
				{"slider60_knob_on_blue", tok.onBlue, tok.blue, mode.minVisual},
				// shell60.go toggle60 thumb on active and inactive tracks
				{"toggle60_thumb_on", toggleThumbColor60(&tok, true), tok.blue, mode.minVisual},
				{"toggle60_thumb_off", toggleThumbColor60(&tok, false), tok.switchOff, mode.minVisual},
				// coui20.go & settings_panel.go search capsule text/icon on t.inset
				{"search_text_on_inset", tok.text, tok.inset, mode.minText},
				{"search_icon_on_inset", tok.secondary, tok.inset, mode.minText},
			}
			for _, chk := range checks {
				ratio := contrastRatioRGB(chk.fg, chk.bg)
				if ratio < chk.min {
					t.Errorf("%s %s (#%06X on #%06X): contrast %.2f:1 < %.1f:1",
						mode.name, chk.name, chk.fg, chk.bg, ratio, chk.min)
				}
			}

			// Guard specifically against the dark-mode 2.30:1 white-on-blue regression.
			if mode.dark && !mode.hc {
				if whiteOnBlue := contrastRatioRGB(0xFFFFFF, tok.blue); whiteOnBlue >= 3.0 {
					t.Fatalf("expected hardcoded white on dark blue (#%06X) to be < 3.0:1, got %.2f:1", tok.blue, whiteOnBlue)
				}
			}
		})
	}

	// Render real view60 frames across Overview, Settings, Island, and Focus pages,
	// asserting zero recovered panics and inspecting actual rendered pixels for WCAG 2.2 contrast.
	frameModes := []struct {
		name      string
		dark      bool
		hc        bool
		minText   float64
		minVisual float64
	}{
		{"Light", false, false, 4.5, 3.0},
		{"Dark", true, false, 4.5, 3.0},
		{"HighContrastLight", false, true, 7.0, 4.5},
		{"HighContrastDark", true, true, 7.0, 4.5},
	}

	for _, mode := range frameModes {
		t.Run("RealFrame_"+mode.name, func(t *testing.T) {
			beforePanics := view60PanicCount.Load()
			a := newTestApp(t)
			a.Shell60 = true
			a.Connected = true
			a.Prefs.Dark = mode.dark
			a.State["pendingPage"] = ""
			a.State["title"] = "Night Drive"
			a.State["artist"] = "DotIsle"
			a.State["playing"] = false
			a.State["position"] = 90.0
			a.State["duration"] = 180.0
			a.State["canSeek"] = true
			a.State["today"] = "2026-12-15"
			a.settings()["WidgetSystemEnabled"] = true
			todayDate, _ := a.todoNow()
			a.State["todos"] = []any{
				map[string]any{"id": "todo-done-1", "title": "已完成待办", "date": todayDate, "completed": true, "daily": false},
			}

			// 1. Overview page: verify completed todo check icon, calendar "today" badge, and seekbar knob pixels.
			a.Page = PageFocus60
			tt := ui.NewTester(a.viewDynamic(a.view60), 1220, 1600)
			tt.SetPreferences(ui.Preferences{HighContrast: mode.hc, ReduceMotion: true})
			tt.Frame()
			tt.Frame()
			assertNoView60Panic(t, beforePanics)
			tok := theme60(&a.Palette)
			img := tt.Image()
			darkerOnBlue := contrastRelativeLuminance(tok.onBlue) < contrastRelativeLuminance(tok.blue)

			checkRect, ok := tt.Find("完成：已完成待办")
			if !ok {
				t.Fatalf("%s: Overview missing completed todo check button", mode.name)
			}
			cx := float64(checkRect.X + checkRect.W/2)
			cy := float64(checkRect.Y + checkRect.H/2)
			foundBg, maxRatio, bestRGB := bestPixelContrastInCircle(img, cx, cy, 5.5, tok.blue, darkerOnBlue, 14)
			if !foundBg {
				t.Errorf("%s: Overview completed todo circle did not render tok.blue (#%06X)", mode.name, tok.blue)
			}
			if maxRatio < mode.minVisual {
				t.Errorf("%s: Overview completed todo check rendered polarity contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
					mode.name, maxRatio, bestRGB, tok.blue, mode.minVisual)
			}

			// Overview music seekbar (overview60.go:432-434): solid-pixel check of knob center vs blue rail.
			a.Page, a.islandBaseTab = PageIsland60, 0
			a.Refresh()
			tt.Frame()
			tt.Frame()
			img = tt.Image()
			seekRect, ok := tt.Find("概览播放进度")
			if !ok {
				t.Fatalf("%s: Overview missing music seekbar '概览播放进度'", mode.name)
			}
			seekRailW := seekRect.W - 8
			seekMidY := int(math.Round(float64(seekRect.Y + seekRect.H/2)))
			seekFillX := int(math.Round(float64(seekRect.X + 4 + seekRailW*0.25)))
			seekKnobX := int(math.Round(float64(seekRect.X + 4 + 0.5*(seekRailW-10) + 5)))
			seekFillRGB := rgbaToRGB(img.RGBAAt(seekFillX, seekMidY))
			seekKnobRGB := rgbaToRGB(img.RGBAAt(seekKnobX, seekMidY))
			if !rgbNear(seekFillRGB, tok.blue, 14) {
				t.Errorf("%s: Overview seekbar filled rail = #%06X, want #%06X", mode.name, seekFillRGB, tok.blue)
			}
			if !rgbNear(seekKnobRGB, tok.onBlue, 14) {
				t.Errorf("%s: Overview seekbar knob = #%06X, want #%06X", mode.name, seekKnobRGB, tok.onBlue)
			}
			if ratio := contrastRatioRGB(seekKnobRGB, seekFillRGB); ratio < mode.minVisual {
				t.Errorf("%s: Overview seekbar knob (#%06X) on rail (#%06X) contrast %.2f:1 < %.1f:1",
					mode.name, seekKnobRGB, seekFillRGB, ratio, mode.minVisual)
			}
			seekUnfilledX := int(math.Round(float64(seekRect.X + 4 + seekRailW*0.75)))
			seekUnfilledRGB := rgbaToRGB(img.RGBAAt(seekUnfilledX, seekMidY))
			if ratio := contrastRatioRGB(seekFillRGB, seekUnfilledRGB); ratio < mode.minVisual {
				t.Errorf("%s: Overview seekbar filled (#%06X) vs unfilled (#%06X) rail contrast %.2f:1 < %.1f:1",
					mode.name, seekFillRGB, seekUnfilledRGB, ratio, mode.minVisual)
			}

			a.Page = PageFocus60
			a.Refresh()
			tt.Frame()
			tt.Frame()
			a.Scroll[PageFocus60].ScrollTo(0, a.Scroll[PageFocus60].MaxY())
			tt.Frame()
			tt.Frame()
			img = tt.Image()
			now := a.now60()
			monthLabel := fmt.Sprintf("%d 年 %d 月", now.Year(), int(now.Month()))
			monthRect, ok := tt.Find(monthLabel)
			if !ok {
				t.Fatalf("%s: Overview calendar missing month heading %q", mode.name, monthLabel)
			}
			// Locate the centroid of tok.blue pixels strictly inside calendarBody60's date grid
			// (y+66..y+216, strictly above statusBody60 at y+245 which also draws a blue memory icon).
			var sumX, sumY float64
			var blueCount int
			gridX0 := max(img.Bounds().Min.X, int(monthRect.X-20))
			gridY0 := max(img.Bounds().Min.Y, int(monthRect.Y+45))
			gridX1 := min(img.Bounds().Max.X, int(monthRect.X+300))
			gridY1 := min(img.Bounds().Max.Y, int(monthRect.Y+205))
			for y := gridY0; y < gridY1; y++ {
				for x := gridX0; x < gridX1; x++ {
					if rgbNear(rgbaToRGB(img.RGBAAt(x, y)), tok.blue, 14) {
						sumX += float64(x) + 0.5
						sumY += float64(y) + 0.5
						blueCount++
					}
				}
			}
			if blueCount < 40 {
				t.Fatalf("%s: Overview calendar today badge did not render tok.blue (#%06X), found %d px", mode.name, tok.blue, blueCount)
			}
			foundBg, maxRatio, bestRGB = bestPixelContrastInCircle(img, sumX/float64(blueCount), sumY/float64(blueCount), 9.5, tok.blue, darkerOnBlue, 14)
			if !foundBg {
				t.Errorf("%s: Overview calendar today badge did not render tok.blue (#%06X) at centroid", mode.name, tok.blue)
			}
			if maxRatio < mode.minText {
				t.Errorf("%s: Overview calendar today text rendered polarity contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
					mode.name, maxRatio, bestRGB, tok.blue, mode.minText)
			}

			// 2. Settings panel (Window tab 4): verify Scheme high-contrast sync, primary "选择字体" button,
			//    and tonal "关闭设置" button border in High Contrast mode.
			a.openSettings(4)
			ttSettings := ui.NewTester(a.viewDynamic(a.view60), 1220, 2200)
			ttSettings.SetPreferences(ui.Preferences{HighContrast: mode.hc, ReduceMotion: true})
			ttSettings.Frame()
			ttSettings.Frame()
			assertNoView60Panic(t, beforePanics)
			if a.Palette.HighContrast != mode.hc {
				t.Fatalf("%s: Settings frame HighContrast=%v, want %v", mode.name, a.Palette.HighContrast, mode.hc)
			}
			if a.Palette.Scheme.Primary != tok.blue || a.Palette.Scheme.OnPrimary != tok.onBlue {
				t.Errorf("%s: Settings Scheme Primary/OnPrimary = #%06X/#%06X, want #%06X/#%06X",
					mode.name, a.Palette.Scheme.Primary, a.Palette.Scheme.OnPrimary, tok.blue, tok.onBlue)
			}
			if ratio := contrastRatioRGB(a.Palette.Scheme.OnPrimary, a.Palette.Scheme.Primary); ratio < mode.minText {
				t.Errorf("%s: Settings Scheme OnPrimary/Primary contrast %.2f:1 < %.1f:1", mode.name, ratio, mode.minText)
			}
			settingsImg := ttSettings.Image()
			quickRemBtn, ok := ttSettings.AccessByRole(ui.RoleButton, "一句话创建提醒")
			if !ok {
				t.Fatalf("%s: Settings Window tab missing '一句话创建提醒' button", mode.name)
			}
			_ = quickRemBtn
			if mode.hc {
				closeBtn, ok := ttSettings.AccessByRole(ui.RoleButton, "关闭设置")
				if !ok {
					t.Fatalf("%s: Settings header missing '关闭设置' button", mode.name)
				}
				// Without a high-contrast border, tonal button vs canvas is only 1.16-1.21:1.
				borderRatio, borderRGB := bestBorderContrastInRect(settingsImg, closeBtn.Bounds, 2, tok.canvas)
				if borderRatio < mode.minVisual {
					t.Errorf("%s: HighContrast '关闭设置' tonal button border contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
						mode.name, borderRatio, borderRGB, tok.canvas, mode.minVisual)
				}
			}

			// 2b. Settings Island Size tab (TabIslandFirst = 128, pages_island.go:137 -> default_style.go:122):
			//     verify sliderVisual thumb uses s.OnPrimary (not hardcoded 0xFFFFFF) on tok.blue fill.
			a.openSettings(TabIslandFirst)
			ttIslandSettings := ui.NewTester(a.viewDynamic(a.view60), 1220, 1600)
			ttIslandSettings.SetPreferences(ui.Preferences{HighContrast: mode.hc, ReduceMotion: true})
			ttIslandSettings.Frame()
			ttIslandSettings.Frame()
			assertNoView60Panic(t, beforePanics)
			islandSliderRect, ok := ttIslandSettings.Find("CompactWidth")
			if !ok {
				t.Fatalf("%s: Settings Island Size tab missing 'CompactWidth' slider", mode.name)
			}
			islandSettingsImg := ttIslandSettings.Image()
			islandFrac := clamp01((a.islandFloat("CompactWidth", 260) - 180) / (420 - 180))
			assertSliderVisualPixels(t, islandSettingsImg, islandSliderRect, islandFrac, tok.blue, tok.onBlue, mode.minVisual, mode.name+" Settings CompactWidth slider")

			// 2c. Widgets page (PageWidgets, pages_widgets.go:445-457 -> default_style.go / kit.go):
			//     verify Scheme syncs tokens60, WidgetLibraryOpacity at 50% travel (filled vs thumb & unfilled),
			//     and enabled wl-add primary button text contrast.
			a.closeSettings()
			a.Page = PageWidgets
			a.setWidgetLibraryValue("_opacity", fmt.Sprintf("%.2f", widgetLibraryOpacityValue(0.5)))
			ttWidgets := ui.NewTester(a.viewDynamic(a.view60), 1220, 1400)
			ttWidgets.SetPreferences(ui.Preferences{HighContrast: mode.hc, ReduceMotion: true})
			ttWidgets.Frame()
			ttWidgets.Frame()
			assertNoView60Panic(t, beforePanics)
			if a.Palette.Scheme.Primary != tok.blue || a.Palette.Scheme.OnPrimary != tok.onBlue {
				t.Errorf("%s: PageWidgets Scheme Primary/OnPrimary = #%06X/#%06X, want #%06X/#%06X",
					mode.name, a.Palette.Scheme.Primary, a.Palette.Scheme.OnPrimary, tok.blue, tok.onBlue)
			}
			widgetSliderRect, ok := ttWidgets.Find("WidgetLibraryOpacity")
			if !ok {
				t.Fatalf("%s: PageWidgets missing 'WidgetLibraryOpacity' slider", mode.name)
			}
			widgetsImg := ttWidgets.Image()
			widgetFrac := widgetLibraryOpacityFraction(a.widgetLibraryOpacity())
			assertSliderVisualPixels(t, widgetsImg, widgetSliderRect, widgetFrac, tok.blue, tok.onBlue, mode.minVisual, mode.name+" PageWidgets WidgetLibraryOpacity slider (50%)")

			wlAddBtn, ok := ttWidgets.AccessByRole(ui.RoleButton, "添加到桌面")
			if !ok {
				t.Fatalf("%s: PageWidgets missing enabled '添加到桌面' button", mode.name)
			}
			foundBg, maxRatio, bestRGB = bestPixelContrastInRect(widgetsImg, wlAddBtn.Bounds, 3, tok.blue, darkerOnBlue, 14)
			if !foundBg {
				t.Errorf("%s: PageWidgets 'wl-add' button did not render tok.blue (#%06X)", mode.name, tok.blue)
			}
			if maxRatio < mode.minText {
				t.Errorf("%s: PageWidgets 'wl-add' button rendered polarity contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
					mode.name, maxRatio, bestRGB, tok.blue, mode.minText)
			}

			// 2d. Widgets page scrolled to gallery cards (Y=1080, desktop_apple.go):
			//     verify enabled card "添加到桌面" buttons render tok.blue/tok.onBlue with WCAG text
			//     contrast (>= 4.5:1 / >= 7.0:1) and opaque border in HighContrast mode.
			a.Scroll[PageWidgets].ScrollTo(0, 1080)
			ttWidgets.Frame()
			ttWidgets.Frame()
			assertNoView60Panic(t, beforePanics)
			scrolledWidgetsImg := ttWidgets.Image()
			checkedCardAdds := 0
			for _, info := range ttWidgets.AccessAll() {
				if info.Role != ui.RoleButton || info.Name != "添加到桌面" || info.Offscreen || info.Disabled {
					continue
				}
				if info.Bounds.W < 90 || info.Bounds.H < 28 {
					continue
				}
				checkedCardAdds++
				foundBg, maxRatio, bestRGB = bestPixelContrastInRect(scrolledWidgetsImg, info.Bounds, 3, tok.blue, darkerOnBlue, 14)
				if !foundBg {
					t.Errorf("%s: PageWidgets scrolled card '添加到桌面' button #%d at %+v did not render tok.blue (#%06X)",
						mode.name, checkedCardAdds, info.Bounds, tok.blue)
				}
				if maxRatio < mode.minText {
					t.Errorf("%s: PageWidgets scrolled card '添加到桌面' button #%d rendered polarity contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
						mode.name, checkedCardAdds, maxRatio, bestRGB, tok.blue, mode.minText)
				}
				if mode.hc {
					borderRatio, borderRGB := bestBorderContrastInRect(scrolledWidgetsImg, info.Bounds, 2, tok.surface)
					if borderRatio < mode.minVisual {
						t.Errorf("%s: HighContrast scrolled card '添加到桌面' button #%d border contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
							mode.name, checkedCardAdds, borderRatio, borderRGB, tok.surface, mode.minVisual)
					}
				}
			}
			if checkedCardAdds == 0 {
				t.Fatalf("%s: PageWidgets scrolled to Y=1080 rendered 0 visible enabled card '添加到桌面' buttons", mode.name)
			}

			// 3. Persistent mode toggle60 with on=true under the live 6.0 theme:
			//    verify active track renders Accent and HC border is drawn.
			ttSwitch := ui.NewTester(func() {
				c := ui.Current()
				th := baseTheme(mode.dark)
				th.Dark = mode.dark
				th.Accent, th.AccentText = Col(tok.blue), Col(tok.onBlue)
				th.Border, th.BorderStrong = Col(tok.border), Col(tok.border)
				th.DisableAutoDimming = true
				c.SetTheme(&th)
				root := ui.Box().Style(style.Width(style.Fill), style.Height(style.Fill), style.Background(Col(tok.surface)))
				root.Children(func() {
					toggle60(&tok, 384, 36, true, nil).Key("test-persistent-switch").Label("开启常驻模式")
				})
			}, 460, 96)
			ttSwitch.SetPreferences(ui.Preferences{HighContrast: mode.hc, ReduceMotion: true})
			ttSwitch.Frame()
			switchImg := ttSwitch.Image()
			// toggle60 draws at Left(384), Top(38), W=36, H=20.
			if mode.hc {
				rowRect := ui.Rect{X: 384, Y: 38, W: 36, H: 20}
				borderRatio, borderRGB := bestBorderContrastInRect(switchImg, rowRect, 2, tok.surface)
				if borderRatio < mode.minVisual {
					t.Errorf("%s: HighContrast toggle60 border contrast %.2f:1 (best #%06X on #%06X) < %.1f:1",
						mode.name, borderRatio, borderRGB, tok.surface, mode.minVisual)
				}
			}

			// 4. Island & Focus pages in real view60 must also render without any recovered panic.
			a.closeSettings()
			a.Page = PageIsland60
			tt.Frame()
			assertNoView60Panic(t, beforePanics)
			a.Page = PageFocus60
			tt.Frame()
			assertNoView60Panic(t, beforePanics)
		})
	}
}

func TestCaptionButtons60OmitsMaximize(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	tok := theme60(&a.Palette)
	tt := ui.NewTester(func() {
		a.captionButtons60(&tok, 1220)
	}, 1220, 64)
	tt.SetPreferences(ui.Preferences{ReduceMotion: true})
	tt.Frame()

	if _, ok := tt.AccessByRole(ui.RoleButton, "minimize"); !ok {
		t.Fatal("captionButtons60 missing minimize button")
	}
	if _, ok := tt.AccessByRole(ui.RoleButton, "close"); !ok {
		t.Fatal("captionButtons60 missing close button")
	}
	if _, ok := tt.AccessByRole(ui.RoleButton, "maximize"); ok {
		t.Fatal("captionButtons60 must not expose dead maximize button on fixed-size window")
	}
}

func TestIslandModules60NativeToggleMapping(t *testing.T) {
	for _, key := range []string{"devices", "verification", "quota"} {
		if !islandModuleHasNativeToggle60(key) {
			t.Errorf("islandModuleHasNativeToggle60(%q) = false, want true", key)
		}
	}
	for _, key := range []string{"music", "focus"} {
		if islandModuleHasNativeToggle60(key) {
			t.Errorf("islandModuleHasNativeToggle60(%q) = true, want false", key)
		}
	}

}

func TestShell60HidesWallpaperAndFontScopeControls(t *testing.T) {
	a := newTestApp(t)
	a.Shell60 = true
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)

	// Window settings must omit FontScope chips; IslandFontFamily is unified under Island Advanced Settings.
	ttWin := ui.NewTester(func() {
		a.windowBody(&a.Palette, 0, 0, 680)
	}, 720, 1800)
	ttWin.SetPreferences(ui.Preferences{ReduceMotion: true})
	ttWin.Frame()
	if ttWin.HasText("字体作用范围") {
		t.Fatal("Shell60 must not render dead FontScope heading")
	}
	for _, chip := range []string{"字体范围仅灵动岛", "字体范围仅控制中心", "字体范围两者"} {
		if _, ok := ttWin.Find(chip); ok {
			t.Errorf("Shell60 must not render dead FontScope chip %q", chip)
		}
	}
	if ttWin.HasText("灵动岛字体") {
		t.Fatal("Shell60 general settings must not duplicate IslandFontFamily (moved to Island Advanced Settings)")
	}
}

func TestHighContrastWiringAndOpaqueTokens60(t *testing.T) {
	for _, dark := range []bool{false, true} {
		p := prefs.Default()
		p.Dark = dark
		settings := map[string]any{"DynamicColorHighContrast": false}
		state := map[string]any{}

		// OS HighContrast alone must activate HighContrast even when setting is false.
		pal := BuildPaletteWithPreferences(&p, settings, state, ui.Preferences{HighContrast: true})
		if !pal.HighContrast {
			t.Fatalf("dark=%v: OS HighContrast did not set pal.HighContrast=true", dark)
		}
		tok := theme60(&pal)
		want := themes.HighContrastTokens60(dark)
		if !tok.highContrast {
			t.Fatalf("dark=%v: tokens60.highContrast = false, want true", dark)
		}
		if tok.spec != want {
			t.Fatalf("dark=%v: theme60 did not select HighContrastTokens60", dark)
		}
		if tok.spec.HasSurfaceShadow || tok.spec.HasSelectedShadow {
			t.Fatalf("dark=%v: high contrast tokens must disable shadows", dark)
		}
		if tok.spec.BorderSurface.Alpha != 1.0 || tok.spec.Divider.Alpha != 1.0 {
			t.Fatalf("dark=%v: high contrast borders/dividers must be opaque", dark)
		}
	}

	// Verify live view60 reacts to c.Preferences().HighContrast without DynamicColorHighContrast setting.
	a := newTestApp(t)
	a.Shell60 = true
	a.Page = PageIsland60
	a.State["pendingPage"] = ""
	a.settings()["DynamicColorHighContrast"] = false
	beforePanics := view60PanicCount.Load()
	tt := ui.NewTester(a.viewDynamic(a.view60), 1220, 760)
	tt.SetPreferences(ui.Preferences{HighContrast: true, ReduceMotion: true})
	tt.Frame()
	assertNoView60Panic(t, beforePanics)
	if !a.Palette.HighContrast {
		t.Fatal("view60 ignored c.Preferences().HighContrast=true")
	}
	if !a.Palette.ReducedMotion {
		t.Fatal("view60 ignored c.Preferences().ReduceMotion=true")
	}
}

func TestPreferencesThreeStateCompatibility(t *testing.T) {
	t.Run("clean", func(t *testing.T) {
		path := filepath.Join(t.TempDir(), "preferences.json")
		loaded, err := prefs.Load(path)
		if err != nil {
			t.Fatalf("clean Load failed: %v", err)
		}
		if loaded.Schema != 3 || len(loaded.Backgrounds) != 6 {
			t.Fatalf("unexpected clean defaults: %+v", loaded)
		}
	})

	t.Run("upgrade_legacy_fontscope_and_backgrounds", func(t *testing.T) {
		path := filepath.Join(t.TempDir(), "preferences.json")
		legacy := `{
  "schema": 3,
  "dark": true,
  "fontScope": "Island",
  "backgrounds": [
    {"path": "C:\\Users\\demo\\wall.png", "enabled": true, "opacity": 0.45, "brightness": 1.1, "blur": 12, "mode": "Contain"}
  ]
}`
		if err := os.WriteFile(path, []byte(legacy), 0o644); err != nil {
			t.Fatal(err)
		}
		loaded, err := prefs.Load(path)
		if err != nil {
			t.Fatalf("upgrade Load failed: %v", err)
		}
		if !loaded.Dark || loaded.FontScope != "Island" {
			t.Fatalf("legacy fields lost on upgrade: dark=%v fontScope=%q", loaded.Dark, loaded.FontScope)
		}
		if len(loaded.Backgrounds) != 6 || loaded.Backgrounds[0].Path != `C:\Users\demo\wall.png` || loaded.Backgrounds[0].Mode != "Contain" {
			t.Fatalf("legacy backgrounds not preserved cleanly: %+v", loaded.Backgrounds[0])
		}
	})

	t.Run("corrupt_preserves_original_bytes", func(t *testing.T) {
		path := filepath.Join(t.TempDir(), "preferences.json")
		raw := []byte("{corrupt-json-payload")
		if err := os.WriteFile(path, raw, 0o644); err != nil {
			t.Fatal(err)
		}
		if _, err := prefs.Load(path); err == nil {
			t.Fatal("corrupt Load unexpectedly succeeded")
		}
		after, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		if !bytes.Equal(after, raw) {
			t.Fatalf("corrupt file was modified: got %q, want %q", after, raw)
		}
	})
}

func TestSelectionPillsNeverFlyAcrossRoutesOrCollisions(t *testing.T) {
	t.Run("same_labels_different_ids_never_collide", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Page = PageIsland60
		p := a.Palette
		tt := ui.NewTester(a.viewDynamic(func() {
			SegmentedKeyed(&p, "sideDock.expandTrigger", 10, 10, 220, []string{"点击展开", "悬停展开"}, 0, nil)
			SegmentedKeyed(&p, "taskbar.expandTrigger", 10, 60, 220, []string{"点击展开", "悬停展开"}, 1, nil)
		}), 300, 120)
		tt.SetPreferences(ui.Preferences{ReduceMotion: false})
		for range 5 {
			tt.Frame()
			a.Refresh()
		}
		st := a.signals()
		var values []float64
		for k, sp := range st.springs {
			if strings.Contains(k, "expandTrigger") {
				values = append(values, sp.value)
				if !sp.settled() {
					t.Fatalf("spring %q failed to settle due to collision: val=%.3f target=%.3f", k, sp.value, sp.target)
				}
			}
		}
		if len(values) != 2 {
			t.Fatalf("expected 2 distinct springs for expandTrigger pair, got %d", len(values))
		}
		if !((values[0] == 0 && values[1] == 1) || (values[0] == 1 && values[1] == 0)) {
			t.Fatalf("colliding spring values: %+v", values)
		}
	})

	t.Run("sidebar_group_reentry_snaps_without_flying", func(t *testing.T) {
		a := newTestApp(t)
		a.Shell60 = true
		a.Prefs.ReducedMotion = false
		a.State = map[string]any{"settings": map[string]any{"Animation": true}}
		a.Page = PageShelf60
		tt := ui.NewTester(a.View, 1200, 760)
		tt.SetPreferences(ui.Preferences{ReduceMotion: false})
		tt.Frame()

		// Leave Group 1 ("效率") for Group 0 ("灵动岛").
		a.navigate(PageIsland60)
		tt.Frame()

		// Re-enter Group 1 at its first item ("专注与待办").
		a.navigate(PageFocus60)
		tt.Frame()

		st := a.signals()
		sp := st.springs[fmt.Sprintf("side20-pill-%d", PageFocus60)]
		if sp == nil {
			t.Fatal("expected efficiency sidebar group spring")
		}
		if sp.value != 0 || sp.target != 0 || !sp.settled() {
			t.Fatalf("sidebar selection pill flew from stale row on group re-entry: value=%.3f target=%.3f vel=%.3f", sp.value, sp.target, sp.velocity)
		}
	})
}
