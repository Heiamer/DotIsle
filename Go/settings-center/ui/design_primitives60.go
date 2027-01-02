// Standard 6.0 / v3.0 Control Center component primitives.
// Every new page, extension detail view, and dialog should compose these
// primitives and themes.Tokens60 rather than hardcoding colors or magic layout numbers.
// See Go/settings-center/ui/DESIGN_SYSTEM.md for the full contract.
package ui

import (
	"dotisle/settings/themes"

	crychicfb "github.com/ELY-Open-Source/CrychicUI/feedback"
	crychicicon "github.com/ELY-Open-Source/CrychicUI/icon"
	crychicket "github.com/ELY-Open-Source/CrychicUI/kit"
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
	heading60(title, x, y, themes.TypeSectionTitle60.Size, t.text, w)
	nextY := y + themes.TypeSectionTitle60.LineHeight + themes.SpaceXS60
	if subtitle != "" {
		label60(subtitle, x, nextY, themes.TypeCaption60.Size, t.secondary, themes.TypeCaption60.Weight, w)
		nextY += themes.TypeCaption60.LineHeight + themes.SpaceSM60
	} else {
		nextY += themes.SpaceXS60
	}
	return nextY
}

// tabItem60 渲染现代悬浮胶囊分段标签，替代陈旧底划线风格，让全站页签呈现统一原生质感。
func tabItem60(t *tokens60, key, label, text string, x, y, w, h float32, selected bool, click func()) {
	item := ui.ButtonBase().Key(key).Label(label).AccessSelected(selected).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Cursor(s.CursorPointer),
		s.Pressed(s.Scale(0.97)), poseOnlySnappy,
	)
	hovered := ui.NewSignal(false)
	item.OnHover(func(in bool) { hovered.Set(in) })
	item.OnClick(wrapClick(click))
	item.Children(func() {
		pill := ui.Box().Style(
			s.Position(s.Absolute), s.Left(0), s.Top(3), s.Width(w), s.Height(h-6), s.Radius(themes.RadiusControl60),
			s.Background(func() s.Color {
				if selected {
					return activeFill60(t)
				}
				if hovered.Get() {
					return hoverFill60(t)
				}
				return s.Transparent
			}),
		).IgnoreInput(true)
		if selected && t.highContrast {
			pill.Style(s.BorderWidth(1), s.BorderColor(Col(t.blue)))
		}
		weight, ink := 400, t.secondary
		if selected {
			weight, ink = 600, t.blue
		}
		centered60(text, 0, 0, w, h, 13, ink, weight).IgnoreInput(true)
	})
}

// Badge60 使用 CrychicUI kit.Card 原语渲染语义胶囊徽章（零重建淡入闪屏），返回徽章宽度便于水平排布。
func Badge60(t *tokens60, tone themes.StatusTone60, text string, x, y float32) float32 {
	if text == "" {
		return 0
	}
	colors := t.spec.StatusTone(tone)
	const h float32 = 21
	w := badgeWidth60(text)
	pill := crychicket.Card().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Padding(0, 6), s.Justify(s.Center), s.Align(s.Center),
		s.Radius(h/2), s.Background(Col(colors.Background)), s.BorderWidth(0), s.BorderColor(s.Transparent),
		s.Shadow(s.BoxShadow{}),
	).IgnoreInput(true)
	if t.highContrast {
		pill.Style(s.BorderWidth(1), s.BorderColor(Col(colors.Border)))
	}
	pill.Children(func() {
		ui.Text(text).Style(
			s.Font(textFamily60(text)), s.FontSize(themes.TypeBadge60.Size),
			s.FontWeight(s.Weight(themes.TypeBadge60.Weight)), s.TextColor(Col(colors.Foreground)), s.SingleLine(true),
		)
	})
	return w
}

func badgeWidth60(text string) float32 {
	return max(42, textWidth60(text, themes.TypeBadge60.Size)+20)
}

// ProgressBar60 使用 CrychicUI feedback.ProgressBar 渲染平滑进度条。
func ProgressBar60(t *tokens60, x, y, w, h, ratio float32, fillRGB uint32) {
	if ratio < 0 {
		ratio = 0
	}
	if ratio > 1 {
		ratio = 1
	}
	rad := h * 0.5
	crychicfb.ProgressBar("进度", float64(ratio)).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(rad), s.Background(Col(t.inset)),
	).IgnoreInput(true)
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

// StatusBanner60 使用 CrychicUI kit.Card + icon 渲染语义提示横幅（零重建滑入闪屏），并支持右侧快捷按钮。
func StatusBanner60(t *tokens60, tone themes.StatusTone60, iconName, title, detail string, x, y, w float32, actionLabel string, onAction func()) float32 {
	colors := t.spec.StatusTone(tone)
	h := float32(52)
	if detail != "" {
		h = 64
	}
	alertTitle, alertDetail := title, detail
	if alertTitle == "" && alertDetail == "" {
		alertTitle = "提示"
	}
	btnW := float32(0)
	if actionLabel != "" && onAction != nil {
		btnW = textWidth60(actionLabel, themes.TypeCaption60.Size) + themes.SpaceLG60*2
		if btnW < 76 {
			btnW = 76
		}
	}
	lucideName := mapIconToCrychicLucide(iconName)
	if iconName == "" {
		switch tone {
		case themes.ToneSuccess:
			lucideName = "circle-check"
		case themes.ToneWarning:
			lucideName = "triangle-alert"
		case themes.ToneCritical:
			lucideName = "circle-x"
		default:
			lucideName = "info"
		}
	}
	textMaxW := max(120, w-56-btnW)
	crychicket.Card().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Direction(s.Horizontal), s.Align(s.Center), s.Gap(10),
		s.Padding(10, 14), s.Radius(themes.RadiusInset60),
		s.Background(Col(colors.Background)), s.BorderWidth(1), s.BorderColor(Col(colors.Border)),
		s.Shadow(s.BoxShadow{}),
	).IgnoreInput(true).Children(func() {
		ui.Icon(crychicicon.Must(lucideName)).Style(s.Size(18, 18), s.NoShrink(true), s.TextColor(Col(colors.Foreground)))
		ui.Column().Style(s.Gap(2), s.Width(textMaxW)).Children(func() {
			ui.Text(alertTitle).Style(
				s.Font(textFamily60(alertTitle)), s.FontSize(themes.TypeBodyStrong60.Size),
				s.FontWeight(600), s.TextColor(Col(t.text)), s.SingleLine(true),
			)
			if alertDetail != "" {
				ui.Text(alertDetail).Style(
					s.Font(textFamily60(alertDetail)), s.FontSize(themes.TypeCaption60.Size),
					s.FontWeight(400), s.TextColor(Col(t.secondary)), s.SingleLine(true),
				)
			}
		})
	})
	if btnW > 0 {
		Button60(t, actionLabel, x+w-btnW-themes.SpaceMD60, y+(h-themes.ControlHSM60)*0.5, btnW, themes.ControlHSM60, actionLabel, "", ButtonKindSecondary, true, onAction)
	}
	return y + h + themes.SpaceMD60
}

// EmptyState60 使用 CrychicUI fx.MagicCard + icon + Button60 渲染居中空态卡片（零重建上滑闪屏）。
func EmptyState60(t *tokens60, iconName, title, detail string, x, y, w, h float32, actionLabel string, onAction func()) {
	card := card60(t, x, y, w, h, themes.RadiusCard60)
	card.Style(s.Justify(s.Center), s.Align(s.Center))
	card.Children(func() {
		safeTitle := title
		if safeTitle == "" {
			safeTitle = "暂无内容"
		}
		ui.Column().Style(s.Align(s.Center), s.Justify(s.Center), s.Gap(8), s.Padding(16)).Children(func() {
			ui.Box().Style(
				s.Size(44, 44), s.Radius(14), s.Justify(s.Center), s.Align(s.Center),
				s.Background(Col(t.inset)),
			).IgnoreInput(true).Children(func() {
				ui.Icon(crychicicon.Must(mapIconToCrychicLucide(iconName))).Style(s.Size(22, 22), s.TextColor(Col(t.muted)))
			})
			ui.Text(safeTitle).Style(
				s.Font(textFamily60(safeTitle)), s.FontSize(14), s.FontWeight(600), s.TextColor(Col(t.text)), s.SingleLine(true),
			)
			if detail != "" {
				ui.Text(detail).Style(
					s.Font(textFamily60(detail)), s.FontSize(12), s.FontWeight(400), s.TextColor(Col(t.secondary)), s.SingleLine(true),
				)
			}
		})
	})
	if actionLabel != "" && onAction != nil {
		bw := max(96, textWidth60(actionLabel, 13)+28)
		Button60(t, actionLabel, x+(w-bw)/2, y+h-48, bw, 32, actionLabel, "", ButtonKindPrimary, true, onAction)
	}
}
