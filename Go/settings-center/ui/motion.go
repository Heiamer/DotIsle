package ui

import (
	"dotisle/settings/i18n"
	"time"

	"github.com/egoist/mygo/style"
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

func entranceMotion(p *Palette, e *ui.Element, distance float32, duration time.Duration, initial float32) {
	entranceMotionForRoute(p, e, "", distance, duration, initial == 0)
}

var pageEntranceRoute string

func entranceMotionForRoute(p *Palette, e *ui.Element, route string, distance float32, duration time.Duration, mounted bool) {
	initial := float32(1)
	reduced := p != nil && p.ReducedMotion
	if !mounted {
		delete(namedTweens, "page-entrance")
	} else if route != "" && route != pageEntranceRoute {
		delete(namedTweens, "page-entrance")
		initial = 0
	}
	if route != "" {
		pageEntranceRoute = route
	}
	progress := namedTweenValue("page-entrance", initial, 1, duration, reduced)
	e.Style(style.X(0), style.Y(distance*(1-progress)), style.Scale(.995+.005*progress), ui.LiveOpacity(progress))
}

// Popovers have a new overlay parent, so seed their pose explicitly rather
// than relying on a Transition whose parent has not appeared yet.
func popoverMotion(p *Palette, e *ui.Element) {
	if p != nil && p.ReducedMotion {
		return
	}
	e.Style(
		style.Enter(style.Y(8), style.Scale(.985)),
		ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	)
}

func pressMotion(p *Palette, e *ui.Element, enabled bool) {
	if !enabled || (p != nil && p.ReducedMotion) {
		return
	}
	e.Style(style.Pressed(style.Scale(float32(0.97))))
}

func micaActive() bool {
	c := ui.Current()
	p := c.Preferences()
	return c.Vibrancy().Get() && !p.ReduceTransparency && !p.HighContrast
}

func (a *App) materialActive() bool {
	return micaActive() && (!a.backdropChecked || a.backdropMica)
}

// prepareOpening starts its clock on the first frame. The opaque phase skips
// all underlying page work, exactly as the 3.5.1 renderer did.
func (a *App) prepareOpening() bool {
	c := ui.Current()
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
	if elapsed >= signatureDuration(reduced) {
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		a.requestAnimFrame()
		return false
	}
	ui.Shortcut(0, ui.KeyEscape, func() {
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		a.requestAnimFrame()
	})
	_, alpha := sigInk(elapsed, reduced)
	return alpha >= .999
}

func (a *App) opening(w, h float32) {
	c := ui.Current()
	if a.signatureStart.IsZero() {
		return
	}
	reduced := a.reducedMotion()
	elapsed := c.Now().Sub(a.signatureStart).Seconds()
	_, alpha := sigInk(elapsed, reduced)
	s := &a.Palette.Scheme
	cover := ui.ButtonBase().Key("opening-cover").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h), style.Background(Col(s.Surface)), style.Opacity(float32(alpha))).Label(tr(i18n.KeyUiMotion7e9e5058))
	cover.OnClick(func() {
		a.signatureStart = time.Time{}
		a.resetOpeningLight()
		a.requestAnimFrame()
	})
	cover.Children(func() {
		a.paintMatrixOpening(w, h, elapsed, reduced)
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
		CenteredText(stateString(a.State, "1.0.0", "version"), 0, wordY+wordH+20, w, 24, 12, s.OnSurfaceVariant, false).Style(style.Opacity(versionAlpha))
	})
	a.requestAnimFrame()
}
