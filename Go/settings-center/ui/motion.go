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

// Popovers have a new overlay parent, so seed their pose explicitly rather
// than relying on a Transition whose parent has not appeared yet.
func popoverMotion(c *ui.Context, p *Palette, e *ui.Element) {
	progress := appTweenValue(c, *e, "popover-entered", 0, 1, motionStandard, p.ReducedMotion)
	e.Translate(0, 8*(1-progress)).Scale(.985+.015*progress, .985+.015*progress)
}

func pressMotion(c *ui.Context, p *Palette, e *ui.Element, enabled bool) {
	if !enabled {
		return
	}
	scale := float32(1)
	duration := motionSettle
	if e.Pressed() {
		scale = .97
		duration = motionQuick
	}
	scale = appTweenValue(c, *e, "press-scale", 1, scale, duration, p.ReducedMotion)
	e.Scale(scale, scale)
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
	if elapsed >= signatureDuration(reduced) || c.Shortcut(0, ui.KeyEscape) {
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
	if cover.Clicked() {
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		c.AnimationFrame()
		return
	}
	cover.Children(func() {
		a.paintMatrixOpening(c, w, h, elapsed, reduced)
		wordW := min(w*0.62, float32(460))
		wordH := wordW * float32(matrixViewBoxH/matrixViewBoxW)
		if maxH := h * 0.66; wordH > maxH {
			wordH = maxH
		}
		wordY := (h - wordH) / 2
		versionAlpha := float32(0.72)
		if !reduced {
			tNorm := clampF64(elapsed/(matrixOpeningDuration*sigSlow()), 0, 1)
			vt := float32(matrixEaseInOutCubic(clampF64((tNorm-0.45)/0.25, 0, 1)))
			exitFade := float32(1 - clampF64((tNorm-0.84)/0.16, 0, 1))
			versionAlpha = vt * exitFade * 0.72
		}
		CenteredText(c, stateString(a.State, "1.0.0", "version"), 0, wordY+wordH+20, w, 24, 12, s.OnSurfaceVariant, false).Opacity(versionAlpha)
	})
	c.AnimationFrame()
}
