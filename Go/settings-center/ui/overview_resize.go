package ui

import (
	"dotisle/settings/prefs"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"math"
)

func overviewLayoutSized(keys []string, sizes map[string]prefs.CardSize, x, y, w float32) []overviewRect {
	defaults := overviewLayout(keys, x, y, w)
	out := make([]overviewRect, 0, len(keys))
	// A skyline lets a tall card sit beside two shorter cards without overlaps.
	columns := overviewColumns(w)
	unit := (w - float32(columns-1)*16) / float32(columns)
	skyline := make([]float32, columns)
	for i := range skyline {
		skyline[i] = y
	}
	for i, key := range keys {
		span := int(math.Round(float64((defaults[i].w + 16) / (unit + 16))))
		h := overviewCardHeight
		if size, ok := sizes[key]; ok {
			span = int(math.Round(float64(size.Width * float32(columns))))
			span = max(3, min(columns, span))
			h = max(overviewCardHeight, min(float32(560), size.Height))
		}
		best, bestY := 0, float32(math.MaxFloat32)
		for col := 0; col+span <= columns; col++ {
			yy := y
			for j := col; j < col+span; j++ {
				yy = max(yy, skyline[j])
			}
			if yy < bestY {
				best, bestY = col, yy
			}
		}
		r := overviewRect{key, x + float32(best)*(unit+16), bestY, float32(span)*(unit+16) - 16, h}
		out = append(out, r)
		for col := best; col < best+span; col++ {
			skyline[col] = bestY + h + 16
		}
	}
	return out
}

// cancelOverviewGesture releases transient state before its handles leave the view.
func (a *App) cancelOverviewGesture() {
	a.finishOverviewResize(false)
	a.overview.pressed, a.overview.dragging, a.overview.target = "", "", ""
}

func (a *App) setOverviewView(view string) {
	a.cancelOverviewGesture()
	a.overview.edit = false
	a.overview.config.View = view
	// TODO(mygo 1.0): a ui.ScrollState is made with ui.NewScrollState() and bound with .TrackScroll(state); read its X(), Y(), MaxX() and MaxY(), and scroll with state.ScrollTo(x, y) (math.MaxFloat32 is the end)
	a.Scroll[PageHome] = ui.ScrollState{}
	a.saveOverview()
}

func (a *App) finishOverviewResize(commit bool) {
	st := &a.overview
	if st.resizing == "" {
		return
	}
	if commit {
		if st.config.Sizes == nil {
			st.config.Sizes = map[string]prefs.CardSize{}
		}
		columns := float32(overviewColumns(st.resizeCanvas))
		unit := (st.resizeCanvas + 16) / columns
		span := max(float32(3), min(columns, float32(math.Round(float64((st.resizeW+16)/unit)))))
		st.config.Sizes[st.resizing] = prefs.CardSize{Width: span / columns, Height: float32(math.Round(float64(st.resizeH/8))) * 8}
		a.saveOverview()
	}
	st.resizing = ""
}

func (a *App) overviewResizeHandle(r overviewRect, canvas float32) {
	st, s := &a.overview, &a.Palette.Scheme
	if !st.edit {
		return
	}
	x, y := r.x+r.w-34, r.y+r.h-34
	// TODO(mygo 1.0): .Left(x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	handle := ui.ButtonBase().Key("resize-"+r.key).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(34), style.Height(34), style.Radius(12), style.Cursor(style.CursorResizeNWSE)).Label("调整大小" + overviewName(r.key))
	handle.OnKey(func(ev ui.KeyEvent) bool {
		if st.dragging != "" {
			return false
		}
		cols := float32(overviewColumns(canvas))
		unit := (canvas + 16) / cols
		minimum := 3*unit - 16
		nextW, nextH := r.w, r.h
		switch ev.Key {
		case ui.KeyLeft:
			nextW = max(minimum, r.w-unit)
		case ui.KeyRight:
			nextW = min(canvas-r.x+st.resizeOrigin, r.w+unit)
		case ui.KeyUp:
			nextH = max(overviewCardHeight, r.h-24)
		case ui.KeyDown:
			nextH = min(float32(560), r.h+24)
		default:
			return false
		}
		st.resizing = r.key
		st.resizeCanvas = canvas
		st.resizeW, st.resizeH = nextW, nextH
		a.finishOverviewResize(true)
		a.requestRebuild()
		return true
	})
	handle.OnPointer(func(ev ui.PointerEvent) {
		switch ev.Kind {
		case ui.PointerPress:
			if ev.Button != 0 || st.dragging != "" {
				return
			}
			st.resizing = r.key
			st.resizeStartX = x + ev.X
			st.resizeStartY = y + ev.Y
			st.resizeInitialW, st.resizeInitialH = r.w, r.h
			st.resizeW, st.resizeH = r.w, r.h
			st.resizeCanvas = canvas
		case ui.PointerMove:
			if st.resizing != r.key {
				return
			}
			minimum := 3*(canvas+16)/float32(overviewColumns(canvas)) - 16
			st.resizeW = max(minimum, min(canvas-r.x+st.resizeOrigin, st.resizeInitialW+x+ev.X-st.resizeStartX))
			st.resizeH = max(overviewCardHeight, min(float32(560), st.resizeInitialH+y+ev.Y-st.resizeStartY))
		case ui.PointerRelease:
			if st.resizing == r.key {
				a.finishOverviewResize(true)
				a.requestRebuild()
			}
		case ui.PointerCancel:
			if st.resizing == r.key {
				a.finishOverviewResize(false)
				a.requestRebuild()
			}
		}
	})
	handle.Children(func() {
		for i := 0; i < 3; i++ {
			// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .45)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(13+float32(i)*4), style.Top(24-float32(i)*4), style.Width(3), style.Height(3), style.Radius(1.5), style.Background(AlphaCol(s.OnSurface, .45))).IgnoreInput(true)
		}
	})
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if st.resizing == r.key {
		// TODO(mygo 1.0): .Left(r.x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(r.y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(st.resizeW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(st.resizeH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.Primary, .035)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Border(AlphaCol(s.Primary, .7)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(r.x), style.Top(r.y), style.Width(st.resizeW), style.Height(st.resizeH), style.Radius(22), style.Background(AlphaCol(s.Primary, .035)), style.BorderWidth(2), style.BorderColor(AlphaCol(s.Primary, .7))).IgnoreInput(true)
	}
}
