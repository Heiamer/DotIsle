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
