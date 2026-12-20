package couimotion

import (
	"math"
	"testing"
)

func TestCouiSpringConvergenceAllDampingRegimes(t *testing.T) {
	cases := []struct {
		name   string
		params CouiSpringParams
	}{
		{"underdamped", CouiSpringParams{Response: 0.40, Bounce: 0.35}},
		{"critically-damped", CouiSpringParams{Response: 0.30, Bounce: 0.0}},
		{"overdamped", CouiSpringParams{Response: 0.35, Bounce: -0.45}},
		{"from-stiffness-damping", ParamsFromStiffnessDamping(320, 26)},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			s := NewCouiSpring(0, tc.params)
			s.SetTarget(1.0)
			if !s.Active {
				t.Fatal("spring should become active after SetTarget")
			}
			settled := false
			for i := 0; i < 600; i++ {
				active := s.Step(1.0 / 60.0)
				if math.IsNaN(s.Value) || math.IsInf(s.Value, 0) || math.IsNaN(s.Velocity) || math.IsInf(s.Velocity, 0) {
					t.Fatalf("frame %d produced non-finite state: val=%v vel=%v", i, s.Value, s.Velocity)
				}
				if !active {
					settled = true
					break
				}
			}
			if !settled {
				t.Fatalf("spring did not settle within 10s: val=%v vel=%v", s.Value, s.Velocity)
			}
			if s.Active {
				t.Fatal("settled spring must auto-sleep (Active=false)")
			}
			if s.Value != 1.0 || s.Velocity != 0.0 {
				t.Fatalf("settled spring must snap cleanly to target: val=%v vel=%v", s.Value, s.Velocity)
			}
			// Stepping a sleeping spring must remain idle (zero-CPU).
			if s.Step(1.0 / 60.0) {
				t.Fatal("sleeping spring unexpectedly reactivated")
			}
		})
	}
}

func TestCouiSpringHandlesExtremeAndInvalidInputs(t *testing.T) {
	s := NewCouiSpring(0, SpringSwitch)
	s.SetTarget(1.0)

	// Extreme dt, negative dt, zero dt, NaN, Inf must never produce NaN/Inf or overshoot crazily.
	for _, dt := range []float64{0, -0.5, math.NaN(), math.Inf(1), math.Inf(-1), 100.0} {
		s.Step(dt)
		if math.IsNaN(s.Value) || math.IsInf(s.Value, 0) || math.IsNaN(s.Velocity) || math.IsInf(s.Velocity, 0) {
			t.Fatalf("dt=%v produced non-finite spring state: val=%v vel=%v", dt, s.Value, s.Velocity)
		}
	}
	// dt clamping ensures a 100s jump advances by at most 50ms.
	if s.Value > 1.5 || s.Value < -0.5 {
		t.Fatalf("dt clamping failed: value=%v", s.Value)
	}
	// NaN target is safely ignored.
	prevTarget := s.Target
	s.SetTarget(math.NaN())
	if s.Target != prevTarget {
		t.Fatalf("NaN target overwrote target: %v", s.Target)
	}
}

func TestCouiSpringMidFlightRetargetPreservesVelocity(t *testing.T) {
	s := NewCouiSpring(0, SpringNavPill)
	s.SetTarget(100)
	for i := 0; i < 6; i++ {
		s.Step(1.0 / 60.0)
	}
	velBefore := s.Velocity
	valBefore := s.Value
	if velBefore <= 0 {
		t.Fatalf("expected positive velocity mid-flight, got %v", velBefore)
	}
	s.SetTarget(20)
	if s.Velocity != velBefore || s.Value != valBefore {
		t.Fatalf("retarget must preserve position and velocity: got (%v,%v) want (%v,%v)", s.Value, s.Velocity, valBefore, velBefore)
	}
	for i := 0; i < 400 && s.Step(1.0/60.0); i++ {
	}
	if s.Active || s.Value != 20 {
		t.Fatalf("retargeted spring failed to settle at 20: active=%v val=%v", s.Active, s.Value)
	}
}

func TestCouiPressMotionAreaProportionalAndRebound(t *testing.T) {
	smallScale := ComputePressScaleForArea(2000)
	largeScale := ComputePressScaleForArea(30000)
	if smallScale >= largeScale {
		t.Fatalf("expected smaller controls to compress slightly more: small=%v large=%v", smallScale, largeScale)
	}
	if smallScale < 0.94 || largeScale > 0.99 {
		t.Fatalf("press scale out of ColorOS 17 range: small=%v large=%v", smallScale, largeScale)
	}

	m := NewCouiPressMotion()
	if !m.IsAtRest() || m.IsActive() {
		t.Fatal("fresh CouiPressMotion must be at rest")
	}
	m.SetPressed(true, true, 3200)
	if !m.IsActive() {
		t.Fatal("pressed motion should be active")
	}
	for i := 0; i < 30; i++ {
		m.Step(1.0 / 60.0)
	}
	if m.Scale.Value >= 0.99 {
		t.Fatalf("expected compressed scale while pressed, got %v", m.Scale.Value)
	}
	m.SetPressed(false, true, 3200)
	for i := 0; i < 300 && m.Step(1.0/60.0); i++ {
	}
	if !m.IsAtRest() || m.IsActive() {
		t.Fatalf("released press motion must return to rest and sleep: scale=%v overlay=%v", m.Scale.Value, m.Overlay.Value)
	}
}

func TestCouiSwitchMotionStretchCurveAndSleep(t *testing.T) {
	// Curve endpoints must be 1.0 and peak near p ≈ 0.347 must reach ~1.30x.
	if got := ComputeSwitchThumbWidthScale(0, true); got != 1.0 {
		t.Fatalf("at p=0 want 1.0, got %v", got)
	}
	if got := ComputeSwitchThumbWidthScale(1, true); got != 1.0 {
		t.Fatalf("at p=1 want 1.0, got %v", got)
	}
	peakOn := ComputeSwitchThumbWidthScale(0.347, true)
	peakOff := ComputeSwitchThumbWidthScale(1.0-0.347, false)
	if math.Abs(peakOn-1.30) > 0.005 || math.Abs(peakOff-1.30) > 0.005 {
		t.Fatalf("expected ~1.30x stretch peak for both directions, got on=%v off=%v", peakOn, peakOff)
	}

	sw := NewCouiSwitchMotion()
	sw.SyncChecked(false, false)
	if sw.IsActive() || sw.ThumbWidthScale() != 1.0 {
		t.Fatalf("initial snap must be idle with 1.0x thumb: active=%v scale=%v", sw.IsActive(), sw.ThumbWidthScale())
	}

	sw.SyncChecked(true, true)
	if !sw.IsActive() {
		t.Fatal("toggle must activate switch spring")
	}
	maxStretch := 1.0
	for i := 0; i < 300; i++ {
		if sc := sw.ThumbWidthScale(); sc > maxStretch {
			maxStretch = sc
		}
		if !sw.Step(1.0 / 60.0) {
			break
		}
	}
	if maxStretch < 1.25 || maxStretch > 1.31 {
		t.Fatalf("expected switch mid-travel stretch near 1.3x, observed peak %v", maxStretch)
	}
	if sw.IsActive() || sw.Progress.Value != 1.0 || sw.ThumbWidthScale() != 1.0 {
		t.Fatalf("settled switch must sleep at 1.0 with 1.0x thumb: active=%v val=%v scale=%v", sw.IsActive(), sw.Progress.Value, sw.ThumbWidthScale())
	}
}

func TestCouiSeekBarMotionDragAndSettle(t *testing.T) {
	sb := NewCouiSeekBarMotion()
	sb.SyncTarget(0.25, false, false, false)
	if sb.IsActive() || sb.VisualNorm.Value != 0.25 {
		t.Fatalf("initial SeekBar should snap cleanly: active=%v val=%v", sb.IsActive(), sb.VisualNorm.Value)
	}
	// Dragging expands thumb and follows tightly.
	sb.SyncTarget(0.75, true, true, true)
	for i := 0; i < 20; i++ {
		sb.Step(1.0 / 60.0)
	}
	if sb.VisualNorm.Value < 0.70 || sb.ThumbScale.Value <= 1.05 {
		t.Fatalf("SeekBar drag follow/expansion too weak: norm=%v thumb=%v", sb.VisualNorm.Value, sb.ThumbScale.Value)
	}
	// Release settles cleanly and sleeps.
	sb.SyncTarget(0.75, false, false, true)
	for i := 0; i < 300 && sb.Step(1.0/60.0); i++ {
	}
	if sb.IsActive() || math.Abs(sb.VisualNorm.Value-0.75) > 0.001 || sb.ThumbScale.Value != 1.0 {
		t.Fatalf("SeekBar must settle and sleep: active=%v norm=%v thumb=%v", sb.IsActive(), sb.VisualNorm.Value, sb.ThumbScale.Value)
	}
}

func TestCouiNavPillGlideAndAutoSleep(t *testing.T) {
	np := NewCouiNavPillMotion()
	np.SetTargetRect(Rect{X: 13, Y: 0, W: 174, H: 32}, false)
	if np.IsActive() {
		t.Fatal("initial nav pill snap must be idle")
	}
	np.SetTargetRect(Rect{X: 13, Y: 108, W: 174, H: 32}, true)
	if !np.IsActive() {
		t.Fatal("nav pill should animate when target changes")
	}
	np.Step(1.0 / 60.0)
	midY := np.CurrentRect().Y
	if midY <= 0 || midY >= 108 {
		t.Fatalf("expected intermediate Y during glide, got %v", midY)
	}
	for i := 0; i < 300 && np.Step(1.0/60.0); i++ {
	}
	if np.IsActive() || np.CurrentRect().Y != 108 {
		t.Fatalf("nav pill must settle at Y=108 and sleep: active=%v rect=%+v", np.IsActive(), np.CurrentRect())
	}
}

func TestCouiPageTransitionInterruptibleAndSettles(t *testing.T) {
	pt := NewCouiPageTransition()
	pt.Start(0, 2)
	if !pt.Active || pt.Direction != 1 {
		t.Fatalf("expected active forward transition: %+v", pt)
	}
	for i := 0; i < 5; i++ {
		pt.Step(1.0 / 60.0)
	}
	if pt.ParallaxOffsetY(2) <= 0 {
		t.Fatalf("expected positive parallax offset during forward transition, got %v", pt.ParallaxOffsetY(2))
	}
	// Interrupt mid-flight to go backwards.
	pt.Start(2, 1)
	if pt.Direction != -1 {
		t.Fatalf("expected backward direction on interrupt, got %d", pt.Direction)
	}
	for i := 0; i < 100 && pt.Step(1.0/60.0); i++ {
	}
	if pt.Active || pt.CurrentOffsetX != 0 || pt.CurrentOffsetY != 0 || pt.CurrentOpacity != 1.0 {
		t.Fatalf("page transition must settle cleanly: %+v", pt)
	}
}

func TestCouiOverscrollResistanceAndRebound(t *testing.T) {
	if r0, r1 := ComputeOverscrollResistance(0, 600), ComputeOverscrollResistance(300, 600); r1 >= r0 {
		t.Fatalf("overscroll resistance must decrease with stretch: r0=%v r1=%v", r0, r1)
	}
	os := NewCouiOverscroll()
	os.ApplyOverscrollDelta(120, 600)
	if !os.IsActive() || os.CurrentOffset() <= 0 || os.CurrentOffset() > 600*0.32 {
		t.Fatalf("unexpected overscroll pull: active=%v offset=%v", os.IsActive(), os.CurrentOffset())
	}
	for i := 0; i < 300 && os.Step(1.0/60.0); i++ {
	}
	if os.IsActive() || os.CurrentOffset() != 0 {
		t.Fatalf("overscroll must rebound cleanly to 0 and sleep: active=%v offset=%v", os.IsActive(), os.CurrentOffset())
	}
}

func TestCouiMenuMotionOpenClose(t *testing.T) {
	m := NewCouiMenuMotion()
	m.SetVisible(false, false)
	if m.ShouldRender() || m.IsActive() {
		t.Fatal("closed menu must not render or animate")
	}
	m.SetVisible(true, true)
	if !m.IsActive() || !m.ShouldRender() {
		t.Fatal("opening menu must animate and render")
	}
	for i := 0; i < 24; i++ {
		m.Step(1.0 / 60.0)
		if m.Scale.Value > 1.0 {
			t.Fatalf("opening menu scale must not overshoot 1.0: frame=%d scale=%v", i, m.Scale.Value)
		}
	}
	if m.IsActive() || m.Scale.Value != 1.0 || m.Opacity.Value != 1.0 || m.OffsetY.Value != 0.0 {
		t.Fatalf("opened menu must settle at (1, 1, 0) within 400ms: active=%v scale=%v op=%v y=%v", m.IsActive(), m.Scale.Value, m.Opacity.Value, m.OffsetY.Value)
	}
	m.SetVisible(false, true)
	for i := 0; i < 300 && m.Step(1.0/60.0); i++ {
	}
	if m.IsActive() || m.ShouldRender() {
		t.Fatalf("closed menu must finish hiding and sleep: active=%v render=%v", m.IsActive(), m.ShouldRender())
	}
}

func TestCouiMenuAndPageTransitionSubStepped400msConvergence(t *testing.T) {
	// Simulate 0.05s sub-stepping across a single 400ms advance (matching ui.Tester.Advance).
	m := NewCouiMenuMotion()
	m.SetVisible(false, false)
	m.SetVisible(true, true)
	for rem := 0.40; rem > 1e-9; {
		sub := math.Min(rem, 0.05)
		rem -= sub
		if !m.Step(sub) {
			break
		}
		if m.Scale.Value > 1.0 {
			t.Fatalf("sub-stepped menu scale overshot 1.0: %v", m.Scale.Value)
		}
	}
	if m.IsActive() || m.Scale.Value != 1.0 || m.Opacity.Value != 1.0 || m.OffsetY.Value != 0.0 {
		t.Fatalf("sub-stepped menu did not settle within 400ms: active=%v scale=%v op=%v y=%v", m.IsActive(), m.Scale.Value, m.Opacity.Value, m.OffsetY.Value)
	}

	pt := NewCouiPageTransition()
	pt.Start(0, 1)
	for rem := 0.365; rem > 1e-9; {
		sub := math.Min(rem, 0.05)
		rem -= sub
		if !pt.Step(sub) {
			break
		}
	}
	if pt.Active || pt.CurrentOffsetX != 0 || pt.CurrentOffsetY != 0 || pt.CurrentOpacity != 1.0 {
		t.Fatalf("sub-stepped page transition did not settle within 365ms: %+v", pt)
	}
}
