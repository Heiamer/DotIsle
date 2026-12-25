package main

// WorkArea represents a monitor's usable work area in virtual screen coordinates.
type WorkArea struct {
	Left    int
	Top     int
	Right   int
	Bottom  int
	Primary bool
}

func (w WorkArea) valid() bool {
	return w.Right > w.Left && w.Bottom > w.Top
}

func (w WorkArea) width() int {
	return w.Right - w.Left
}

func (w WorkArea) height() int {
	return w.Bottom - w.Top
}

// WindowRect represents a top-left window position and size.
type WindowRect struct {
	X      int
	Y      int
	Width  int
	Height int
}

func rectIntersectionArea(r WindowRect, wa WorkArea) int64 {
	if r.Width <= 0 || r.Height <= 0 || !wa.valid() {
		return 0
	}
	l := max(r.X, wa.Left)
	t := max(r.Y, wa.Top)
	ri := min(r.X+r.Width, wa.Right)
	b := min(r.Y+r.Height, wa.Bottom)
	if ri <= l || b <= t {
		return 0
	}
	return int64(ri-l) * int64(b-t)
}

// ClampWindowPosition keeps a restored settings window visible after monitor
// hotplug, resolution change, or DPI change while preserving valid negative-coordinate
// secondary monitor placements.
func ClampWindowPosition(desired WindowRect, monitors []WorkArea) (WindowRect, bool) {
	if desired.Width <= 0 || desired.Height <= 0 || len(monitors) == 0 {
		return desired, false
	}

	var bestOverlap *WorkArea
	var bestArea int64
	var primary *WorkArea

	for i := range monitors {
		m := &monitors[i]
		if !m.valid() {
			continue
		}
		if m.Primary && primary == nil {
			primary = m
		}
		if area := rectIntersectionArea(desired, *m); area > bestArea {
			bestArea = area
			bestOverlap = m
		}
	}
	if primary == nil {
		for i := range monitors {
			if monitors[i].valid() {
				primary = &monitors[i]
				break
			}
		}
	}
	if primary == nil {
		return desired, false
	}

	// If the window is completely off-screen (e.g. its monitor was unplugged),
	// center it safely inside the primary monitor's work area.
	if bestOverlap == nil || bestArea == 0 {
		wa := *primary
		w := min(desired.Width, wa.width())
		h := min(desired.Height, wa.height())
		x := wa.Left + (wa.width()-w)/2
		y := wa.Top + (wa.height()-h)/2
		out := WindowRect{X: x, Y: y, Width: desired.Width, Height: desired.Height}
		return out, out.X != desired.X || out.Y != desired.Y
	}

	// Otherwise clamp into the best overlapping monitor's work area so the titlebar
	// and body remain reachable (supports negative-coordinate left/top monitors).
	wa := *bestOverlap
	maxX := max(wa.Left, wa.Right-desired.Width)
	maxY := max(wa.Top, wa.Bottom-desired.Height)
	clampedX := min(max(desired.X, wa.Left), maxX)
	clampedY := min(max(desired.Y, wa.Top), maxY)
	out := WindowRect{X: clampedX, Y: clampedY, Width: desired.Width, Height: desired.Height}
	return out, out.X != desired.X || out.Y != desired.Y
}
