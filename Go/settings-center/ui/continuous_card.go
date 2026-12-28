package ui

import (
	"github.com/egoist/mygo/ui"
)

// Two cubic segments per corner meet straight edges with zero curvature.
// This matches dotisle-render::draw::continuous_rect, including radius clamping.
func continuousCardPath(r ui.Rect, radius float32) *ui.Path {
	a := max(float32(0), min(radius, min(r.W, r.H)/2))
	var p ui.Path
	corner := func(cx, cy, xx, xy, yx, yy float32) {
		pt := func(x, y float32) (float32, float32) { return cx + (xx*x+yx*y)*a, cy + (xy*x+yy*y)*a }
		x1, y1 := pt(.62, 0)
		x2, y2 := pt(.40, 0)
		x3, y3 := pt(.20, .20)
		p.CubeTo(x1, y1, x2, y2, x3, y3)
		x1, y1 = pt(0, .40)
		x2, y2 = pt(0, .62)
		x3, y3 = pt(0, 1)
		p.CubeTo(x1, y1, x2, y2, x3, y3)
	}
	right, bottom := r.X+r.W, r.Y+r.H
	p.MoveTo(right-a, r.Y)
	corner(right, r.Y, -1, 0, 0, 1)
	p.LineTo(right, bottom-a)
	corner(right, bottom, 0, -1, -1, 0)
	p.LineTo(r.X+a, bottom)
	corner(r.X, bottom, 1, 0, 0, -1)
	p.LineTo(r.X, r.Y+a)
	corner(r.X, r.Y, 0, 1, 1, 0)
	p.Close()
	return &p
}

// continuousCardStyle paints the same flat card as card60 on 5.x views.
func continuousCardStyle(e *ui.Element, p *Palette, rgb uint32, radius float32) {
	flatSurface60(e, p, rgb, radius)
	elevationStyle(e, p, elevationCard)
}
