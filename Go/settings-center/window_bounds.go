package main

import "github.com/egoist/mygo"

// activeMonitorWorkAreasFn enumerates active monitor work areas in MyGo DIP
// coordinates (primary display first). Overridable in unit tests.
var activeMonitorWorkAreasFn = activeMonitorWorkAreas

func activeMonitorWorkAreas() []mygo.Rectangle {
	displays := mygo.Screen.Displays()
	areas := make([]mygo.Rectangle, 0, len(displays))
	for _, d := range displays {
		wa := d.WorkArea
		if wa.Width <= 0 || wa.Height <= 0 {
			wa = d.Bounds
		}
		if wa.Width > 0 && wa.Height > 0 {
			areas = append(areas, wa)
		}
	}
	return areas
}

// clampInitialWindowSize caps a default (unpositioned) window size so it fits
// inside the primary monitor's work area on compact or high-DPI displays.
func clampInitialWindowSize(width, height int, monitors []mygo.Rectangle) (int, int) {
	for _, m := range monitors {
		if m.Width > 0 && m.Height > 0 {
			if width > m.Width {
				width = m.Width
			}
			if height > m.Height {
				height = m.Height
			}
			return width, height
		}
	}
	return width, height
}

// clampWindowBounds validates a saved or current window rectangle against the
// currently active monitor work areas. It returns ok=false only when no valid
// monitor work area is available.
//
// Rules:
//   - If saved overlaps at least one monitor work area, pick the monitor with
//     the largest overlap area (preserving windows on negative-coordinate
//     secondary monitors without false clamping).
//   - Otherwise (e.g. disconnected monitor or parked off-screen coordinates),
//     pick the nearest monitor work area by squared Euclidean distance from
//     saved's center (tie-breaking toward the first/primary monitor).
//   - Enforce minimum visible dimensions (minW, minH), capped to the target
//     work area size when a monitor shrinks or DPI scaling increases.
//   - Clamp X and Y so the full window lies inside the target work area.
func clampWindowBounds(saved mygo.Rectangle, monitors []mygo.Rectangle, minW, minH int) (mygo.Rectangle, bool) {
	valid := make([]mygo.Rectangle, 0, len(monitors))
	for _, m := range monitors {
		if m.Width > 0 && m.Height > 0 {
			valid = append(valid, m)
		}
	}
	if len(valid) == 0 {
		return mygo.Rectangle{}, false
	}

	if minW < 1 {
		minW = 1
	}
	if minH < 1 {
		minH = 1
	}

	w := saved.Width
	h := saved.Height
	if w < minW {
		w = minW
	}
	if h < minH {
		h = minH
	}

	// Build a normalized rect for overlap / center calculations.
	probe := mygo.Rectangle{X: saved.X, Y: saved.Y, Width: w, Height: h}

	target := valid[0]
	var maxOverlap int64
	for _, m := range valid {
		area := rectIntersectionArea(probe, m)
		if area > maxOverlap {
			maxOverlap = area
			target = m
		}
	}

	if maxOverlap == 0 {
		cx := int64(probe.X) + int64(probe.Width)/2
		cy := int64(probe.Y) + int64(probe.Height)/2
		bestDist := pointToRectDistSq(cx, cy, valid[0])
		target = valid[0]
		for _, m := range valid[1:] {
			if d := pointToRectDistSq(cx, cy, m); d < bestDist {
				bestDist = d
				target = m
			}
		}
	}

	if w > target.Width {
		w = target.Width
	}
	if h > target.Height {
		h = target.Height
	}

	x := saved.X
	maxX := target.X + target.Width - w
	if x < target.X {
		x = target.X
	} else if x > maxX {
		x = maxX
	}

	y := saved.Y
	maxY := target.Y + target.Height - h
	if y < target.Y {
		y = target.Y
	} else if y > maxY {
		y = maxY
	}

	return mygo.Rectangle{X: x, Y: y, Width: w, Height: h}, true
}

func rectIntersectionArea(a, b mygo.Rectangle) int64 {
	left := max(a.X, b.X)
	top := max(a.Y, b.Y)
	right := min(a.X+a.Width, b.X+b.Width)
	bottom := min(a.Y+a.Height, b.Y+b.Height)
	if right <= left || bottom <= top {
		return 0
	}
	return int64(right-left) * int64(bottom-top)
}

func pointToRectDistSq(px, py int64, r mygo.Rectangle) int64 {
	left := int64(r.X)
	right := int64(r.X) + int64(r.Width)
	top := int64(r.Y)
	bottom := int64(r.Y) + int64(r.Height)

	var dx int64
	if px < left {
		dx = left - px
	} else if px > right {
		dx = px - right
	}

	var dy int64
	if py < top {
		dy = top - py
	} else if py > bottom {
		dy = py - bottom
	}
	return dx*dx + dy*dy
}
