// Compact page search, anchored below the header's search entry.
package ui

import (
	"dotisle/settings/i18n"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func (a *App) togglePalette() {
	a.paletteOpen = !a.paletteOpen
	a.paletteQuery = ""
	a.paletteSelected = 0
	a.Refresh()
}

func (a *App) paletteMatches() []int {
	var matches []int
	for i := range Pages {
		if !a.extensionEnabled(i) {
			continue
		}
		if containsFold(a.palettePageName(i), a.paletteQuery) || containsFold(pageDescription(i), a.paletteQuery) {
			matches = append(matches, i)
		}
	}
	return matches
}

func (a *App) palettePageName(page int) string {
	if a.Shell60 && page == PageWidgets {
		return tr(i18n.KeyUiCoui204c54093a)
	}
	return Pages[page]
}

func (a *App) paletteView(w, h float32) {
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if !a.paletteOpen {
		ui.Shortcut(ui.Ctrl, ui.KeyK, func() {
			a.togglePalette()
			a.requestRebuild()
		})
		if !a.paletteOpen {
			return
		}
	}
	ui.Overlay(func() {
		// The transparent input barrier leaves the page visually unchanged.
		back := ui.Box().Key("search-overlay").Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(w), style.Height(h)).
			Modal().Role(ui.RoleDialog).Label(tr(i18n.KeyUiPaletteEcfb14e9))
		closePalette := func() {
			a.paletteOpen = false
			a.requestRebuild()
		}
		back.OverlayShortcut(0, ui.KeyEscape, closePalette)
		back.OverlayShortcut(ui.Ctrl, ui.KeyK, closePalette)
		back.OnClick(closePalette)
		back.Children(func() {
			s := &a.Palette.Scheme
			pw := float32(320)
			px := w - pw - 32
			if a.Page == PageTodos {
				px -= 178
			}
			py := float32(TodoActionY)
			matches := a.paletteMatches()
			ph := float32(68 + max(1, min(5, len(matches)))*40)
			panel := ui.Box().Key("search-card").Style(style.Position(style.Absolute), style.Left(px), style.Top(py), style.Width(pw), style.Height(ph)).Label(tr(i18n.KeyUiPalette24491d3c))
			opticalOverlayStyle(&panel, &a.Palette, 20, false, a.opticalFlowAngle(315))
			elevationStyle(&panel, &a.Palette, elevationPopover)
			popoverMotion(&a.Palette, &panel)
			panel.OnClick(func() {})
			panel.Children(func() {
				Icon("search", 18, 17, 20, s.OnSurfaceVariant)
				querySig := ui.NewSignal(a.paletteQuery)
				ui.TextInput(querySig).
					Placeholder(tr(i18n.KeyUiPalette06d6d72b)).
					OnChange(func() {
						v := querySig.Peek()
						if v != a.paletteQuery {
							a.paletteQuery = v
							a.paletteSelected = 0
							a.requestRebuild()
						}
					}).
					OnTextKey(func(k ui.TextKey) bool {
						if k.Mods != 0 {
							return false
						}
						a.paletteQuery = k.Text()
						current := a.paletteMatches()
						if len(current) == 0 {
							return false
						}
						switch k.Key {
						case ui.KeyDown:
							a.paletteSelected = (a.paletteSelected + 1) % len(current)
							a.requestRebuild()
						case ui.KeyUp:
							a.paletteSelected = (a.paletteSelected + len(current) - 1) % len(current)
							a.requestRebuild()
						case ui.KeyEnter:
							a.paletteOpen = false
							a.navigate(current[min(a.paletteSelected, len(current)-1)])
							a.requestRebuild()
						default:
							return false
						}
						return true
					}).Style(style.Position(style.Absolute), style.Left(48), style.Top(10), style.Width(pw-64), style.Height(36), style.Font(UIFont), style.FontSize(14), style.TextColor(Col(s.OnSurface)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).FocusRing(false).AutoFocus().Label(tr(i18n.KeyUiPalette9131beb7))

				if len(matches) > 0 {
					a.paletteSelected = min(a.paletteSelected, len(matches)-1)
					back.OverlayShortcut(0, ui.KeyEnter, func() {
						a.paletteOpen = false
						a.navigate(matches[a.paletteSelected])
						a.requestRebuild()
					})
				}
				ui.Box().Style(style.Position(style.Absolute), style.Left(16), style.Top(54), style.Width(pw-32), style.Height(1), style.Background(AlphaCol(s.OnSurface, .07))).IgnoreInput(true)
				start := max(0, a.paletteSelected-4)
				end := min(len(matches), start+5)
				for index, page := range matches[start:end] {
					name := a.palettePageName(page)
					row := ui.ButtonBase().Key("search-"+name).Style(style.Position(style.Absolute), style.Left(8), style.Top(60+float32(index)*40), style.Width(pw-16), style.Height(38), style.Radius(12), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPalette2c7d5adf) + name)
					base := style.Transparent
					if index+start == a.paletteSelected {
						if a.Palette.HighContrast {
							base = Col(s.High)
						} else if a.Palette.Dark {
							base = AlphaCol(0xFFFFFF, 0.09)
						} else {
							base = AlphaCol(0x111827, 0.055)
						}
					}
					row.Style(style.Background(base))
					if index+start == a.paletteSelected && !a.Palette.HighContrast {
						if a.Palette.Dark {
							row.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, 0.12)))
						} else {
							row.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0x111827, 0.06)))
						}
					}
					hoverLayer(&row, base, s.OnSurface, true)
					row.OnClick(func() {
						a.paletteOpen = false
						a.navigate(page)
						a.requestRebuild()
					})
					row.Children(func() {
						Icon(navIcon(page), 12, 9, 20, s.OnSurfaceVariant)
						Label(name, 46, 9, 14, s.OnSurface, false, pw-80)
					})
				}
				if len(matches) == 0 {
					Label(tr(i18n.KeyUiPaletteA18e0375), 18, 70, 13, s.OnSurfaceVariant, false, pw-36)
				}
			})
		})
	})
}

// containsFold matches CJK and ASCII search terms.
func containsFold(s, sub string) bool {
	return sub == "" || containsStr(s, sub) || containsStr(lower(s), lower(sub))
}

func lower(s string) string {
	out := []byte(s)
	for i, b := range out {
		if b >= 'A' && b <= 'Z' {
			out[i] = b + 32
		}
	}
	return string(out)
}

func containsStr(s, sub string) bool {
	for i := 0; i+len(sub) <= len(s); i++ {
		if s[i:i+len(sub)] == sub {
			return true
		}
	}
	return false
}
