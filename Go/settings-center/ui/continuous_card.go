package ui

import (
	"github.com/egoist/mygo/ui"
)

// continuousCardStyle paints the same flat card as card60 on 5.x views.
func continuousCardStyle(e *ui.Element, p *Palette, rgb uint32, radius float32) {
	flatSurface60(e, p, rgb, radius)
	elevationStyle(e, p, elevationCard)
}
