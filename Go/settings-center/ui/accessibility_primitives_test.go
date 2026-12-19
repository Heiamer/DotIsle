package ui

import (
	"fmt"
	"math"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
)

func TestSlider60KeyboardCommitAndFocusGate(t *testing.T) {
	delete(sliderDrags, "TestSlider60Gap")
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tok := theme60(&app.Palette)

	value := 8.0
	var commits []float64
	view := func(c *ui.Context) {
		root := ui.Box(c).Fill().Background(Col(tok.canvas))
		root.Children(func() {
			slider60(c, &tok, "TestSlider60Gap", 40, 40, 240, 24, value, 0, 24, func(v float64) {
				rounded := math.Round(v)
				commits = append(commits, rounded)
				value = rounded
			})
		})
	}
	tt := ui.NewTester(view, 400, 160)
	tt.Frame()

	// Unfocused background slot mutation must NOT invoke onCommit.
	if st := sliderDrags["TestSlider60Gap"]; st != nil {
		st.frac = 0.75
	}
	tt.Frame()
	if len(commits) != 0 {
		t.Fatalf("unfocused slider60 slot mutation triggered commits: %v", commits)
	}

	// Focus slider60 via keyboard Tab and adjust with Right and Left arrow keys.
	tt.Key(0, ui.KeyTab)
	tt.Frame()
	before := value
	tt.Key(0, ui.KeyRight)
	tt.Frame()
	if value <= before || len(commits) == 0 {
		t.Fatalf("Right arrow on focused slider60 did not commit higher value: before=%v after=%v commits=%v", before, value, commits)
	}
	afterRight := value
	tt.Key(0, ui.KeyLeft)
	tt.Frame()
	if value >= afterRight {
		t.Fatalf("Left arrow on focused slider60 did not commit lower value: afterRight=%v afterLeft=%v commits=%v", afterRight, value, commits)
	}
}

func TestKitSliderKeyboardCommitAndFocusGate(t *testing.T) {
	delete(sliderDrags, "TestKitSlider")
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)

	committed := 0.5
	var commits []float64
	view := func(c *ui.Context) {
		root := ui.Box(c).Fill().Background(Col(app.Palette.Scheme.Surface))
		root.Children(func() {
			Slider(c, &app.Palette, "TestKitSlider", 40, 40, 240, 28, committed, true, func(f float64) {
				commits = append(commits, f)
				committed = f
			})
		})
	}
	tt := ui.NewTester(view, 400, 160)
	tt.Frame()

	// Unfocused slot change must not commit.
	if st := sliderDrags["TestKitSlider"]; st != nil {
		st.frac = 0.9
	}
	tt.Frame()
	if len(commits) != 0 {
		t.Fatalf("unfocused kit.Slider committed: %v", commits)
	}

	tt.Key(0, ui.KeyTab)
	tt.Frame()
	before := committed
	tt.Key(0, ui.KeyRight)
	tt.Frame()
	if committed <= before || len(commits) == 0 {
		t.Fatalf("Right arrow on focused kit.Slider did not commit: before=%v after=%v commits=%v", before, committed, commits)
	}
}

func TestMusicEditorSliderKeyboardCommit(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	ed := &musicEditor{
		Draft: musicLayout{CoverSize: 64},
	}
	view := func(c *ui.Context) {
		root := ui.Box(c).Fill().Background(Col(app.Palette.Scheme.Surface))
		root.Children(func() {
			ed.slider(c, &app.Palette, "封面尺寸", 40, 40, 240, ed.Draft.CoverSize, 40, 120, func(v float64) {
				ed.Draft.CoverSize = v
			})
		})
	}
	tt := ui.NewTester(view, 400, 160)
	tt.Frame()

	tt.Key(0, ui.KeyTab)
	tt.Frame()
	before := ed.Draft.CoverSize
	tt.Key(0, ui.KeyRight)
	tt.Frame()
	if ed.Draft.CoverSize <= before {
		t.Fatalf("Right arrow on focused musicEditor.slider did not update CoverSize: before=%v after=%v", before, ed.Draft.CoverSize)
	}
}

func TestNoUnverifiedFocusRingSuppression(t *testing.T) {
	entries, err := os.ReadDir(".")
	if err != nil {
		t.Fatalf("readdir: %v", err)
	}
	for _, entry := range entries {
		name := entry.Name()
		if entry.IsDir() || !strings.HasSuffix(name, ".go") || strings.HasSuffix(name, "_test.go") {
			continue
		}
		data, err := os.ReadFile(filepath.Join(".", name))
		if err != nil {
			t.Fatalf("read %s: %v", name, err)
		}
		if strings.Contains(string(data), "FocusRing(false)") && name != "accessibility_primitives.go" {
			t.Errorf("%s contains raw FocusRing(false); use applyFocusRing or applyRecessedInputFocusRing instead", name)
		}
	}
}

func TestThemeAwareFocusRingColors(t *testing.T) {
	for _, dark := range []bool{false, true} {
		for _, hc := range []bool{false, true} {
			app := newTestApp(t)
			app.Prefs.Dark = dark
			if hc {
				app.settings()["DynamicColorHighContrast"] = true
			}
			pal := BuildPalette(&app.Prefs, app.settings(), app.State)
			col := paletteFocusRingColor(&pal)
			if col.A == 0 {
				t.Fatalf("paletteFocusRingColor(dark=%v, hc=%v) returned transparent color", dark, hc)
			}
			if col == Col(pal.Scheme.Surface) {
				t.Fatalf("paletteFocusRingColor(dark=%v, hc=%v) matches surface background", dark, hc)
			}
			tok := theme60(&pal)
			tcol := tokens60FocusRingColor(&tok)
			if tcol.A == 0 || tcol == Col(tok.surface) {
				t.Fatalf("tokens60FocusRingColor(dark=%v, hc=%v) lacks contrast against surface", dark, hc)
			}
		}
	}
}

func TestIslandModules60SingleClickAndKeyboardReorder(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	tok := theme60(&app.Palette)
	var pushedOrder []string
	app.onCommand = func(name string, value any) {
		if name != "update" {
			return
		}
		m, _ := value.(map[string]any)
		if m["key"] == "IslandModuleOrder" {
			if order, ok := m["value"].([]string); ok {
				pushedOrder = append([]string(nil), order...)
			}
		}
	}

	view := func(c *ui.Context) {
		root := ui.Box(c).Fill().Background(Col(tok.canvas))
		root.Children(func() {
			app.islandModules60(c, &tok, 20, 20, 520)
		})
	}
	tt := ui.NewTester(view, 600, 520)
	tt.Frame()

	// Single-click Move Down on "音乐与歌词" moves it from index 0 to index 1 immediately.
	downRect, ok := tt.Find("下移音乐与歌词")
	if !ok {
		t.Fatal("missing single-click Move Down button for 音乐与歌词")
	}
	tt.ClickAt(downRect.X+downRect.W/2, downRect.Y+downRect.H/2)
	tt.Frame()
	if got := strings.Join(app.readIslandNative60().order, ","); got != "devices,music,verification,focus,quota,clipboard" {
		t.Fatalf("after clicking 下移音乐与歌词, order = %q, want devices,music,verification,focus,quota,clipboard", got)
	}
	if len(pushedOrder) == 0 || pushedOrder[0] != "devices" || pushedOrder[1] != "music" {
		t.Fatalf("reordering did not commit IslandModuleOrder immediately: pushed=%v", pushedOrder)
	}

	// Single-click Move Up on "音乐与歌词" moves it back to index 0.
	upRect, ok := tt.Find("上移音乐与歌词")
	if !ok {
		t.Fatal("missing single-click Move Up button for 音乐与歌词")
	}
	tt.ClickAt(upRect.X+upRect.W/2, upRect.Y+upRect.H/2)
	tt.Frame()
	if got := strings.Join(app.readIslandNative60().order, ","); got != "music,devices,verification,focus,quota,clipboard" {
		t.Fatalf("after clicking 上移音乐与歌词, order = %q, want music,devices,verification,focus,quota,clipboard", got)
	}

	// Keyboard arrow reordering on focused drag handle preserves order updates.
	handleRect, ok := tt.Find("拖动调整音乐与歌词顺序")
	if !ok {
		t.Fatal("missing reorder handle for 音乐与歌词")
	}
	tt.ClickAt(handleRect.X+handleRect.W/2, handleRect.Y+handleRect.H/2)
	tt.Frame()
	tt.Key(0, ui.KeyDown)
	tt.Frame()
	if got := strings.Join(app.readIslandNative60().order, ","); got != "devices,music,verification,focus,quota,clipboard" {
		t.Fatalf("after KeyDown on focused handle, order = %q, want devices,music,verification,focus,quota,clipboard", got)
	}
	tt.Key(0, ui.KeyUp)
	tt.Frame()
	if got := strings.Join(app.readIslandNative60().order, ","); got != "music,devices,verification,focus,quota,clipboard" {
		t.Fatalf("after KeyUp on focused handle, order = %q, want music,devices,verification,focus,quota,clipboard", got)
	}
}

func TestMotionCurveEditorKeyboardAndSteppers(t *testing.T) {
	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	var pushed [][4]float64
	app.onCommand = func(name string, value any) {
		if name != "update" {
			return
		}
		m, _ := value.(map[string]any)
		if m["key"] == "MotionCurve" {
			if pts, ok := m["value"].([4]float64); ok {
				pushed = append(pushed, pts)
				app.settings()["MotionCurve"] = pts
			}
		}
	}

	view := func(c *ui.Context) {
		root := ui.Box(c).Fill().Background(Col(app.Palette.Scheme.Surface))
		root.Children(func() {
			app.motionCurveEditor(c, &app.Palette, 20, 20, 560)
		})
	}
	tt := ui.NewTester(view, 640, 480)
	tt.Frame()

	// Focus handle 1 and press Right (+0.05) then Shift+Up (+0.01).
	h1, ok := tt.Find("曲线控制点1")
	if !ok {
		t.Fatal("missing curve-handle-0")
	}
	tt.ClickAt(h1.X+h1.W/2, h1.Y+h1.H/2)
	tt.Frame()
	tt.Key(0, ui.KeyRight)
	tt.Frame()
	if len(pushed) == 0 || math.Abs(pushed[len(pushed)-1][0]-0.25) > 1e-6 {
		t.Fatalf("Right arrow did not nudge P1 X by 0.05: pushed=%v", pushed)
	}
	tt.Key(ui.Shift, ui.KeyUp)
	tt.Frame()
	if math.Abs(pushed[len(pushed)-1][1]-0.01) > 1e-6 {
		t.Fatalf("Shift+Up did not nudge P1 Y by 0.01: pushed=%v", pushed)
	}

	// Single-click stepper buttons for P2 X (+) and P2 Y (-).
	incP2X, ok := tt.Find("增大P2 X")
	if !ok {
		t.Fatal("missing P2 X increment stepper")
	}
	tt.ClickAt(incP2X.X+incP2X.W/2, incP2X.Y+incP2X.H/2)
	tt.Frame()
	if math.Abs(pushed[len(pushed)-1][2]-0.05) > 1e-6 {
		t.Fatalf("P2 X stepper did not persist 0.05: pushed=%v", pushed)
	}

	decP2Y, ok := tt.Find("减小P2 Y")
	if !ok {
		t.Fatal("missing P2 Y decrement stepper")
	}
	tt.ClickAt(decP2Y.X+decP2Y.W/2, decP2Y.Y+decP2Y.H/2)
	tt.Frame()
	if math.Abs(pushed[len(pushed)-1][3]-0.95) > 1e-6 {
		t.Fatalf("P2 Y stepper did not persist 0.95: pushed=%v", pushed)
	}
}

func TestFontPickerModalKeyboardNavigationAndEscape(t *testing.T) {
	origCache := systemFamiliesCache
	t.Cleanup(func() { systemFamiliesCache = origCache })
	fakeFonts := make([]string, 50)
	for i := range fakeFonts {
		fakeFonts[i] = fmt.Sprintf("TestFont %02d", i+1)
	}
	systemFamiliesCache = fakeFonts

	app := newTestApp(t)
	app.Palette = BuildPalette(&app.Prefs, app.settings(), app.State)
	app.openFontPicker()

	bgClicked := false
	view := func(c *ui.Context) {
		root := ui.Box(c).Fill().Background(Col(app.Palette.Scheme.Surface))
		root.Children(func() {
			bg := ui.ButtonBase(c).Key("bg-trigger").Absolute().Left(10).Top(10).Width(120).Height(32).Label("背景触发按钮")
			if bg.Clicked() {
				bgClicked = true
			}
			if app.fontPicker != nil {
				app.fontPickerView(c, 1000, 720)
			}
		})
	}
	tt := ui.NewTester(view, 1000, 720)
	tt.Frame()

	// PageDown repeatedly to reach well past the old 36-row cap and confirm scrolling.
	for i := 0; i < 5; i++ {
		tt.Key(0, ui.KeyPageDown)
		tt.Frame()
	}
	if app.fontPicker == nil {
		t.Fatal("font picker unexpectedly closed during PageDown navigation")
	}
	if app.fontPicker.active < 36 {
		t.Fatalf("PageDown did not advance past old 36-row cap: active=%d", app.fontPicker.active)
	}
	if app.fontPicker.scroll.Y <= 0 {
		t.Fatalf("font picker scroll state did not scroll: scroll.Y=%v", app.fontPicker.scroll.Y)
	}

	// Up arrow steps back one row, Enter selects the active font.
	prevActive := app.fontPicker.active
	tt.Key(0, ui.KeyUp)
	tt.Frame()
	if app.fontPicker.active != prevActive-1 {
		t.Fatalf("KeyUp did not decrement active index: got %d want %d", app.fontPicker.active, prevActive-1)
	}
	tt.Key(0, ui.KeyEnter)
	tt.Frame()
	rows := fontPickerRows(app.fontPicker.query)
	wantFont := rows[app.fontPicker.active]
	if app.fontPicker.selected != wantFont {
		t.Fatalf("KeyEnter selected %q, want %q", app.fontPicker.selected, wantFont)
	}

	// Tab cycling inside modal must never activate the background trigger.
	for i := 0; i < 8; i++ {
		tt.Key(0, ui.KeyTab)
		tt.Frame()
	}
	tt.Key(0, ui.KeySpace)
	tt.Frame()
	if bgClicked {
		t.Fatal("modal Tab focus escaped to background control")
	}

	// Escape closes the modal dialog cleanly.
	tt.Key(0, ui.KeyEscape)
	tt.Frame()
	if app.fontPicker != nil {
		t.Fatal("KeyEscape did not dismiss fontPickerView")
	}
}
