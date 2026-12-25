package ui

import (
	"sync"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// v1AppSignals holds the reactive signals attached to an App instance in MyGo v1.0.
// Keeping them in a side table avoids adding unexported fields that might interfere
// with struct literals in tests.
type v1AppSignals struct {
	rev      *ui.Signal[uint64]
	pageSig  *ui.Signal[int]
	building bool
}

func baseTheme(dark bool) ui.Theme {
	if dark {
		return *ui.DarkTheme()
	}
	return *ui.LightTheme()
}

var (
	v1SignalsMu  sync.Mutex
	v1Signals    = map[*App]*v1AppSignals{}
	v1ScrollMu   sync.Mutex
	v1ScrollInit = map[*ui.ScrollState]bool{}
)

func ensureScroll(st *ui.ScrollState) *ui.ScrollState {
	if st == nil {
		return ui.NewScrollState()
	}
	v1ScrollMu.Lock()
	if !v1ScrollInit[st] {
		*st = *ui.NewScrollState()
		v1ScrollInit[st] = true
	}
	v1ScrollMu.Unlock()
	return st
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

// requestRebuild bumps the App's reactive revision signal so the retained v1.0
// dynamic view subtree updates immediately on state mutations.
func (a *App) requestRebuild() {
	if a == nil {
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
		return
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
