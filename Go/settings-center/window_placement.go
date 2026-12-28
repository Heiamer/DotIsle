package main

// WorkArea represents a monitor's usable work area in virtual screen coordinates.
type WorkArea struct {
	Left    int
	Top     int
	Right   int
	Bottom  int
	Primary bool
}

// PhysicalMonitor holds a monitor's physical pixel bounds, work area, and effective DPI.
type PhysicalMonitor struct {
	Bounds  WorkArea
	Work    WorkArea
	DPI     uint32
	Primary bool
}

func scaleDIPFloorHalfUp(v, num, den int) int {
	if den <= 0 {
		return v
	}
	n := 2*v*num + den
	d := 2 * den
	q := n / d
	if n%d != 0 && ((n < 0) != (d < 0)) {
		q--
	}
	return q
}

// ConvertPhysicalMonitorsToDIPWorkAreas converts physical multi-monitor work areas
// into MyGo's unified non-overlapping DIP coordinate space:
// each display's origin is scaled by the smallest DPI across all monitors, and offsets
// within that display are scaled by the display's own effective DPI.
func ConvertPhysicalMonitorsToDIPWorkAreas(monitors []PhysicalMonitor) []WorkArea {
	if len(monitors) == 0 {
		return nil
	}
	minDPI := 0
	for _, m := range monitors {
		dpi := int(m.DPI)
		if dpi < 48 || dpi > 480 {
			dpi = 96
		}
		if minDPI == 0 || dpi < minDPI {
			minDPI = dpi
		}
	}
	if minDPI <= 0 {
		minDPI = 96
	}
	out := make([]WorkArea, 0, len(monitors))
	for _, m := range monitors {
		if !m.Work.valid() {
			continue
		}
		dpi := int(m.DPI)
		if dpi < 48 || dpi > 480 {
			dpi = 96
		}
		originX, originY := m.Bounds.Left, m.Bounds.Top
		if !m.Bounds.valid() {
			originX, originY = m.Work.Left, m.Work.Top
		}
		dipOriginX := scaleDIPFloorHalfUp(originX, 96, minDPI)
		dipOriginY := scaleDIPFloorHalfUp(originY, 96, minDPI)
		left := dipOriginX + scaleDIPFloorHalfUp(m.Work.Left-originX, 96, dpi)
		top := dipOriginY + scaleDIPFloorHalfUp(m.Work.Top-originY, 96, dpi)
		right := dipOriginX + scaleDIPFloorHalfUp(m.Work.Right-originX, 96, dpi)
		bottom := dipOriginY + scaleDIPFloorHalfUp(m.Work.Bottom-originY, 96, dpi)
		out = append(out, WorkArea{
			Left:    left,
			Top:     top,
			Right:   right,
			Bottom:  bottom,
			Primary: m.Primary,
		})
	}
	return out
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
