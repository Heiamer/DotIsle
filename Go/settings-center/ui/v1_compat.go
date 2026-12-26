package ui

import (
	"reflect"
	"sync"
	"time"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// v1AppSignals holds the reactive signals attached to an App instance in MyGo v1.0.
// Keeping them in a side table avoids adding unexported fields that might interfere
// with struct literals in tests.
type v1AppSignals struct {
	rev         *ui.Signal[uint64]
	pageSig     *ui.Signal[int]
	building    bool
	hasTheme    bool
	lastTheme   ui.Theme
	routePage   string
	scrollWatch map[*ui.ScrollState]bool
	routeStart  time.Time
	routeAnim   bool
}

func (a *App) applyTheme(c *ui.Context, th ui.Theme) {
	st := a.signals()
	if st.hasTheme && st.lastTheme == th {
		return
	}
	st.lastTheme = th
	st.hasTheme = true
	c.SetTheme(&th)
}

func baseTheme(dark bool) ui.Theme {
	if dark {
		return *ui.DarkTheme()
	}
	return *ui.LightTheme()
}

var (
	v1SignalsMu     sync.Mutex
	v1Signals       = map[*App]*v1AppSignals{}
	currentBuildApp *App
)

func ensureScroll(st *ui.ScrollState) *ui.ScrollState {
	if st == nil {
		return ui.NewScrollState()
	}
	// Field 0 of ui.ScrollState is the internal signal pointer (`place`).
	// Checking it directly detects zero-value structs even after a value reset.
	if reflect.ValueOf(st).Elem().Field(0).IsNil() {
		*st = *ui.NewScrollState()
	}
	return st
}

// scrollYOf returns the current vertical scroll offset (or pending ScrollTo
// target) without subscribing the enclosing ui.Dynamic to maxY layout writes.
// When the vertical offset itself changes, an effect triggers a rebuild.
func (a *App) scrollYOf(st *ui.ScrollState) float32 {
	s := ensureScroll(st)
	var cur float32
	ui.Untrack(func() struct{} {
		if _, ty, ok := s.Target(); ok {
			cur = ty
		} else {
			cur = s.Y()
		}
		return struct{}{}
	})
	// Virtualized lists can read the same offset hundreds of times per build.
	// One subscription per scroll state suffices for this Dynamic lifetime.
	if a == currentBuildApp && a != nil {
		signals := a.signals()
		if signals.scrollWatch[s] {
			return cur
		}
		if signals.scrollWatch == nil {
			signals.scrollWatch = make(map[*ui.ScrollState]bool)
		}
		signals.scrollWatch[s] = true
	}
	last := cur
	ui.Effect(func() {
		y := s.Y()
		if y != last {
			last = y
			if a != nil {
				a.requestRebuild()
			}
		}
	})
	return cur
}

// wrapClick binds an onClick handler to the currently building App so state
// mutations made inside legacy callbacks trigger a MyGo v1.0 reactive rebuild.
func wrapClick(fn func()) func() {
	if fn == nil {
		return nil
	}
	app := currentBuildApp
	return func() {
		fn()
		if app != nil {
			app.Refresh()
		}
	}
}

func (a *App) signals() *v1AppSignals {
	v1SignalsMu.Lock()
	defer v1SignalsMu.Unlock()
	st := v1Signals[a]
	if st == nil {
		st = &v1AppSignals{
			rev:     ui.NewSignal[uint64](0),
			pageSig: ui.NewSignal(a.Page),
		}
		v1Signals[a] = st
	}
	return st
}

// viewDynamic wraps a sub-view function in MyGo v1.0's ui.Dynamic bound to a's
// reactive revision signal and currentBuildApp so isolated widget tests rebuild
// on Refresh() and wrapClick callbacks.
func (a *App) viewDynamic(fn func()) func() {
	return func() {
		st := a.signals()
		ui.Dynamic(func() {
			_ = st.rev.Get()
			prevApp := currentBuildApp
			currentBuildApp = a
			st.building = true
			st.scrollWatch = nil
			defer func() {
				st.building = false
				currentBuildApp = prevApp
			}()
			fn()
		})
	}
}

// requestRebuild bumps the App's reactive revision signal so the retained v1.0
// dynamic view subtree updates immediately on state mutations.
func (a *App) requestRebuild() {
	if a == nil {
		return
	}
	if deckDragging || a.overview.dragging != "" || a.overview.pressed != "" {
		return
	}
	st := a.signals()
	if st.building {
		return
	}
	if st.pageSig.Peek() != a.Page {
		st.pageSig.Set(a.Page)
	}
	st.rev.Set(st.rev.Peek() + 1)
}

// dialogBaseCompat bridges legacy *bool dialog flags to MyGo v1.0's *ui.Signal[bool]
// DialogBase API while keeping the caller's bool pointer synchronized on dismiss.
func dialogBaseCompat(open *bool, onClose func(), fn func(backdrop, panel ui.Element)) {
	if open == nil || !*open {
		return
	}
	sig := ui.NewSignal(*open)
	ui.Effect(func() {
		if !sig.Get() && *open {
			*open = false
			if onClose != nil {
				onClose()
			}
		}
	})
	ui.DialogBase(sig, fn)
}

func borderAttr(col s.Color) s.Attr {
	return s.Of(s.BorderWidth(1), s.BorderColor(col))
}

func shadowAttr(x, y, blur float32, col s.Color) s.Attr {
	return s.Shadow(s.BoxShadow{X: x, Y: y, Blur: blur, Color: col})
}

func insetShadowAttr(x, y, blur float32, col s.Color) s.Attr {
	return s.Shadow(s.BoxShadow{X: x, Y: y, Blur: blur, Color: col, Inset: true})
}

// requestAnimFrame schedules a single next-frame rebuild via MyGo v1.0's ui.OnFrame.
func requestAnimFrame(fn func()) {
	if fn == nil {
		if currentBuildApp == nil {
			return
		}
		fn = currentBuildApp.requestRebuild
	}
	ui.OnFrame(func(ui.Frame) bool {
		fn()
		return false
	})
}

func (a *App) requestAnimFrame() {
	if a == nil {
		return
	}
	requestAnimFrame(a.requestRebuild)
}

// routeEntranceProgress drives the subtle upward fade-in when switching pages
// in either shell, surviving top-level ui.Dynamic rebuilds while honoring
// reduced-motion preferences with zero idle frames once settled.
func (a *App) routeEntranceProgress(page string, duration time.Duration, reduced bool) float32 {
	st := a.signals()
	now := ui.Current().Now()
	if !a.contentMounted {
		st.routePage = page
		st.routeAnim = false
		return 1
	}
	if st.routePage != page {
		st.routePage = page
		if reduced {
			st.routeAnim = false
			return 1
		}
		st.routeStart = now
		st.routeAnim = true
	}
	if !st.routeAnim {
		return 1
	}
	if reduced {
		st.routeAnim = false
		return 1
	}
	t := clampF64(float64(now.Sub(st.routeStart))/float64(duration), 0, 1)
	if t >= 1 {
		st.routeAnim = false
		return 1
	}
	a.requestAnimFrame()
	return motionEase(float32(t))
}
