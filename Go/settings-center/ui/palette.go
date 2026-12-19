// Compact page and settings search, anchored below the header's search entry.
package ui

import (
	"strconv"

	"github.com/egoist/mygo/ui"
)

func (a *App) togglePalette() {
	a.paletteOpen = !a.paletteOpen
	a.paletteQuery = ""
	a.paletteSelected = 0
}

func (a *App) paletteMatches() []paletteMatch {
	if a.Shell60 {
		return a.searchPaletteMatches(a.paletteQuery)
	}
	var matches []paletteMatch
	for i := range Pages {
		if !a.extensionEnabled(i) {
			continue
		}
		name := a.palettePageName(i)
		if containsFold(name, a.paletteQuery) || containsFold(pageDescription(i), a.paletteQuery) {
			matches = append(matches, paletteMatch{
				kind:  paletteMatchPage,
				page:  i,
				title: name,
				icon:  navIcon(i),
			})
		}
	}
	return matches
}

func (a *App) activatePaletteMatch(m paletteMatch) {
	a.paletteOpen = false
	switch m.kind {
	case paletteMatchPage:
		a.navigate(m.page)
	case paletteMatchSection:
		a.openSettings(m.tab)
	case paletteMatchControl:
		a.openSettingsTarget(m.tab, m.targetID)
	}
}

func (a *App) palettePageName(page int) string {
	if a.Shell60 && page == PageWidgets {
		return "桌面组件"
	}
	return Pages[page]
}

func (a *App) paletteView(c *ui.Context, w, h float32) {
	openedThisFrame := false
	if !a.paletteOpen {
		if c.Shortcut(ui.Ctrl, ui.KeyK) {
			a.togglePalette()
			openedThisFrame = a.paletteOpen
		}
		if !a.paletteOpen {
			return
		}
	}
	ui.Overlay(c, func() {
		// The transparent input barrier leaves the page visually unchanged.
		back := ui.Box(c).Key("search-overlay").Absolute().Left(0).Top(0).Width(w).Height(h).
			Modal().Role(ui.RoleDialog).Label("搜索与跳转")
		if back.OverlayShortcut(0, ui.KeyEscape) || (!openedThisFrame && back.OverlayShortcut(ui.Ctrl, ui.KeyK)) || back.Clicked() {
			a.paletteOpen = false
			return
		}
		back.Children(func() {
			s := &a.Palette.Scheme
			pw := float32(320)
			px := w - pw - 32
			py := float32(TodoActionY)
			rowPitch := float32(40)
			rowH := float32(38)
			maxVisible := 5
			if a.Shell60 {
				pw = 380
				px = min(w-pw-24, max(sidebarW60+16, w-108-pw))
				py = 56
				rowPitch = 44
				rowH = 42
				maxVisible = 6
			} else if a.Page == PageTodos {
				px -= 178
			}
			matches := a.paletteMatches()
			ph := float32(68) + float32(max(1, min(maxVisible, len(matches))))*rowPitch
			panel := ui.Box(c).Key("search-card").Absolute().Left(px).Top(py).Width(pw).Height(ph).Label("搜索卡片")
			opticalOverlayStyle(c, &panel, &a.Palette, 20, false, a.opticalFlowAngle(315))
			elevationStyle(&panel, &a.Palette, elevationPopover)
			popoverMotion(c, &a.Palette, &panel)
			_ = panel.Clicked()
			panel.Children(func() {
				searchShell := ui.Box(c).Key("search-input-shell").Absolute().Left(10).Top(8).
					Width(pw - 20).Height(40).Radius(12).IgnoreInput(true)
				Icon(c, "search", 18, 17, 20, s.OnSurfaceVariant)
				previous := a.paletteQuery
				searchInput := ui.TextInput(c, &a.paletteQuery).Absolute().Left(48).Top(10).
					Width(pw-64).Height(36).Font(UIFont).FontSize(14).TextColor(Col(s.OnSurface)).
					Placeholder("搜索页面、分组或具体设置").Background(ui.Transparent).Border(0, ui.Transparent).AutoFocus().Label("搜索内容").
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
						case ui.KeyUp:
							a.paletteSelected = (a.paletteSelected + len(current) - 1) % len(current)
						case ui.KeyEnter:
							a.activatePaletteMatch(current[min(a.paletteSelected, len(current)-1)])
						default:
							return false
						}
						return true
					})
				applyRecessedInputFocusRing(&searchShell, &searchInput, paletteFocusRingColor(&a.Palette), false)
				if previous != a.paletteQuery {
					a.paletteSelected = 0
					matches = a.paletteMatches()
					panel.Height(float32(68) + float32(max(1, min(maxVisible, len(matches))))*rowPitch)
				}
				if len(matches) > 0 {
					a.paletteSelected = min(a.paletteSelected, len(matches)-1)
					if back.OverlayShortcut(0, ui.KeyEnter) {
						a.activatePaletteMatch(matches[a.paletteSelected])
						return
					}
				}
				ui.Box(c).Absolute().Left(16).Top(54).Width(pw - 32).Height(1).
					Background(AlphaCol(s.OnSurface, .07)).IgnoreInput(true)
				start := max(0, a.paletteSelected-(maxVisible-1))
				end := min(len(matches), start+maxVisible)
				for index, match := range matches[start:end] {
					match := match
					rowKey := "search-" + strconv.Itoa(int(match.kind)) + "-" + match.title + "-" + match.targetID
					row := ui.ButtonBase(c).Key(rowKey).Absolute().Left(8).Top(60 + float32(index)*rowPitch).
						Width(pw - 16).Height(rowH).Radius(12).Label("搜索结果 " + match.title).Cursor(ui.CursorPointer)
					base := ui.Transparent
					if index+start == a.paletteSelected {
						if a.Palette.HighContrast {
							base = Col(s.High)
						} else if a.Palette.Dark {
							base = AlphaCol(0xFFFFFF, 0.09)
						} else {
							base = AlphaCol(0x111827, 0.055)
						}
					}
					row.Background(base)
					if index+start == a.paletteSelected && !a.Palette.HighContrast {
						if a.Palette.Dark {
							row.Border(1, AlphaCol(0xFFFFFF, 0.12))
						} else {
							row.Border(1, AlphaCol(0x111827, 0.06))
						}
					}
					hoverLayer(&row, base, s.OnSurface, true)
					if row.Clicked() {
						a.activatePaletteMatch(match)
					}
					row.Children(func() {
						iconY := (rowH - 20) / 2
						if a.Shell60 {
							icon60(c, match.icon, 12, iconY+2, 16, s.OnSurfaceVariant)
						} else {
							Icon(c, match.icon, 12, iconY, 20, s.OnSurfaceVariant)
						}
						if a.Shell60 && match.subtitle != "" {
							Label(c, match.title, 42, 4, 13, s.OnSurface, false, pw-72)
							Label(c, match.subtitle, 42, 22, 11, s.OnSurfaceVariant, false, pw-72)
						} else {
							Label(c, match.title, 46, 9, 14, s.OnSurface, false, pw-80)
						}
					})
				}
				if len(matches) == 0 {
					Label(c, "未找到相关页面或设置", 18, 70, 13, s.OnSurfaceVariant, false, pw-36)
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
