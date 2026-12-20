package ui

import (
	"math"
	"time"

	"dotisle/settings/couimotion"
	"github.com/egoist/mygo/ui"
)

const (
	couiMaxSubStepSec = 0.05
	couiMaxTotalDtSec = 2.0
)

// stepCouiDt advances a COUI spring or transition across large frame jumps
// (such as ui.Tester.Advance) in <= 0.05s sub-steps while capping extreme
// clock jumps to couiMaxTotalDtSec. Real 60/120Hz frames execute in a single step.
func stepCouiDt(dt float64, step func(float64) bool) {
	if math.IsNaN(dt) || math.IsInf(dt, 0) || dt <= 0 {
		return
	}
	rem := dt
	if rem > couiMaxTotalDtSec {
		rem = couiMaxTotalDtSec
	}
	for rem > 1e-9 {
		sub := rem
		if sub > couiMaxSubStepSec {
			sub = couiMaxSubStepSec
		}
		rem -= sub
		if !step(sub) {
			return
		}
	}
}

// Re-export ColorOS 17 (COUI) physical spring engine types in package ui so
// callers and UI tests can reference CouiSpring and all motion controllers directly.
type (
	CouiSpringParams   = couimotion.CouiSpringParams
	CouiSpring         = couimotion.CouiSpring
	CouiPressMotion    = couimotion.CouiPressMotion
	CouiSwitchMotion   = couimotion.CouiSwitchMotion
	CouiSeekBarMotion  = couimotion.CouiSeekBarMotion
	CouiNavPillMotion  = couimotion.CouiNavPillMotion
	CouiPageTransition = couimotion.CouiPageTransition
	CouiOverscroll     = couimotion.CouiOverscroll
	CouiMenuMotion     = couimotion.CouiMenuMotion
)

type couiPressLocal struct {
	m      CouiPressMotion
	lastAt time.Time
}

// couiPressMotion applies ColorOS 17 area-proportional press compression and
// elastic release rebound (zero Material Ripple). Strictly event-driven: stops
// requesting frames immediately once settled.
func couiPressMotion(c *ui.Context, reduced bool, e *ui.Element, enabled, capsule bool, area float32) {
	if !enabled || c == nil || e == nil {
		return
	}
	if reduced || c.Preferences().ReduceMotion {
		return
	}
	now := c.Now()
	st := ui.Local(*e, "coui-press", func() couiPressLocal {
		return couiPressLocal{m: couimotion.NewCouiPressMotion(), lastAt: now}
	})
	if area <= 0 {
		area = 4800
	}
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 && st.m.IsActive() {
		stepCouiDt(dt, st.m.Step)
	}
	st.lastAt = now
	st.m.SetPressed(e.Pressed(), capsule, float64(area))
	if sc := float32(st.m.Scale.Value); sc < 0.9995 || sc > 1.0005 {
		e.Scale(sc, sc)
	}
	if st.m.IsActive() {
		c.AnimationFrame()
	}
}

type couiSwitchLocal struct {
	m      CouiSwitchMotion
	lastAt time.Time
}

// couiSwitchSample steps a ColorOS 17 CouiSwitchMotion (response=0.40, bounce=0.30)
// and returns (progress in [0,1], thumbWidthScale peaking at ~1.30x mid-travel).
func couiSwitchSample(c *ui.Context, e ui.Element, key string, on, reduced bool) (progress, widthScale float32) {
	if c == nil {
		if on {
			return 1, 1
		}
		return 0, 1
	}
	now := c.Now()
	st := ui.Local(e, key, func() couiSwitchLocal {
		m := couimotion.NewCouiSwitchMotion()
		m.SyncChecked(on, false)
		return couiSwitchLocal{m: m, lastAt: now}
	})
	animate := !reduced && !c.Preferences().ReduceMotion
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 && st.m.IsActive() {
		stepCouiDt(dt, st.m.Step)
	}
	st.lastAt = now
	st.m.SyncChecked(on, animate)
	if st.m.IsActive() {
		c.AnimationFrame()
	}
	return float32(st.m.Progress.Value), float32(st.m.ThumbWidthScale())
}

type couiSeekBarLocal struct {
	m      CouiSeekBarMotion
	lastAt time.Time
}

// couiSeekBarSample steps a ColorOS 17 CouiSeekBarMotion and returns the
// spring-smoothed normalized value and thumb/track expansion scale.
func couiSeekBarSample(c *ui.Context, e ui.Element, key string, norm float64, dragging, hovered, reduced bool) (visualNorm, thumbScale float32) {
	clamped := clamp01(norm)
	if c == nil {
		return float32(clamped), 1
	}
	now := c.Now()
	st := ui.Local(e, key, func() couiSeekBarLocal {
		m := couimotion.NewCouiSeekBarMotion()
		m.SyncTarget(clamped, dragging, hovered, false)
		return couiSeekBarLocal{m: m, lastAt: now}
	})
	animate := !reduced && !c.Preferences().ReduceMotion
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 && st.m.IsActive() {
		stepCouiDt(dt, st.m.Step)
	}
	st.lastAt = now
	st.m.SyncTarget(clamped, dragging, hovered, animate)
	if st.m.IsActive() {
		c.AnimationFrame()
	}
	return float32(st.m.VisualNorm.Value), float32(st.m.ThumbScale.Value)
}

type couiNavPillLocal struct {
	m      CouiNavPillMotion
	lastAt time.Time
}

// couiNavPillSample smoothly glides the sidebar active selection capsule using
// a 4-channel CouiNavPillMotion spring, sleeping immediately upon arrival.
func couiNavPillSample(c *ui.Context, e ui.Element, key string, target couimotion.Rect, reduced bool) couimotion.Rect {
	if c == nil {
		return target
	}
	now := c.Now()
	st := ui.Local(e, key, func() couiNavPillLocal {
		m := couimotion.NewCouiNavPillMotion()
		m.SetTargetRect(target, false)
		return couiNavPillLocal{m: m, lastAt: now}
	})
	animate := !reduced && !c.Preferences().ReduceMotion
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 && st.m.IsActive() {
		stepCouiDt(dt, st.m.Step)
	}
	st.lastAt = now
	st.m.SetTargetRect(target, animate)
	if st.m.IsActive() {
		c.AnimationFrame()
	}
	return st.m.CurrentRect()
}

type couiPageLocal struct {
	pt       CouiPageTransition
	lastPage int
	inited   bool
	lastAt   time.Time
}

// couiPageTransitionApply drives ColorOS 17 interruptible directional page
// transitions (subtle slide + fade-in) without shifting initial mount geometry.
func couiPageTransitionApply(c *ui.Context, p *Palette, e *ui.Element, pageIndex int, mounted bool) {
	if c == nil || e == nil {
		return
	}
	reduced := (p != nil && p.ReducedMotion) || c.Preferences().ReduceMotion
	now := c.Now()
	st := ui.Local(*e, "coui-page-transition", func() couiPageLocal {
		return couiPageLocal{
			pt:       couimotion.NewCouiPageTransition(),
			lastPage: pageIndex,
			inited:   true,
			lastAt:   now,
		}
	})
	if reduced {
		st.pt.Active = false
		st.pt.CurrentOffsetX, st.pt.CurrentOffsetY, st.pt.CurrentOpacity = 0, 0, 1
		st.lastPage = pageIndex
		st.lastAt = now
		return
	}
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 && st.pt.Active {
		stepCouiDt(dt, st.pt.Step)
	}
	st.lastAt = now
	if mounted && st.inited && pageIndex != st.lastPage {
		st.pt.Start(st.lastPage, pageIndex)
		st.lastPage = pageIndex
	} else if !st.inited {
		st.inited = true
		st.lastPage = pageIndex
	}
	if st.pt.Active {
		offsetX := float32(st.pt.CurrentOffsetX) * 0.45
		offsetY := float32(st.pt.CurrentOffsetY) * 0.45
		opacity := float32(0.78 + 0.22*st.pt.CurrentOpacity)
		e.Translate(offsetX, offsetY).Opacity(opacity)
		c.AnimationFrame()
	}
}

type couiOverscrollLocal struct {
	m       CouiOverscroll
	lastY   float32
	hasLast bool
	lastAt  time.Time
}

// couiOverscrollSample tracks scroll boundary rebound via CouiOverscroll and
// stops requesting frames as soon as offset returns to 0.
func couiOverscrollSample(c *ui.Context, e ui.Element, key string, scroll *ui.ScrollState, viewportH float32, reduced bool) float32 {
	if c == nil || scroll == nil || reduced || c.Preferences().ReduceMotion {
		return 0
	}
	now := c.Now()
	st := ui.Local(e, key, func() couiOverscrollLocal {
		return couiOverscrollLocal{m: couimotion.NewCouiOverscroll(), lastY: scroll.Y, hasLast: true, lastAt: now}
	})
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 && st.m.IsActive() {
		stepCouiDt(dt, st.m.Step)
	}
	st.lastAt = now
	if st.hasLast {
		delta := scroll.Y - st.lastY
		if scroll.Y <= 0 && delta < -0.5 {
			st.m.ApplyOverscrollDelta(float64(-delta), float64(viewportH))
		} else if scroll.MaxY > 0 && scroll.Y >= scroll.MaxY && delta > 0.5 {
			st.m.ApplyOverscrollDelta(float64(-delta), float64(viewportH))
		}
	}
	st.lastY = scroll.Y
	st.hasLast = true
	if st.m.IsActive() {
		c.AnimationFrame()
		return float32(st.m.CurrentOffset())
	}
	return 0
}

type couiMenuLocal struct {
	m       CouiMenuMotion
	lastAt  time.Time
	elapsed float64
}

// couiPopoverMotion applies ColorOS 17 3-channel (scale, opacity, offsetY)
// spring entrance to popovers, dropdown menus, and the search capsule.
func couiPopoverMotion(c *ui.Context, p *Palette, e *ui.Element) {
	couiEntranceSpring(c, p, e, 0.90)
}

// couiModalMotion applies ColorOS 17 3-channel spring entrance to large modal
// dialogs with a restrained 0.985->1.0 scale so form field geometry stays crisp
// and well-separated on frame 0.
func couiModalMotion(c *ui.Context, p *Palette, e *ui.Element) {
	couiEntranceSpring(c, p, e, 0.985)
}

func couiEntranceSpring(c *ui.Context, p *Palette, e *ui.Element, minScale float32) {
	if c == nil || e == nil {
		return
	}
	reduced := (p != nil && p.ReducedMotion) || c.Preferences().ReduceMotion
	if reduced {
		return
	}
	now := c.Now()
	st := ui.Local(*e, "coui-popover-motion", func() couiMenuLocal {
		m := couimotion.NewCouiMenuMotion()
		m.SetVisible(false, false)
		m.SetVisible(true, true)
		return couiMenuLocal{m: m, lastAt: now}
	})
	if dt := now.Sub(st.lastAt).Seconds(); dt > 0 {
		st.lastAt = now
		if st.m.IsActive() {
			st.elapsed += dt
			if st.elapsed >= motionStandard.Seconds() {
				st.m.SetVisible(true, false)
			} else {
				stepCouiDt(dt, st.m.Step)
			}
		}
	}
	if st.m.IsActive() {
		raw := float32(st.m.Scale.Value)
		if raw > 1.0 {
			raw = 1.0
		} else if raw < 0.90 {
			raw = 0.90
		}
		progress := (raw - 0.90) / 0.10
		sc := minScale + (1.0-minScale)*progress
		op := float32(0.85 + 0.15*clamp01(st.m.Opacity.Value))
		e.Translate(0, float32(st.m.OffsetY.Value)*0.6).Scale(sc, sc).Opacity(op)
		c.AnimationFrame()
	}
}
