package ui

import (
	"strconv"
	"strings"
	"time"

	"dotisle/settings/couimotion"
	"dotisle/settings/i18n"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

// islandSectionForTab maps legacy IPC island settings tabs to their new
// top-level PageIsland60 section index.
func islandSectionForTab(tab uint8) (int, bool) {
	switch tab {
	case 240, tabIslandOverview:
		return islandSectionOverview, true
	case 128, 129, TabLayoutEditor:
		return islandSectionAppearance, true
	case 130:
		return islandSectionInteraction, true
	case 131:
		return islandSectionMotion, true
	}
	return 0, false
}

// Legacy IPC destinations map to a real leaf on entry.
func settingLeaf(tab uint8) uint8 {
	switch tab {
	case TabRoot, 244:
		return 4
	case 240:
		return 128
	case 241:
		return 132
	case 242:
		return 2
	case 243:
		return 8
	case 245:
		return 3
	case 246:
		return 9
	}
	return tab
}

func (a *App) resolveSettingTab(tab uint8) uint8 {
	leaf := settingLeaf(tab)
	if leaf == 9 && !a.moduleManagementEnabled() {
		return 3
	}
	return leaf
}

const settingHighlightDuration = 2200 * time.Millisecond

type settingsPanelState struct {
	returnPage        int
	query             string
	navScroll, scroll ui.ScrollState
	bodyHeight        float32
	pendingTarget     string
	highlightTarget   string
	highlightUntil    time.Time
	targetY           map[string]float32
	targetH           map[string]float32
}

func (a *App) centerPage() int {
	return a.Page
}

func (a *App) settingsPalette60() Palette {
	p := a.Palette
	t := theme60(&p)
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	return p
}

func (a *App) closeSettings() {
	if a.Page == PageSettings {
		a.navigate(a.settingsPanel.returnPage)
	}
}

func (a *App) markSettingControl(c *ui.Context, p *Palette, targetID string, x, y, w, h float32) {
	if targetID == "" {
		return
	}
	state := &a.settingsPanel
	if state.targetY == nil {
		state.targetY = make(map[string]float32)
		state.targetH = make(map[string]float32)
	}
	state.targetY[targetID] = y
	state.targetH[targetID] = h
	if state.highlightTarget != targetID || state.highlightUntil.IsZero() {
		return
	}
	now := c.Now()
	remaining := state.highlightUntil.Sub(now)
	if remaining <= 0 {
		state.highlightTarget = ""
		state.highlightUntil = time.Time{}
		return
	}
	alpha := 1.0
	if !p.ReducedMotion && !c.Preferences().ReduceMotion && remaining < 500*time.Millisecond {
		alpha = float64(remaining) / float64(500*time.Millisecond)
		c.AnimationFrame()
	} else {
		c.After(remaining)
	}
	t := theme60(p)
	ui.Box(c.Key("setting-highlight-"+targetID)).Absolute().Left(x-2).Top(y-2).Width(w+4).Height(h+4).
		Radius(14).Background(AlphaCol(t.blue, 0.10*alpha)).Border(2, AlphaCol(t.blue, 0.85*alpha)).
		IgnoreInput(true).Label("高亮设置 " + targetID)
}

func (a *App) applyPendingSettingScroll(c *ui.Context, viewportH float32) {
	state := &a.settingsPanel
	if state.pendingTarget == "" {
		return
	}
	targetY, ok := state.targetY[state.pendingTarget]
	if !ok {
		return
	}
	desired := max(float32(0), targetY-24)
	maxScroll := max(float32(0), state.bodyHeight-viewportH)
	if state.scroll.MaxY > 0 && state.scroll.MaxY < maxScroll {
		maxScroll = state.scroll.MaxY
	}
	if desired > maxScroll {
		desired = maxScroll
	}
	state.scroll.Y = desired
	state.pendingTarget = ""
	c.AnimationFrame()
}

// settingsInShellView renders System Settings integrated inside the main
// Shell60 content region as a flattened ColorOS 17 (suqi8/coui) single-column
// workspace: 40dp full-pill search capsule + flat category/subcategory pills
// + single-column grouped cards (no nested dual-sidebar).
func (a *App) settingsInShellView(c *ui.Context, t *tokens60, w, h float32) {
	p := a.Palette
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	state := &a.settingsPanel
	category, group, section := settingGroupForTab(a.resolveSettingTab(a.SettingsTab))
	ts := textScale(c)

	panel := ui.Box(c.Key("settings-in-shell")).Absolute().Left(0).Top(0).Width(w).Height(h).Label("点屿设置视图")
	panel.Children(func() {
		top := float32(0)

		// 1. 40dp full-pill COUI 17 search capsule (zero shadow, instant cross-category search).
		searchH := max(themes.SearchCapsuleH60, LineHeight(themes.FontBodyM*ts)+14)
		searchBox := ui.Box(c).Absolute().Left(0).Top(top).Width(w).Height(searchH).Radius(searchH / 2).
			Background(Col(t.surface)).NoShadow().IgnoreInput(true)
		if a.Palette.HighContrast {
			searchBox.Border(1, Col(t.border))
		} else if t.dark {
			searchBox.Background(Col(t.inset)).Border(1, AlphaCol(0xFFFFFF, 0.12))
		} else {
			searchBox.Border(1, AlphaCol(0x000000, 0.05))
		}
		icon60(c, "search", 16, top+(searchH-16)/2, 16, t.secondary).IgnoreInput(true)
		old := state.query
		inputH := max(float32(20), LineHeight(themes.FontBodyM*ts))
		searchPh := i18n.Tr("搜索设置")
		MinHitTarget(ui.TextInputBase(c, &state.query).Absolute().Left(40).Top(top).Width(max(float32(80), w-56)).Height(searchH).FixedLineHeight(inputH).
			Placeholder(searchPh).Font(textFamily60(searchPh)).FontSize(themes.FontBodyM*ts).TextColor(Col(t.text)).Background(ui.Transparent).
			Border(0, ui.Transparent).Label(searchPh).OnTextKey(func(k ui.TextKey) bool {
			if k.Mods != 0 || k.Key != ui.KeyEnter {
				return false
			}
			query := strings.TrimSpace(k.Text())
			if items := a.searchSettingsItems(query); query != "" && len(items) != 0 {
				state.query = ""
				if items[0].targetID != "" {
					a.openSettingsTarget(items[0].tab, items[0].targetID)
				} else {
					a.openSettings(items[0].tab)
				}
				return true
			}
			return false
		}))
		if old != state.query {
			state.navScroll = ui.ScrollState{}
		}
		top += searchH + 12

		query := strings.TrimSpace(state.query)
		if query != "" {
			items := a.searchSettingsItems(query)
			resultsH := max(float32(60), h-top)
			ui.Scroll(c.Key("settings-search-results")).Absolute().Left(0).Top(top).Width(w).Height(resultsH).
				Scrollbars(true).TrackScroll(&state.navScroll).Label("设置搜索结果").Children(func() {
				if len(items) == 0 {
					card60(c, t, 0, 0, w, 64, themes.RadiusCard60)
					label60(c, "没有匹配的设置", 20, 22, themes.FontBodyM, t.secondary, 400, max(float32(80), w-40))
					return
				}
				rowH := max(float32(52), LineHeight(themes.FontBodyM*ts)+26)
				cardH := float32(len(items))*rowH + 12
				ui.Box(c).Width(w).Height(cardH + 16).Role(ui.RoleNavigation).Label("设置搜索结果").Children(func() {
					card60(c, t, 0, 0, w, cardH, themes.RadiusCard60)
					for i, item := range items {
						item := item
						ry := float32(6) + float32(i)*rowH
						if i > 0 {
							rule60(c, t, 16, ry, w-32)
						}
						key := "settings-search-sec-" + strconv.Itoa(int(item.tab))
						if item.targetID != "" {
							key = "settings-search-ctrl-" + item.targetID
						}
						btn := ui.ButtonBase(c.Key(key)).Absolute().Left(6).Top(ry).Width(w - 12).Height(rowH).Radius(14).
							Label("设置搜索结果 " + item.title).Cursor(ui.CursorPointer)
						if btn.Hovered() {
							btn.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
						}
						couiPressMotion(c, t.reducedMotion, &btn, true, false, (w-12)*rowH)
						if btn.Clicked() {
							state.query = ""
							if item.targetID != "" {
								a.openSettingsTarget(item.tab, item.targetID)
							} else {
								a.openSettings(item.tab)
							}
						}
						btn.Children(func() {
							icon60(c, item.icon, 14, (rowH-16)/2, 16, t.blue).IgnoreInput(true)
							subW := min((w-12)*0.40, textWidth60(item.subtitle, themes.FontBodyS*ts)+12)
							rightLabel60(c, item.subtitle, (w-12)-34-subW, (rowH-LineHeight(themes.FontBodyS*ts))/2, subW, themes.FontBodyS, t.secondary, false).IgnoreInput(true)
							ui.Box(c).Absolute().Left((w - 12) - 26).Top(0).Width(16).Height(rowH).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
								ui.Text(c, "›").FontSize(16 * ts).FontWeight(500).TextColor(Col(t.muted)).IgnoreInput(true)
							})
							titleW := max(float32(80), (w-12)-42-34-subW-8)
							label60(c, item.title, 40, (rowH-LineHeight(themes.FontBodyM*ts))/2, themes.FontBodyM, t.text, 500, titleW).IgnoreInput(true)
						})
					}
				})
			})
			return
		}

		// 2. Flat COUI 17 category pill bar (eliminates nested dual-sidebar).
		top = a.settingsCategoryBar(c, t, category, 0, top, w) + 10

		// 3. Flat subcategory pill bar when category has multiple visible sections.
		visible := a.visibleSections(group.sections)
		if len(visible) > 1 {
			top = a.settingsSubcategories(c, t, visible, section.tab, 0, top, w) + 10
		}

		// 4. COUI 17 PreferenceCategory header + subtitle.
		subY := top + max(float32(24), LineHeight(themes.FontHeadlineXS*ts)+4)
		nextTop := subY + max(float32(22), LineHeight(themes.FontBodyXS*ts)+10)
		heading60(c, group.name+" · "+section.name, 4, top, themes.FontHeadlineXS, t.text, max(float32(120), w-8))
		label60(c, section.detail, 4, subY, themes.FontBodyXS, t.secondary, 400, max(float32(120), w-8))
		top = nextTop

		bodyBottom := h
		if section.tab == tabExtensions {
			bodyBottom = h - extensionFooterHeight + 20
		}
		viewportH := max(0, bodyBottom-top)
		clipH = float64(viewportH)
		ui.Scroll(c.Key("settings-body-" + strconv.Itoa(int(section.tab)))).Absolute().Left(-3).Top(top).
			Width(w + 6).Height(viewportH).Scrollbars(true).TrackScroll(&state.scroll).
			Label("设置选项").Children(func() {
			ui.Box(c).Width(w + 3).Height(state.bodyHeight).Children(func() {
				clear(state.targetY)
				clear(state.targetH)
				height := a.settingsBody(c, &p, section.tab, 3, 5, w-6) + 16
				if state.bodyHeight != height {
					state.bodyHeight = height
					c.AnimationFrame()
				}
				a.applyPendingSettingScroll(c, viewportH)
			})
		})
		if section.tab == tabExtensions {
			a.extensionFooter(c, t, 0, bodyBottom, w)
		}
	})
}

func (a *App) settingsCategoryBar(c *ui.Context, t *tokens60, active int, x, y, w float32) float32 {
	ts := textScale(c)
	pillH := max(float32(34), LineHeight(themes.FontBodyS*ts)+12)
	left := x
	hc := c.Preferences().HighContrast || a.Palette.HighContrast || t.spec.BorderSurface.Alpha >= 0.99
	for i, cat := range settingsCategories {
		tab := cat.sections[0].tab
		selected := i == active
		labelText := cat.name
		bw := min(w, textWidth60(labelText, themes.FontBodyS*ts)+46)
		if left > x && left+bw > x+w {
			left, y = x, y+pillH+6
		}
		e := ui.ButtonBase(c.Key("settings-cat-" + strconv.Itoa(i))).Absolute().Left(left).Top(y).
			Width(bw).Height(pillH).Radius(pillH / 2).Role(ui.RoleTab).
			Label("设置分类 " + cat.name).AccessSelected(selected).Cursor(ui.CursorPointer)
		if selected {
			e.Current(ui.CurrentPage)
			if hc {
				e.Background(Col(t.controlSelected)).Border(1, Col(t.border))
			} else {
				e.Background(Col(t.surface)).Border(1, AlphaCol(t.blue, 0.35))
			}
		} else if e.Hovered() {
			e.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
		} else {
			e.Background(Col(t.surface))
			if hc {
				e.Border(1, Col(t.border))
			} else if t.dark {
				e.Border(1, AlphaCol(0xFFFFFF, 0.10))
			} else {
				e.Border(1, AlphaCol(0x000000, 0.04))
			}
		}
		couiPressMotion(c, t.reducedMotion, &e, true, true, bw*pillH)
		if e.Clicked() && !selected {
			a.openSettings(tab)
		}
		ink, weight := t.secondary, 500
		if selected {
			ink, weight = t.blue, 600
		} else if e.Hovered() {
			ink = t.text
		}
		e.Children(func() {
			icon60(c, cat.icon, 12, (pillH-15)/2, 15, ink).IgnoreInput(true)
			labelY := max(float32(3), (pillH-LineHeight(themes.FontBodyS*ts))/2)
			label60(c, labelText, 32, labelY, themes.FontBodyS, ink, weight, max(float32(40), bw-40)).IgnoreInput(true)
		})
		left += bw + 6
	}
	return y + pillH
}

func (a *App) settingsSidebar(c *ui.Context, t *tokens60, w, h float32, active int, compact bool) {
	ts := textScale(c)
	pitch := sidebarPitch60Scaled(c)
	state := &a.settingsPanel
	searchH := max(float32(32), LineHeight(13*ts)+12)
	searchY := float32(54)
	if compact {
		searchY = 12
	} else {
		icon60(c, "settings", 21, 22, 17, t.blue).IgnoreInput(true)
		heading60(c, "系统设置", 48, 23, 13, t.text, max(float32(60), w-62))
		if ts > 1.01 {
			searchY = max(searchY, 23+LineHeight(13*ts)+10)
		}
	}
	navTop := searchY + searchH + 16
	if compact {
		navTop = searchY + searchH + 12
	}
	searchBox := ui.Box(c).Absolute().Left(10).Top(searchY).Width(w - 20).Height(searchH).Radius(searchH / 2).
		Background(Col(t.surface)).IgnoreInput(true)
	if a.Palette.HighContrast {
		searchBox.Border(1, Col(t.border))
	} else if t.dark {
		searchBox.Background(Col(t.inset)).Border(1, AlphaCol(0xFFFFFF, 0.10))
	} else {
		searchBox.Border(1, AlphaCol(0x000000, 0.05))
	}
	icon60(c, "search", 20, searchY+(searchH-16)/2, 16, t.secondary).IgnoreInput(true)
	old := state.query
	inputH := max(float32(19), LineHeight(13*ts))
	searchPh := i18n.Tr("搜索设置")
	MinHitTarget(ui.TextInputBase(c, &state.query).Absolute().Left(42).Top(searchY).Width(max(float32(56), w-56)).Height(searchH).FixedLineHeight(inputH).
		Placeholder(searchPh).Font(textFamily60(searchPh)).FontSize(13*ts).TextColor(Col(t.text)).Background(ui.Transparent).
		Border(0, ui.Transparent).Label(searchPh).OnTextKey(func(k ui.TextKey) bool {
		if k.Mods != 0 || k.Key != ui.KeyEnter {
			return false
		}
		query := strings.TrimSpace(k.Text())
		if items := a.searchSettingsItems(query); query != "" && len(items) != 0 {
			if items[0].targetID != "" {
				a.openSettingsTarget(items[0].tab, items[0].targetID)
			} else {
				a.openSettings(items[0].tab)
			}
			return true
		}
		return false
	}))
	if old != state.query {
		state.navScroll = ui.ScrollState{}
	}
	query := strings.TrimSpace(state.query)
	ui.Scroll(c.Key("settings-navigation")).Absolute().Left(10).Top(navTop).Width(w - 20).Height(max(float32(40), h-navTop-12)).
		Scrollbars(true).TrackScroll(&state.navScroll).Label("设置分类").Children(func() {
		if query == "" {
			catNav := ui.Box(c.Key("settings-cat-nav")).Width(w - 20).Height(float32(len(settingsCategories)) * pitch).
				Role(ui.RoleNavigation).Label("设置分类")
			catNav.Children(func() {
				if active >= 0 && active < len(settingsCategories) {
					itemH := sidebarItemHeight60(c)
					rect := couiNavPillSample(c, catNav, "coui-settings-nav-pill", couimotion.Rect{
						X: 0, Y: float64(float32(active) * pitch), W: float64(w - 20), H: float64(itemH),
					}, t.reducedMotion)
					pill := ui.Box(c).Absolute().Left(float32(rect.X)).Top(float32(rect.Y)).
						Width(float32(rect.W)).Height(float32(rect.H)).Radius(14).IgnoreInput(true)
					if a.Palette.HighContrast {
						pill.Background(Col(t.controlSelected)).Border(1, Col(t.border))
					} else if t.dark {
						pill.Background(Col(t.surface)).Border(1, AlphaCol(0xFFFFFF, 0.12))
					} else {
						pill.Background(Col(t.surface)).Border(1, AlphaCol(0x000000, 0.04))
					}
					barH := min(float32(16), float32(rect.H)*0.48)
					ui.Box(c).Absolute().Left(float32(rect.X) + 3).Top(float32(rect.Y) + (float32(rect.H)-barH)/2).
						Width(3).Height(barH).Radius(1.5).Background(Col(t.blue)).IgnoreInput(true)
				}
				for i, category := range settingsCategories {
					tab := category.sections[0].tab
					a.settingsNavItemKeyed(c, t, "settings-cat-"+strconv.Itoa(i), "设置分类 "+category.name, category.name, category.icon, w-20, float32(i)*pitch, i == active, true, func() {
						if i != active {
							a.openSettings(tab)
						}
					})
				}
			})
			return
		}
		items := a.searchSettingsItems(query)
		if len(items) == 0 {
			label60(c, "没有匹配的设置", 6, 6, 13, t.secondary, 400, max(float32(60), w-32))
			return
		}
		ui.Box(c).Width(w - 20).Height(float32(len(items)) * pitch).
			Role(ui.RoleNavigation).Label("设置搜索结果").Children(func() {
			for i, item := range items {
				item := item
				key := "settings-search-sec-" + strconv.Itoa(int(item.tab))
				if item.targetID != "" {
					key = "settings-search-ctrl-" + item.targetID
				}
				a.settingsNavItemKeyed(c, t, key, "设置搜索结果 "+item.title, item.title, item.icon,
					w-20, float32(i)*pitch, false, false, func() {
						if item.targetID != "" {
							a.openSettingsTarget(item.tab, item.targetID)
						} else {
							a.openSettings(item.tab)
						}
					})
			}
		})
	})
}

func (a *App) settingsNavItem(c *ui.Context, t *tokens60, label, name, icon string, w, y float32, selected bool, action func()) {
	a.settingsNavItemKeyed(c, t, label, label, name, icon, w, y, selected, false, action)
}

func (a *App) settingsNavItemKeyed(c *ui.Context, t *tokens60, key, label, name, icon string, w, y float32, selected, useFloatingPill bool, action func()) {
	ts := textScale(c)
	itemH := sidebarItemHeight60(c)
	ink, weight := t.text, 500
	e := ui.ButtonBase(c.Key(key)).Absolute().Left(0).Top(y).Width(w).Height(itemH).Radius(14).
		Role(ui.RoleTab).Label(label).AccessSelected(selected).Cursor(ui.CursorPointer)
	if selected {
		e.Current(ui.CurrentPage)
		ink, weight = t.blue, 600
		if !useFloatingPill {
			if c.Preferences().HighContrast || a.Palette.HighContrast || t.spec.BorderSurface.Alpha >= 0.99 {
				e.Background(Col(t.controlSelected)).Border(1, Col(t.border))
			} else if t.dark {
				e.Background(Col(t.control))
			} else {
				e.Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
			}
		}
	} else if e.Hovered() {
		e.Background(Col(t.hover))
	}
	couiPressMotion(c, t.reducedMotion, &e, true, true, w*itemH)
	if e.Clicked() {
		action()
	}
	e.Children(func() {
		icon60(c, icon, 12, (itemH-15)/2, 15, ink).IgnoreInput(true)
		labelY := max(float32(4), (itemH-LineHeight(14*ts))/2)
		label60(c, name, 34, labelY, 14, ink, weight, max(float32(60), w-42)).IgnoreInput(true)
	})
}

func (a *App) settingsSubcategories(c *ui.Context, t *tokens60, sections []settingSection, active uint8, x, y, w float32) float32 {
	ts := textScale(c)
	pillH := max(float32(30), LineHeight(13*ts)+10)
	left := x
	for _, section := range sections {
		bw := min(w, textWidth60(section.name, 13*ts)+22)
		if left > x && left+bw > x+w {
			left, y = x, y+pillH+6
		}
		selected := section.tab == active
		e := ui.ButtonBase(c.Key("settings-section-" + strconv.Itoa(int(section.tab)))).Absolute().Left(left).Top(y).
			Width(bw).Height(pillH).Radius(pillH / 2).Label("设置分组 " + section.name).AccessSelected(selected).
			Cursor(ui.CursorPointer)
		couiPressMotion(c, t.reducedMotion, &e, true, true, bw*pillH)
		base, ink, weight := t.inset, t.secondary, 500
		if selected {
			base, ink, weight = t.rowActive, t.blue, 600
		} else if e.Hovered() {
			base = t.hover
		}
		e.Background(Col(base))
		if e.Clicked() {
			a.openSettings(section.tab)
		}
		e.Children(func() { centered60(c, section.name, 0, 0, bw, pillH, 13, ink, weight).IgnoreInput(true) })
		left += bw + 6
	}
	return y + pillH
}

func (a *App) settingsBody(c *ui.Context, p *Palette, tab uint8, x, y, w float32) float32 {
	switch {
	case tab == tabIslandOverview:
		return a.island60Page(c, x, y, w)
	case tab == tabExtensions:
		return a.extensionSettings(c, p, x, y, w)
	case tab == TabLayoutEditor:
		a.markSettingControl(c, p, "MusicLayoutEditor", x, y, w, 64)
		return a.musicLayoutEditor(c, p, x, y, w)
	case tab >= TabIslandFirst && tab <= TabIslandLast:
		return a.islandSettingsBody(c, p, x, y, w, tab-TabIslandFirst)
	default:
		return a.leafSettingsBody(c, p, x, y, w, tab)
	}
}

func settingCard(c *ui.Context, x, y, w, h float32, ink uint32) ui.Element {
	spec := themes.Tokens60(c.Theme().Dark)
	card := ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(themes.RadiusCard60).
		Background(Col(ink)).NoShadow()
	if c.Preferences().HighContrast {
		card.Border(1, c.Theme().Border)
	} else if spec.Dark {
		card.Border(1, AlphaCol(0xFFFFFF, 0.13))
	} else {
		card.Border(1, AlphaCol(0x000000, 0.04))
	}
	return card
}

func settingSeparator(c *ui.Context, p *Palette, x, y, w float32) {
	t := theme60(p)
	rule60(c, &t, x, y, w)
}

const settingToggleH float32 = 58

func settingToggleRow(c *ui.Context, p *Palette, label, title, detail string, x, y, w float32, on bool, toggle func()) {
	t := theme60(p)
	ts := textScale(c)
	rowH := settingToggleH
	if ts > 1.01 {
		rowH = max(settingToggleH, 10+LineHeight(14*ts)+4+LineHeight(12*ts)+10)
	}
	if detail == "" {
		label60(c, title, x, y+(rowH-LineHeight(14*ts))/2, 14, t.text, 500, max(80, w-66))
	} else {
		detailY := y + 31
		if ts > 1.01 {
			detailY = y + 10 + LineHeight(14*ts) + 4
		}
		label60(c, title, x, y+10, 14, t.text, 500, max(80, w-66))
		label60(c, detail, x, detailY, 12, t.muted, 400, max(80, w-66))
	}
	toggle60(c, &t, label, x+w-51, y+(rowH-24)/2, on, toggle)
}
