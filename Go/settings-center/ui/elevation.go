package ui

import "github.com/egoist/mygo/ui"

type surfaceElevation uint8

const (
	elevationControl surfaceElevation = iota
	elevationCard
	elevationPopover
	elevationDialog
)

// ColorOS 17 (COUI) uses zero-shadow layered surfaces for cards and standard
// controls, reserving subtle elevation strictly for floating popovers and dialogs.
func elevationStyle(e *ui.Element, p *Palette, level surfaceElevation) {
	e.NoShadow()
	if level == elevationControl || level == elevationCard {
		return
	}
	shadowRGB := uint32(0x1E293B)
	contact, ambient := .045, .075
	if p != nil && p.Dark {
		shadowRGB = 0x000000
		contact, ambient = .22, .38
	}
	switch level {
	case elevationPopover:
		e.Shadow(0, 3, 10, -1, AlphaCol(shadowRGB, contact*1.3)).
			Shadow(0, 14, 34, -8, AlphaCol(shadowRGB, ambient*1.35))
	case elevationDialog:
		e.Shadow(0, 4, 12, -1, AlphaCol(shadowRGB, contact*1.5)).
			Shadow(0, 20, 48, -10, AlphaCol(shadowRGB, ambient*1.6))
	}
}
