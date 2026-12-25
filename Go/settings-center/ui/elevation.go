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

// Shadows are static GPU primitives; elevation follows the top-left 32deg natural daylight.
func elevationStyle(e *ui.Element, p *Palette, level surfaceElevation) {
	e.Style(style.Shadow(style.BoxShadow{}))
	shadowRGB := uint32(0x1E293B)
	contact, ambient := .055, .085
	if p != nil && p.Dark {
		shadowRGB = 0x000000
		contact, ambient = .28, .48
	}
	switch level {
	case elevationControl:
		e.Style(style.Shadow(
			style.BoxShadow{X: 0, Y: 1, Blur: 2, Spread: 0, Color: AlphaCol(shadowRGB, contact)},
			style.BoxShadow{X: 0, Y: 3, Blur: 8, Spread: -2, Color: AlphaCol(shadowRGB, ambient*0.5)},
		))
	case elevationCard:
		e.Style(style.Shadow(
			style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(shadowRGB, contact)},
			style.BoxShadow{X: 1, Y: 10, Blur: 26, Spread: -8, Color: AlphaCol(shadowRGB, ambient)},
		))
	case elevationPopover:
		e.Style(style.Shadow(
			style.BoxShadow{X: 0, Y: 3, Blur: 8, Spread: -1, Color: AlphaCol(shadowRGB, contact*1.4)},
			style.BoxShadow{X: 1, Y: 18, Blur: 42, Spread: -8, Color: AlphaCol(shadowRGB, ambient*1.55)},
		))
	case elevationDialog:
		e.Style(style.Shadow(
			style.BoxShadow{X: 0, Y: 4, Blur: 12, Spread: -1, Color: AlphaCol(shadowRGB, contact*1.65)},
			style.BoxShadow{X: 2, Y: 26, Blur: 64, Spread: -10, Color: AlphaCol(shadowRGB, ambient*1.90)},
		))
	}
}
