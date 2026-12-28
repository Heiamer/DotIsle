package ui

import (
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type surfaceElevation uint8

const (
	elevationControl surfaceElevation = iota
	elevationCard
	elevationPopover
	elevationDialog
)

// elevationStyle gives cards one soft contact shadow; only floating layers cast more.
func elevationStyle(e *ui.Element, p *Palette, level surfaceElevation) {
	e.Style(style.Shadow(style.BoxShadow{}))
	if p != nil && p.HighContrast {
		return
	}
	rgb, near, far := uint32(0x18181B), .055, .14
	if p != nil && p.Dark {
		rgb, near, far = 0x000000, .22, .46
	}
	contact := style.BoxShadow{Y: 1, Blur: 3, Color: AlphaCol(rgb, near)}
	switch level {
	case elevationCard:
		e.Style(style.Shadow(contact))
	case elevationPopover:
		e.Style(style.Shadow(contact, style.BoxShadow{Y: 10, Blur: 28, Spread: -6, Color: AlphaCol(rgb, far)}))
	case elevationDialog:
		e.Style(style.Shadow(contact, style.BoxShadow{Y: 18, Blur: 48, Spread: -8, Color: AlphaCol(rgb, far*1.5)}))
	}
}
