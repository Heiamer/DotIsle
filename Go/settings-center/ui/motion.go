package ui

import (
	"time"

	"github.com/egoist/mygo/ui"
)

// LottieFiles motion-design: Premium personality, directional entrances,
// tactile feedback and a restrained secondary layer. No persistent idle work.
var motionEase = ui.CubicBezier(.2, 0, 0, 1)

const (
	motionQuick    = 120 * time.Millisecond
	motionSettle   = 220 * time.Millisecond
	motionStandard = 320 * time.Millisecond
	motionPage     = 420 * time.Millisecond
)

func entranceMotion(c *ui.Context, p *Palette, e *ui.Element, distance float32, duration time.Duration, initial float32) {
	progress := appTweenValue(c, *e, "entrance", initial, 1, duration, p.ReducedMotion)
	e.Translate(0, distance*(1-progress)).Scale(.995+.005*progress, .995+.005*progress).Opacity(progress)
}

// Popovers have a new overlay parent, so drive their entrance via the ColorOS 17
// 3-channel CouiMenuMotion spring (scale, opacity, offsetY).
func popoverMotion(c *ui.Context, p *Palette, e *ui.Element) {
	couiPopoverMotion(c, p, e)
}

// overlayMotion drives anchored overlays and drawers using the shared backdrop
// fade and popoverMotion spring while respecting Reduced Motion settings.
func overlayMotion(c *ui.Context, p *Palette, backdrop, panel *ui.Element) {
	if c == nil || (p != nil && p.ReducedMotion) || c.Preferences().ReduceMotion {
		return
	}
	if backdrop != nil {
		exit := ui.CubicBezier(.4, 0, 1, 1)
		backdrop.Transition(ui.ElementTransition{
			Duration:     motionSettle,
			Ease:         motionEase,
			ExitDuration: motionQuick,
			ExitEase:     exit,
			Enter:        &ui.Motion{},
			Exit:         &ui.Motion{},
		})
	}
	popoverMotion(c, p, panel)
}

func pressMotion(c *ui.Context, p *Palette, e *ui.Element, enabled bool) {
	reduced := p != nil && p.ReducedMotion
	couiPressMotion(c, reduced, e, enabled, true, 4800)
}

func micaActive(c *ui.Context) bool {
	p := c.Preferences()
	return c.Vibrancy() && !p.ReduceTransparency && !p.HighContrast
}

func (a *App) materialActive(c *ui.Context) bool {
	return micaActive(c) && (!a.backdropChecked || a.backdropMica)
}

// prepareOpening starts its clock on the first frame. The opaque phase skips
// all underlying page work, exactly as the 3.5.1 renderer did.
func (a *App) prepareOpening(c *ui.Context) bool {
	if !a.signatureEnabled() {
		a.signaturePending = false
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		return false
	}
	if a.signaturePending {
		a.signaturePending = false
		a.signatureStart = c.Now()
	}
	if a.signatureStart.IsZero() {
		a.resetOpeningLight()
		return false
	}
	reduced := a.reducedMotion()
	elapsed := c.Now().Sub(a.signatureStart).Seconds()
	if elapsed >= signatureDuration(reduced) ||
		c.Shortcut(0, ui.KeyEscape) ||
		c.Shortcut(0, ui.KeyEnter) ||
		c.Shortcut(0, ui.KeySpace) ||
		c.Shortcut(0, ui.KeyTab) {
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		c.AnimationFrame()
		return false
	}
	_, alpha := sigInk(elapsed, reduced)
	return alpha >= .999
}

func (a *App) opening(c *ui.Context, w, h float32) {
	if a.signatureStart.IsZero() {
		return
	}
	reduced := a.reducedMotion()
	elapsed := c.Now().Sub(a.signatureStart).Seconds()
	_, alpha := sigInk(elapsed, reduced)
	s := &a.Palette.Scheme
	cover := ui.ButtonBase(c).Key("opening-cover").Absolute().Left(0).Top(0).
		Width(w).Height(h).Background(Col(s.Surface)).Opacity(float32(alpha)).Label("跳过开屏动画")
	if cover.Pressed() || cover.Clicked() {
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		c.AnimationFrame()
		return
	}
	cover.Children(func() {
		slow := sigSlow()
		t := elapsed / slow
		a.paintOpeningLight(c, w, h, t, reduced)

		wordW := min(float32(328), w-96)
		wordH := wordW * signatureHeight / signatureWidth
		wordY := (h - wordH - 36) / 2

		a.drawSignature(c, (w-wordW)/2, wordY, wordW, wordH, elapsed, reduced)

		versionAlpha := float32(0.78)
		versionOffset := float32(0)
		if !reduced {
			vt := motionEase(float32(clampF64((t-0.66)/0.28, 0, 1)))
			versionAlpha = vt * 0.78
			versionOffset = 7 * (1 - vt)
			if t > sigWrite+sigHold {
				exitP := motionEase(float32(clampF64((t-sigWrite-sigHold)/sigExit, 0, 1)))
				versionOffset -= 4 * exitP
			}
		}
		CenteredText(c, stateString(a.State, "1.0.0", "version"), 0, wordY+wordH+22+versionOffset, w, 24, 12, s.OnSurfaceVariant, false).Opacity(versionAlpha)
	})
	c.AnimationFrame()
}
