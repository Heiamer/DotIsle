package ui

import (
	"time"

	"github.com/egoist/mygo/ui"
)

// The App's root Dynamic replaces nodes (including their pending clicks).
// Keep the target until MyGo has decided whether release is a click. Model
// updates still run; just one redraw is owed if no click refreshes the page.
type clickRefreshGuard struct {
	held    func() bool
	release func()
	flush   *ui.FrameLoop
	pending bool
}

func (a *App) bindClickGuard() {
	c := ui.Current()
	g := &clickRefreshGuard{}
	if capture, ok := any(c).(interface{ DotIsleClickHeld() bool }); ok {
		g.held = capture.DotIsleClickHeld
		g.release = func() {}
	} else {
		// Stock MyGo (development only) observes releases inside the root.
		// Bound the wait if capture ends outside the window.
		var until time.Time
		c.Root().ObserveInput(func(ev ui.InputEvent) {
			if ev.Button != 0 {
				return
			}
			switch ev.Kind {
			case ui.InputPointerDown:
				until = c.Now().Add(2 * time.Second)
			case ui.InputPointerUp:
				until = time.Time{}
			}
		})
		g.held = func() bool { return !until.IsZero() && c.Now().Before(until) }
		g.release = func() { until = time.Time{} }
	}
	g.flush = ui.OnFrame(func(ui.Frame) bool {
		if a.clickGuard != g || !g.pending {
			return false
		}
		if g.held() {
			return true
		}
		g.pending = false
		a.requestRebuild()
		return false
	})
	g.flush.Stop()
	a.clickGuard = g
	ui.OnCleanup(func() {
		if a.clickGuard == g {
			a.clickGuard = nil
		}
	})
}
