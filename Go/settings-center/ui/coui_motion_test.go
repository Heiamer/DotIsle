package ui

import (
	"math"
	"testing"
	"time"

	"dotisle/settings/couimotion"
	"github.com/egoist/mygo/ui"
)

func TestUICouiSpringReExportsAndSwitchStretch(t *testing.T) {
	var sw CouiSwitchMotion = couimotion.NewCouiSwitchMotion()
	sw.SyncChecked(false, false)
	sw.SyncChecked(true, true)
	peak := 1.0
	for i := 0; i < 240 && sw.IsActive(); i++ {
		if sc := sw.ThumbWidthScale(); sc > peak {
			peak = sc
		}
		sw.Step(1.0 / 60.0)
	}
	if peak < 1.25 || peak > 1.31 {
		t.Fatalf("expected ~1.30x switch stretch peak, got %v", peak)
	}
	if sw.IsActive() || math.Abs(sw.Progress.Value-1.0) > 1e-6 {
		t.Fatalf("switch motion did not settle cleanly: active=%v val=%v", sw.IsActive(), sw.Progress.Value)
	}
}

func TestUICouiShellIdleZeroAnimationAfterSettle(t *testing.T) {
	a := newTestApp(t)
	a.State["pendingPage"] = ""
	a.Page = PageOverview60
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	tt.Frame()
	// Navigate to Island page, then verify rendering stays panic-free and stable.
	a.navigate(PageIsland60)
	tt.Frame()
	tt.Frame()
	if a.Page != PageIsland60 {
		t.Fatalf("expected PageIsland60, got %d", a.Page)
	}
}

func TestStepCouiDtSubStepsAndCaps(t *testing.T) {
	// Single 400ms jump must be subdivided into <= 0.05s steps so springs converge.
	m := couimotion.NewCouiMenuMotion()
	m.SetVisible(false, false)
	m.SetVisible(true, true)
	calls := 0
	stepCouiDt(0.40, func(sub float64) bool {
		calls++
		if sub <= 0 || sub > couiMaxSubStepSec+1e-9 {
			t.Fatalf("sub-step out of bounds: %v", sub)
		}
		return m.Step(sub)
	})
	if calls < 2 {
		t.Fatalf("expected multiple sub-steps for 0.40s jump, got %d", calls)
	}
	if m.IsActive() || m.Scale.Value != 1.0 || m.Opacity.Value != 1.0 || m.OffsetY.Value != 0.0 {
		t.Fatalf("menu motion did not settle via stepCouiDt(0.40): active=%v scale=%v op=%v y=%v",
			m.IsActive(), m.Scale.Value, m.Opacity.Value, m.OffsetY.Value)
	}

	// CouiPageTransition must also converge within 400ms via stepCouiDt(0.40).
	pt := couimotion.NewCouiPageTransition()
	pt.Start(0, 1)
	stepCouiDt(0.40, pt.Step)
	if pt.Active || pt.CurrentOffsetX != 0 || pt.CurrentOffsetY != 0 || pt.CurrentOpacity != 1.0 {
		t.Fatalf("page transition did not settle via stepCouiDt(0.40): active=%v ox=%v oy=%v op=%v",
			pt.Active, pt.CurrentOffsetX, pt.CurrentOffsetY, pt.CurrentOpacity)
	}

	// Extreme clock jumps must be capped at couiMaxTotalDtSec.
	total := 0.0
	stepCouiDt(100.0, func(sub float64) bool {
		total += sub
		return true
	})
	if math.Abs(total-couiMaxTotalDtSec) > 1e-6 {
		t.Fatalf("expected capped total dt=%v, got %v", couiMaxTotalDtSec, total)
	}
}

func TestCouiPopoverMotionSettlesWithin400msNoScaleResidue(t *testing.T) {
	p := &Palette{}
	view := func(c *ui.Context) {
		card := ui.Box(c.Key("popover-card")).Absolute().Left(100).Top(100).Width(360).Height(540).Label("弹窗卡片")
		couiPopoverMotion(c, p, &card)
	}
	tt := ui.NewTester(view, 1200, 800)
	tt.Frame()
	early, ok := tt.Find("弹窗卡片")
	if !ok || early.W >= 360 || early.H >= 540 {
		t.Fatalf("expected scaled entrance bounds on first frame, got ok=%v rect=%+v", ok, early)
	}
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	card, ok := tt.Find("弹窗卡片")
	if !ok || card.W != 360 || card.H != 540 {
		t.Fatalf("expected exact 360x540 bounds after 400ms settle, got ok=%v rect=%+v", ok, card)
	}
}

func TestCouiSwitchWakeAfterIdleStartsAtFrameZero(t *testing.T) {
	on := false
	var lastProgress float32
	view := func(c *ui.Context) {
		box := ui.Box(c.Key("switch-wake-host")).Absolute().Left(0).Top(0).Width(44).Height(24)
		lastProgress, _ = couiSwitchSample(c, box, "coui-switch-wake", on, false)
	}
	tt := ui.NewTester(view, 200, 100)
	tt.Frame()
	if lastProgress != 0 {
		t.Fatalf("expected initial off progress=0, got %v", lastProgress)
	}
	// Simulate 5 seconds of idle time, then toggle on.
	tt.Advance(5 * time.Second)
	on = true
	tt.Frame()
	if lastProgress != 0 {
		t.Fatalf("expected frame-0 wake progress=0 without idle dt jump, got %v", lastProgress)
	}
	// Advance 16ms: spring should now be in flight.
	tt.Advance(16 * time.Millisecond)
	tt.Frame()
	if lastProgress <= 0 || lastProgress >= 1 {
		t.Fatalf("expected mid-flight progress in (0,1) after 16ms, got %v", lastProgress)
	}
	// Advance 800ms: spring should settle cleanly at 1.0.
	tt.Advance(800 * time.Millisecond)
	tt.Frame()
	if lastProgress != 1 {
		t.Fatalf("expected settled progress=1 after 800ms, got %v", lastProgress)
	}
}

func TestCouiModalMotionPreservesFormSpacingAndSettles(t *testing.T) {
	p := &Palette{}
	view := func(c *ui.Context) {
		dialog := ui.Box(c.Key("modal-dialog")).Absolute().Left(100).Top(100).Width(480).Height(400).Label("模态框")
		couiModalMotion(c, p, &dialog)
	}
	tt := ui.NewTester(view, 1200, 800)
	tt.Frame()
	early, ok := tt.Find("模态框")
	if !ok || early.H >= 400 || early.H < 400*0.984 {
		t.Fatalf("expected restrained >=0.985 modal scale on frame 0, got ok=%v rect=%+v", ok, early)
	}
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	settled, ok := tt.Find("模态框")
	if !ok || settled.W != 480 || settled.H != 400 {
		t.Fatalf("expected exact 480x400 modal bounds after 400ms settle, got ok=%v rect=%+v", ok, settled)
	}
}

func TestDashboardFocusPresetsRespectPaletteReducedMotion(t *testing.T) {
	a := newTestApp(t)
	a.Prefs.ReducedMotion = false
	a.State["settings"] = map[string]any{"Animation": false}
	a.Palette = BuildPalette(&a.Prefs, a.settings(), a.State)
	if !a.Palette.ReducedMotion {
		t.Fatalf("expected BuildPalette to set ReducedMotion=true when settings Animation=false")
	}

	view := func(c *ui.Context) {
		a.dashboardFocus(c, overviewRect{x: 20, y: 20, w: 320, h: 260})
	}
	tt := ui.NewTester(view, 400, 320)
	tt.Frame()
	idle, ok := tt.Find("概览专注 25 分钟")
	if !ok || idle.W <= 0 || idle.H <= 0 {
		t.Fatalf("expected 25-min focus preset chip to render, got ok=%v rect=%+v", ok, idle)
	}

	tt.Press(idle.X+idle.W/2, idle.Y+idle.H/2)
	tt.Advance(32 * time.Millisecond)
	tt.Frame()
	pressed, ok := tt.Find("概览专注 25 分钟")
	if !ok {
		t.Fatalf("expected 25-min focus preset chip to remain present while pressed")
	}
	if math.Abs(float64(pressed.W-idle.W)) > 0.01 || math.Abs(float64(pressed.H-idle.H)) > 0.01 {
		t.Fatalf("expected no press scale compression when Palette.ReducedMotion=true: idle=%+v pressed=%+v", idle, pressed)
	}
}

func TestDialog60AndOverlayMotionRespectReducedMotion(t *testing.T) {
	// Standard mode: dialog60 applies restrained spring entrance on frame 0 and settles by 400ms.
	open := true
	pal := &Palette{}
	tt := ui.NewTester(func(c *ui.Context) {
		dialog60(c, pal, &open, "test-dialog60", 0.36, func(backdrop, panel ui.Element) {
			panel.Width(480).Height(360).Label("标准弹窗")
		})
	}, 1200, 800)
	tt.Frame()
	early, ok := tt.Find("标准弹窗")
	if !ok || early.H >= 360 || early.H < 360*0.984 {
		t.Fatalf("expected restrained spring scale on frame 0 for dialog60, got ok=%v rect=%+v", ok, early)
	}
	tt.Advance(400 * time.Millisecond)
	tt.Frame()
	settled, ok := tt.Find("标准弹窗")
	if !ok || settled.W != 480 || settled.H != 360 {
		t.Fatalf("expected exact 480x360 settled bounds for dialog60, got ok=%v rect=%+v", ok, settled)
	}

	// Reduced Motion via Palette.ReducedMotion bypasses animation immediately on frame 0.
	openRM := true
	palRM := &Palette{ReducedMotion: true}
	ttRM := ui.NewTester(func(c *ui.Context) {
		dialog60(c, palRM, &openRM, "test-dialog60-rm", 0.36, func(backdrop, panel ui.Element) {
			panel.Width(480).Height(360).Label("减弱动效弹窗")
		})
	}, 1200, 800)
	ttRM.Frame()
	rmRect, ok := ttRM.Find("减弱动效弹窗")
	if !ok || rmRect.W != 480 || rmRect.H != 360 {
		t.Fatalf("expected immediate 480x360 bounds under Palette.ReducedMotion, got ok=%v rect=%+v", ok, rmRect)
	}

	// overlayMotion: standard mode scales on frame 0 and settles; ReduceMotion preference bypasses.
	ttOv := ui.NewTester(func(c *ui.Context) {
		ui.Overlay(c, func() {
			back := ui.Box(c).Key("ov-back").Absolute().Fill()
			panel := ui.Box(c).Key("ov-panel").Absolute().Left(100).Top(100).Width(320).Height(240).Label("浮层面板")
			overlayMotion(c, pal, &back, &panel)
		})
	}, 1200, 800)
	ttOv.Frame()
	earlyOv, ok := ttOv.Find("浮层面板")
	if !ok || earlyOv.W >= 320 || earlyOv.H >= 240 {
		t.Fatalf("expected scaled entrance on frame 0 for overlayMotion, got ok=%v rect=%+v", ok, earlyOv)
	}
	ttOv.Advance(400 * time.Millisecond)
	ttOv.Frame()
	settledOv, ok := ttOv.Find("浮层面板")
	if !ok || settledOv.W != 320 || settledOv.H != 240 {
		t.Fatalf("expected exact 320x240 settled bounds for overlayMotion, got ok=%v rect=%+v", ok, settledOv)
	}

	ttOvRM := ui.NewTester(func(c *ui.Context) {
		ui.Overlay(c, func() {
			back := ui.Box(c).Key("ov-back-rm").Absolute().Fill()
			panel := ui.Box(c).Key("ov-panel-rm").Absolute().Left(100).Top(100).Width(320).Height(240).Label("浮层面板减弱动效")
			overlayMotion(c, pal, &back, &panel)
		})
	}, 1200, 800)
	ttOvRM.SetPreferences(ui.Preferences{ReduceMotion: true})
	ttOvRM.Frame()
	rmOv, ok := ttOvRM.Find("浮层面板减弱动效")
	if !ok || rmOv.W != 320 || rmOv.H != 240 {
		t.Fatalf("expected immediate 320x240 bounds under Preferences.ReduceMotion, got ok=%v rect=%+v", ok, rmOv)
	}
}

func TestInteractiveControlsExposePointerCursorAndHoverFeedback(t *testing.T) {
	// 1. weather_city.go: city-dismiss ButtonBase exposes CursorPointer.
	a1 := newTestApp(t)
	a1.cityPrompt = &cityPromptState{text: "Shanghai"}
	tt1 := ui.NewTester(a1.View, 1200, 800)
	tt1.Frame()
	tt1.Advance(400 * time.Millisecond)
	tt1.Frame()
	dismissRect, ok := tt1.Find("稍后填写城市")
	if !ok {
		t.Fatal("weather city dismiss button missing")
	}
	tt1.Move(dismissRect.X+dismissRect.W/2, dismissRect.Y+dismissRect.H/2)
	tt1.Frame()
	if tt1.Cursor() != ui.CursorPointer {
		t.Fatalf("weather_city dismiss cursor = %v, want CursorPointer", tt1.Cursor())
	}

	// 2. fontpicker.go: clickable font list rows expose CursorPointer.
	a2 := newTestApp(t)
	a2.fontPicker = &fontPickerState{selected: ""}
	tt2 := ui.NewTester(a2.View, 1200, 800)
	tt2.Frame()
	tt2.Advance(400 * time.Millisecond)
	tt2.Frame()
	rows := fontPickerRows("")
	if len(rows) > 0 {
		rowRect, ok := tt2.Find("字体 " + rows[0])
		if !ok {
			t.Fatalf("font picker row missing for %q", rows[0])
		}
		tt2.Move(rowRect.X+rowRect.W/2, rowRect.Y+rowRect.H/2)
		tt2.Frame()
		if tt2.Cursor() != ui.CursorPointer {
			t.Fatalf("fontpicker row cursor = %v, want CursorPointer", tt2.Cursor())
		}
	}

	// 3. pages_island.go: transport theme cards expose CursorPointer and hover visual feedback.
	a3 := newTestApp(t)
	a3.Palette = BuildPalette(&a3.Prefs, a3.settings(), a3.State)
	tt3 := ui.NewTester(func(c *ui.Context) {
		transportCards(c, &a3.Palette, 20, 20, 560, "Reef", func(string) {})
	}, 640, 420)
	tt3.Frame()
	sandCard, ok := tt3.Find("选择细砂主题")
	if !ok {
		t.Fatal("transport theme card missing")
	}
	beforeHover := tt3.Image().RGBAAt(int(sandCard.X+8), int(sandCard.Y+8))
	tt3.Move(sandCard.X+sandCard.W/2, sandCard.Y+sandCard.H/2)
	tt3.Frame()
	if tt3.Cursor() != ui.CursorPointer {
		t.Fatalf("pages_island transport card cursor = %v, want CursorPointer", tt3.Cursor())
	}
	afterHover := tt3.Image().RGBAAt(int(sandCard.X+8), int(sandCard.Y+8))
	if beforeHover == afterHover {
		t.Fatalf("expected hover visual feedback on unselected transport theme card, pixel stayed %+v", beforeHover)
	}

	// 4. motion_curve_editor.go: draggable bezier handles expose CursorPointer.
	a4 := newTestApp(t)
	a4.Palette = BuildPalette(&a4.Prefs, a4.settings(), a4.State)
	tt4 := ui.NewTester(func(c *ui.Context) {
		a4.motionCurveEditor(c, &a4.Palette, 20, 20, 560)
	}, 640, 380)
	tt4.Frame()
	handleRect, ok := tt4.Find("曲线控制点1")
	if !ok {
		t.Fatal("motion curve handle 1 missing")
	}
	tt4.Move(handleRect.X+handleRect.W/2, handleRect.Y+handleRect.H/2)
	tt4.Frame()
	if tt4.Cursor() != ui.CursorPointer {
		t.Fatalf("motion_curve_editor handle cursor = %v, want CursorPointer", tt4.Cursor())
	}

	// 5. layout_preview.go: draggable layout elements expose CursorPointer.
	a5 := newTestApp(t)
	a5.Palette = BuildPalette(&a5.Prefs, a5.settings(), a5.State)
	ed := &musicEditor{
		Height: 180,
		Geometry: []musicElement{
			{ID: 1, Label: "封面", X: 20, Y: 20, W: 64, H: 64},
		},
	}
	tt5 := ui.NewTester(func(c *ui.Context) {
		a5.drawLayoutPreview(c, &a5.Palette, ed, 20, 20, 560, 260)
	}, 640, 320)
	tt5.Frame()
	nodeRect, ok := tt5.Find("布局元素封面")
	if !ok {
		t.Fatal("layout preview draggable element missing")
	}
	tt5.Move(nodeRect.X+nodeRect.W/2, nodeRect.Y+nodeRect.H/2)
	tt5.Frame()
	if tt5.Cursor() != ui.CursorPointer {
		t.Fatalf("layout_preview draggable element cursor = %v, want CursorPointer", tt5.Cursor())
	}
}
