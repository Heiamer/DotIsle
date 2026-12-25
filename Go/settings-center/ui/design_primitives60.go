// Standard 6.0 / v3.0 Control Center component primitives.
// Every new page, extension detail view, and dialog should compose these
// primitives and themes.Tokens60 rather than hardcoding colors or magic layout numbers.
// See Go/settings-center/ui/DESIGN_SYSTEM.md for the full contract.
package ui

import (
	"dotisle/settings/themes"

	"github.com/egoist/mygo/ui"
)

// Named Button60 variants matching Button60's kind parameter.
const (
	ButtonKindPrimary   = 0
	ButtonKindSecondary = 1
	ButtonKindText      = 2
	ButtonKindInset     = 3
)

// SectionHeader60 renders a unified section heading with optional secondary subtitle
// and returns the next Y coordinate below the header.
func SectionHeader60(c *ui.Context, t *tokens60, title, subtitle string, x, y, w float32) float32 {
	heading60(c, title, x, y, themes.TypeSectionTitle60.Size, t.text, w)
	nextY := y + themes.TypeSectionTitle60.LineHeight + themes.SpaceXS60
	if subtitle != "" {
		label60(c, subtitle, x, nextY, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, w)
		nextY += themes.TypeCaption60.LineHeight + themes.SpaceSM60
	} else {
		nextY += themes.SpaceXS60
	}
	return nextY
}

// Badge60 renders a semantic status pill strictly driven by Palette60.StatusTone
// and returns the pill width so callers can chain badges horizontally.
func Badge60(c *ui.Context, t *tokens60, tone themes.StatusTone60, text string, x, y float32) float32 {
	colors := t.spec.StatusTone(tone)
	w := textWidth60(text, themes.TypeBadge60.Size) + themes.SpaceMD60*2
	if w < 44 {
		w = 44
	}
	h := float32(22)
	pill := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(themes.RadiusTag60).Background(Col(colors.Background)).IgnoreInput(true)
	if t.highContrast {
		pill.Border(1, Col(colors.Border))
	}
	pill.Children(func() {
		centered60(c, text, 0, 0, w, h, themes.TypeBadge60.Size, colors.Foreground, themes.TypeBadge60.Weight)
	})
	return w
}

// SettingRow60 renders a standardized setting row (title + optional description +
// right-aligned trailing control slot + optional bottom hairline divider) and returns
// the next Y coordinate.
func SettingRow60(c *ui.Context, t *tokens60, x, y, w float32, title, desc string, divider bool, trailing func(rx, ry, rh float32)) float32 {
	h := themes.RowHeight44
	if desc != "" {
		h = themes.RowHeight56
	}
	textMaxW := w - 148
	if textMaxW < 120 {
		textMaxW = w * 0.6
	}
	if desc == "" {
		label60(c, title, x, y+(h-themes.TypeBodyStrong60.LineHeight)*0.5, themes.TypeBodyStrong60.Size, t.text, themes.TypeBodyStrong60.Weight, textMaxW)
	} else {
		topPad := (h - (themes.TypeBodyStrong60.LineHeight + themes.TypeCaption60.LineHeight + 2)) * 0.5
		label60(c, title, x, y+topPad, themes.TypeBodyStrong60.Size, t.text, themes.TypeBodyStrong60.Weight, textMaxW)
		label60(c, desc, x, y+topPad+themes.TypeBodyStrong60.LineHeight+2, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, textMaxW)
	}
	if trailing != nil {
		trailing(x+w, y, h)
	}
	if divider {
		rule60(c, t, x, y+h-1, w)
	}
	return y + h
}

// StatusBanner60 renders an inline semantic banner (info / success / warning / critical)
// with an optional right-aligned action button, returning the next Y coordinate.
func StatusBanner60(c *ui.Context, t *tokens60, tone themes.StatusTone60, iconName, title, detail string, x, y, w float32, actionLabel string, onAction func()) float32 {
	colors := t.spec.StatusTone(tone)
	h := float32(52)
	if detail != "" {
		h = 64
	}
	box := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).
		Radius(themes.RadiusInset60).Background(Col(colors.Background)).
		Border(1, Col(colors.Border))
	box.Children(func() {
		textX := themes.SpaceLG60
		if iconName != "" {
			icon60(c, iconName, themes.SpaceMD60, (h-20)*0.5, 20, colors.Foreground)
			textX = themes.SpaceMD60 + 28
		}
		btnW := float32(0)
		if actionLabel != "" && onAction != nil {
			btnW = textWidth60(actionLabel, themes.TypeCaption60.Size) + themes.SpaceLG60*2
			if btnW < 76 {
				btnW = 76
			}
			Button60(c, t, actionLabel, w-btnW-themes.SpaceMD60, (h-themes.ControlHSM60)*0.5, btnW, themes.ControlHSM60, actionLabel, "", ButtonKindSecondary, true, onAction)
		}
		textMaxW := w - textX - btnW - themes.SpaceLG60
		if detail == "" {
			label60(c, title, textX, (h-themes.TypeBodyStrong60.LineHeight)*0.5, themes.TypeBodyStrong60.Size, colors.Foreground, themes.TypeBodyStrong60.Weight, textMaxW)
		} else {
			topPad := (h - (themes.TypeBodyStrong60.LineHeight + themes.TypeCaption60.LineHeight + 2)) * 0.5
			label60(c, title, textX, topPad, themes.TypeBodyStrong60.Size, colors.Foreground, themes.TypeBodyStrong60.Weight, textMaxW)
			label60(c, detail, textX, topPad+themes.TypeBodyStrong60.LineHeight+2, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, textMaxW)
		}
	})
	return y + h + themes.SpaceMD60
}

// EmptyState60 renders a centered empty-state placeholder inside a card60 container
// with an icon, title, explanatory copy, and optional primary action button.
func EmptyState60(c *ui.Context, t *tokens60, iconName, title, detail string, x, y, w, h float32, actionLabel string, onAction func()) {
	card := card60(c, t, x, y, w, h, themes.RadiusCard60)
	card.Children(func() {
		contentH := float32(36 + themes.SpaceSM60 + themes.TypeSectionTitle60.LineHeight)
		if detail != "" {
			contentH += themes.SpaceXS60 + themes.TypeCaption60.LineHeight
		}
		if actionLabel != "" && onAction != nil {
			contentH += themes.SpaceLG60 + themes.ControlHMD60
		}
		cy := (h - contentH) * 0.5
		if cy < themes.SpaceLG60 {
			cy = themes.SpaceLG60
		}
		if iconName != "" {
			iconWrap := ui.Box(c).Absolute().Left((w-36)*0.5).Top(cy).Width(36).Height(36).
				Radius(themes.RadiusInset60).Background(Col(t.inset)).IgnoreInput(true)
			iconWrap.Children(func() {
				icon60(c, iconName, 8, 8, 20, t.secondary)
			})
			cy += 36 + themes.SpaceSM60
		}
		centered60(c, title, themes.SpaceXL60, cy, w-themes.SpaceXL60*2, themes.TypeSectionTitle60.LineHeight, themes.TypeSectionTitle60.Size, t.text, themes.TypeSectionTitle60.Weight)
		cy += themes.TypeSectionTitle60.LineHeight + themes.SpaceXS60
		if detail != "" {
			centered60(c, detail, themes.SpaceXL60, cy, w-themes.SpaceXL60*2, themes.TypeCaption60.LineHeight, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight)
			cy += themes.TypeCaption60.LineHeight
		}
		if actionLabel != "" && onAction != nil {
			cy += themes.SpaceLG60
			btnW := textWidth60(actionLabel, themes.TypeBodyStrong60.Size) + themes.SpaceXL60*2
			if btnW < 112 {
				btnW = 112
			}
			Button60(c, t, actionLabel, (w-btnW)*0.5, cy, btnW, themes.ControlHMD60, actionLabel, "", ButtonKindPrimary, true, onAction)
		}
	})
}
