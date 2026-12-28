// Standard 6.0 / v3.0 Control Center component primitives.
// Every new page, extension detail view, and dialog should compose these
// primitives and themes.Tokens60 rather than hardcoding colors or magic layout numbers.
// See Go/settings-center/ui/DESIGN_SYSTEM.md for the full contract.
package ui

import (
	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// Named Button60 variants matching Button60's kind parameter.
const (
	ButtonKindPrimary   = 0
	ButtonKindSecondary = 1
	ButtonKindText      = 2
	ButtonKindInset     = 3 // an unselected choice
	ButtonKindChipOn    = 4 // the selected choice
)

// SectionHeader60 renders a unified section heading with optional secondary subtitle
// and returns the next Y coordinate below the header.
func SectionHeader60(t *tokens60, title, subtitle string, x, y, w float32) float32 {
	headingLevel60(title, x, y, themes.TypeSectionTitle60.Size, t.text, w, 2)
	nextY := y + themes.TypeSectionTitle60.LineHeight + themes.SpaceXS60
	if subtitle != "" {
		label60(subtitle, x, nextY, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, w)
		nextY += themes.TypeCaption60.LineHeight + themes.SpaceSM60
	} else {
		nextY += themes.SpaceXS60
	}
	return nextY
}

// tabItem60 is an underline tab; the bar sits on the hairline its caller draws.
func tabItem60(t *tokens60, key, label, text string, x, y, w, h float32, selected bool, click func()) {
	if h < 28 {
		h = 28
	}
	reduced := t.reducedMotion || ui.Current().Preferences().ReduceMotion
	item := ui.ButtonBase().Key(key).Role(ui.RoleTab).Label(label).AccessSelected(selected).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Cursor(s.CursorPointer))
	if selected {
		item.Current(ui.CurrentPage)
	}
	hovered := ui.NewSignal(false)
	item.OnHover(func(in bool) { hovered.Set(in) })
	item.OnClick(wrapClick(click))
	item.Children(func() {
		bgAttrs := []s.Attr{
			s.Position(s.Absolute), s.Left(0), s.Top(3), s.Width(w), s.Height(h - 10), s.Radius(themes.RadiusControl60),
			s.Background(func() s.Color {
				if hovered.Get() && !selected {
					return hoverFill60(t)
				}
				return s.Transparent
			}),
		}
		if !reduced {
			bgAttrs = append(bgAttrs, ui.Animate(&ui.Transition{Animation: ui.Snappy}))
		}
		ui.Box().Style(bgAttrs...).IgnoreInput(true)
		weight, ink := 400, t.secondary
		if selected {
			weight, ink = 600, t.blue
			barAttrs := []s.Attr{
				s.Position(s.Absolute), s.Left(10), s.Top(h - 2), s.Width(w - 20),
				s.Height(2), s.Radius(1), s.Background(Col(t.blue)),
			}
			if !reduced {
				barAttrs = append(barAttrs, s.Enter(s.Opacity(0), s.Scale(0.4)), ui.Animate(&ui.Transition{Animation: ui.Snappy}))
			}
			ui.Box().Style(barAttrs...).IgnoreInput(true)
		}
		centered60(text, 0, 0, w, h-4, 13, ink, weight).IgnoreInput(true)
	})
}

// Badge60 渲染无边框的浅色胶囊徽章，返回徽章宽度便于水平排布。
func Badge60(t *tokens60, tone themes.StatusTone60, text string, x, y float32) float32 {
	colors := t.spec.StatusTone(tone)
	const h float32 = 21
	w := badgeWidth60(text)
	pill := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(h/2), s.Background(Col(colors.Background))).IgnoreInput(true)
	if t.highContrast {
		pill.Style(s.BorderWidth(1), s.BorderColor(Col(colors.Border)))
	}
	pill.Children(func() {
		centered60(text, 0, 0, w, h, themes.TypeBadge60.Size, colors.Foreground, themes.TypeBadge60.Weight)
	})
	return w
}

func badgeWidth60(text string) float32 {
	return max(42, textWidth60(text, themes.TypeBadge60.Size)+20)
}

// ProgressBar60 renders a spring-interpolated horizontal progress track with
// MyGo v1.0 native width transition.
func ProgressBar60(t *tokens60, x, y, w, h, ratio float32, fillRGB uint32) {
	if ratio < 0 {
		ratio = 0
	}
	if ratio > 1 {
		ratio = 1
	}
	rad := h * 0.5
	track := ui.Box().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(rad), s.Background(Col(t.inset)), s.Overflow(s.Clip),
	).IgnoreInput(true)
	track.Children(func() {
		fillW := w * ratio
		fillAttrs := []s.Attr{
			s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(fillW), s.Height(h),
			s.Radius(rad), s.Background(Col(fillRGB)),
		}
		if !t.reducedMotion && !ui.Current().Preferences().ReduceMotion {
			fillAttrs = append(fillAttrs, ui.Animate(&ui.Transition{Animation: ui.Snappy, Width: true}))
		}
		ui.Box().Style(fillAttrs...).IgnoreInput(true)
	})
}

// SettingRow60 renders a standardized setting row (title + optional description +
// right-aligned trailing control slot + optional bottom hairline divider) and returns
// the next Y coordinate.
func SettingRow60(t *tokens60, x, y, w float32, title, desc string, divider bool, trailing func(rx, ry, rh float32)) float32 {
	h := themes.RowHeight44
	if desc != "" {
		h = themes.RowHeight56
	}
	textMaxW := w - 148
	if textMaxW < 120 {
		textMaxW = w * 0.6
	}
	if desc == "" {
		label60(title, x, y+(h-themes.TypeBodyStrong60.LineHeight)*0.5, themes.TypeBodyStrong60.Size, t.text, themes.TypeBodyStrong60.Weight, textMaxW)
	} else {
		topPad := (h - (themes.TypeBodyStrong60.LineHeight + themes.TypeCaption60.LineHeight + 2)) * 0.5
		label60(title, x, y+topPad, themes.TypeBodyStrong60.Size, t.text, themes.TypeBodyStrong60.Weight, textMaxW)
		label60(desc, x, y+topPad+themes.TypeBodyStrong60.LineHeight+2, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, textMaxW)
	}
	if trailing != nil {
		trailing(x+w, y, h)
	}
	if divider {
		rule60(t, x, y+h-1, w)
	}
	return y + h
}

// StatusBanner60 renders an inline semantic banner (info / success / warning / critical)
// with an optional right-aligned action button, returning the next Y coordinate.
func StatusBanner60(t *tokens60, tone themes.StatusTone60, iconName, title, detail string, x, y, w float32, actionLabel string, onAction func()) float32 {
	colors := t.spec.StatusTone(tone)
	h := float32(52)
	if detail != "" {
		h = 64
	}
	attrs := []s.Attr{
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(themes.RadiusInset60), s.Background(Col(colors.Background)),
		s.BorderWidth(1), s.BorderColor(Col(colors.Border)),
	}
	if !t.reducedMotion && !ui.Current().Preferences().ReduceMotion {
		attrs = append(attrs, s.Enter(s.Opacity(0), s.Y(6)), ui.Animate(&ui.Transition{Animation: ui.Smooth}))
	}
	liveRole := ui.RoleStatus
	if tone == themes.ToneCritical || tone == themes.ToneWarning {
		liveRole = ui.RoleAlert
	}
	bannerLabel := title
	if detail != "" {
		bannerLabel = title + "：" + detail
	}
	box := ui.Box().Role(liveRole).Label(bannerLabel).Style(attrs...)
	box.Children(func() {
		textX := themes.SpaceLG60
		if iconName != "" {
			icon60(iconName, themes.SpaceMD60, (h-20)*0.5, 20, colors.Foreground)
			textX = themes.SpaceMD60 + 28
		}
		btnW := float32(0)
		if actionLabel != "" && onAction != nil {
			btnW = textWidth60(actionLabel, themes.TypeCaption60.Size) + themes.SpaceLG60*2
			if btnW < 76 {
				btnW = 76
			}
			Button60(t, actionLabel, w-btnW-themes.SpaceMD60, (h-themes.ControlHSM60)*0.5, btnW, themes.ControlHSM60, actionLabel, "", ButtonKindSecondary, true, onAction)
		}
		textMaxW := w - textX - btnW - themes.SpaceLG60
		if detail == "" {
			label60(title, textX, (h-themes.TypeBodyStrong60.LineHeight)*0.5, themes.TypeBodyStrong60.Size, colors.Foreground, themes.TypeBodyStrong60.Weight, textMaxW)
		} else {
			topPad := (h - (themes.TypeBodyStrong60.LineHeight + themes.TypeCaption60.LineHeight + 2)) * 0.5
			label60(title, textX, topPad, themes.TypeBodyStrong60.Size, colors.Foreground, themes.TypeBodyStrong60.Weight, textMaxW)
			label60(detail, textX, topPad+themes.TypeBodyStrong60.LineHeight+2, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, textMaxW)
		}
	})
	return y + h + themes.SpaceMD60
}

// EmptyState60 renders a centered empty-state placeholder inside a card60 container
// with an icon, title, explanatory copy, and optional primary action button.
func EmptyState60(t *tokens60, iconName, title, detail string, x, y, w, h float32, actionLabel string, onAction func()) {
	card := card60(t, x, y, w, h, themes.RadiusCard60)
	if !t.reducedMotion {
		card.Style(s.Enter(s.Opacity(0), s.Y(8)), ui.Animate(&ui.Transition{Animation: ui.Smooth}))
	}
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
			iconWrap := ui.Box().Style(s.Position(s.Absolute), s.Left((w-36)*0.5), s.Top(cy), s.Width(36), s.Height(36), s.Radius(themes.RadiusInset60), s.Background(Col(t.inset))).IgnoreInput(true)
			iconWrap.Children(func() {
				icon60(iconName, 8, 8, 20, t.secondary)
			})
			cy += 36 + themes.SpaceSM60
		}
		centered60(title, themes.SpaceXL60, cy, w-themes.SpaceXL60*2, themes.TypeSectionTitle60.LineHeight, themes.TypeSectionTitle60.Size, t.text, themes.TypeSectionTitle60.Weight)
		cy += themes.TypeSectionTitle60.LineHeight + themes.SpaceXS60
		if detail != "" {
			centered60(detail, themes.SpaceXL60, cy, w-themes.SpaceXL60*2, themes.TypeCaption60.LineHeight, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight)
			cy += themes.TypeCaption60.LineHeight
		}
		if actionLabel != "" && onAction != nil {
			cy += themes.SpaceLG60
			btnW := textWidth60(actionLabel, themes.TypeBodyStrong60.Size) + themes.SpaceXL60*2
			if btnW < 112 {
				btnW = 112
			}
			Button60(t, actionLabel, (w-btnW)*0.5, cy, btnW, themes.ControlHMD60, actionLabel, "", ButtonKindPrimary, true, onAction)
		}
	})
}
