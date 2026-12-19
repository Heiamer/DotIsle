package ui

import (
	"strconv"
	"strings"
	"time"

	"dotisle/settings/i18n"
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
	if a.Page == PageSettings {
		if a.Shell60 {
			return PageSettings
		}
		return a.settingsPanel.returnPage
	}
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
	ui.Box(c).Key("setting-highlight-"+targetID).Absolute().Left(x-2).Top(y-2).Width(w+4).Height(h+4).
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
// Shell60 content region so the persistent sidebar and header stay visible.
func (a *App) settingsInShellView(c *ui.Context, t *tokens60, w, h float32) {
	p := a.Palette
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	ts := textScale(c)
	navW := min(float32(188)*min(ts, 1.3), max(float32(132), w*.26))
	if w < 520 {
		navW = min(navW, max(float32(124), w*.34))
	}
	panel := ui.Box(c).Key("settings-in-shell").Absolute().Left(0).Top(0).Width(w).Height(h).Label("点屿设置视图")
	panel.Children(func() {
		ui.Box(c).Absolute().Left(0).Top(0).Width(navW).Height(h).Radius(12).
			Background(Col(t.sidebar)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).IgnoreInput(true)
		a.settingsSidebar(c, t, navW, h, category, true)

		x := navW + 20
		if w < 520 {
			x = navW + 12
		}
		bodyW := max(float32(140), w-x)
		top := float32(4)
		subY := top + 26
		nextTop := top + 54
		if ts > 1.01 {
			subY = top + LineHeight(16*ts) + 6
			nextTop = subY + LineHeight(12*ts) + 12
		}
		heading60(c, group.name, x, top, 16, t.text, bodyW)
		label60(c, section.detail, x, subY, 12, t.secondary, 400, bodyW)
		top = nextTop
		if len(group.sections) > 1 {
			top = a.settingsSubcategories(c, t, group.sections, section.tab, x, top, bodyW) + 12
		}
		bodyBottom := h
		if section.tab == tabExtensions {
			bodyBottom = h - extensionFooterHeight + 20
		}
		viewportH := max(0, bodyBottom-top)
		ui.Scroll(c).Key("settings-body-" + strconv.Itoa(int(section.tab))).Absolute().Left(x - 3).Top(top).
			Width(bodyW + 6).Height(viewportH).Scrollbars(true).TrackScroll(&state.scroll).
			Label("设置选项").Children(func() {
			ui.Box(c).Width(bodyW + 3).Height(state.bodyHeight).Children(func() {
				clear(state.targetY)
				clear(state.targetH)
				height := a.settingsBody(c, &p, section.tab, 3, 5, bodyW-6) + 16
				if state.bodyHeight != height {
					state.bodyHeight = height
					c.AnimationFrame()
				}
				a.applyPendingSettingScroll(c, viewportH)
			})
		})
		if section.tab == tabExtensions {
			a.extensionFooter(c, t, x, bodyBottom, bodyW)
		}
	})
}

// settingsPanelView renders the non-modal settings surface for the legacy 5.x
// shell (when Shell60 is false) without a full-screen modal overlay.
func (a *App) settingsPanelView(c *ui.Context, w, h float32) {
	if a.Page != PageSettings || a.Shell60 {
		return
	}
	p := a.Palette
	t := theme60(&p)
	s := &p.Scheme
	if !p.HighContrast {
		s.Surface, s.Container, s.High, s.SecondaryContainer = t.canvas, t.surface, t.inset, t.control
		s.OnSurface, s.OnSurfaceVariant, s.OutlineVariant = t.text, t.secondary, t.border
		s.Primary, s.OnPrimary, s.PrimaryContainer = t.blue, t.onBlue, t.rowActive
	}
	state := &a.settingsPanel
	category, section := settingLocation(settingLeaf(a.SettingsTab))
	group := settingsCategories[category]
	ts := textScale(c)
	side := min(sidebarWidth60(c, w), max(float32(148), w*.30))
	if c.Shortcut(0, ui.KeyEscape) {
		a.closeSettings()
		c.AnimationFrame()
		return
	}
	back := ui.Box(c).Key("settings-panel").Absolute().Fill().
		Label("点屿设置面板").Background(Col(t.canvas))
	back.Children(func() {
		ui.Box(c).Absolute().Left(0).Top(0).Width(side).Height(h).Background(Col(t.sidebar)).IgnoreInput(true)
		ui.Box(c).Absolute().Left(side - 1).Top(0).Width(1).Height(h).IgnoreInput(true).
			Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))
		ui.Box(c).Absolute().Left(side).Top(0).Width(max(float32(80), w-side)).Height(48).DragWindow()
		a.settingsSidebar(c, &t, side, h, category, false)
		x := side + 26
		bodyW := max(float32(200), w-x-26)
		subY := float32(53)
		top := float32(84)
		if ts > 1.01 {
			subY = 23 + LineHeight(17*ts) + 6
			top = subY + LineHeight(12*ts) + 14
		}
		heading60(c, group.name, x, 23, 17, t.text, max(float32(100), bodyW-100*ts))
		label60(c, section.detail, x, subY, 12, t.secondary, 400, bodyW)
		if len(group.sections) > 1 {
			top = a.settingsSubcategories(c, &t, group.sections, section.tab, x, top, bodyW) + 12
		}
		bodyBottom := h - 20
		if section.tab == tabExtensions {
			bodyBottom = h - extensionFooterHeight
		}
		viewportH := max(0, bodyBottom-top)
		ui.Scroll(c).Key("settings-body-" + strconv.Itoa(int(section.tab))).Absolute().Left(x - 3).Top(top).
			Width(bodyW + 14).Height(viewportH).Scrollbars(true).TrackScroll(&state.scroll).
			Label("设置选项").Children(func() {
			ui.Box(c).Width(bodyW + 9).Height(state.bodyHeight).Children(func() {
				clear(state.targetY)
				clear(state.targetH)
				height := a.settingsBody(c, &p, section.tab, 3, 5, bodyW) + 12
				if state.bodyHeight != height {
					state.bodyHeight = height
					c.AnimationFrame()
				}
				a.applyPendingSettingScroll(c, viewportH)
			})
		})
		if section.tab == tabExtensions {
			a.extensionFooter(c, &t, x, bodyBottom, bodyW)
		}
		closeW := max(float32(80), textWidth60("返回", 13*ts)+36)
		Button60(c, &t, "关闭设置", w-closeW-26, 17, closeW, 30, "返回", "", 3, true, a.closeSettings).Label("关闭设置")
	})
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
	ui.Box(c).Absolute().Left(10).Top(searchY).Width(w-20).Height(searchH).Radius(8).
		Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)).IgnoreInput(true)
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
	ui.Scroll(c).Key("settings-navigation").Absolute().Left(10).Top(navTop).Width(w - 20).Height(max(float32(40), h-navTop-12)).
		Scrollbars(true).TrackScroll(&state.navScroll).Label("设置分类").Children(func() {
		if query == "" {
			ui.Box(c).Width(w - 20).Height(float32(len(settingsCategories)) * pitch).
				Role(ui.RoleNavigation).Label("设置分类").Children(func() {
				for i, category := range settingsCategories {
					tab := category.sections[0].tab
					a.settingsNavItemKeyed(c, t, "settings-cat-"+strconv.Itoa(i), "设置分类 "+category.name, category.name, category.icon, w-20, float32(i)*pitch, i == active, func() {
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
					w-20, float32(i)*pitch, false, func() {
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
	a.settingsNavItemKeyed(c, t, label, label, name, icon, w, y, selected, action)
}

func (a *App) settingsNavItemKeyed(c *ui.Context, t *tokens60, key, label, name, icon string, w, y float32, selected bool, action func()) {
	ts := textScale(c)
	itemH := sidebarItemHeight60(c)
	ink, weight := t.text, 500
	e := ui.ButtonBase(c).Key(key).Absolute().Left(0).Top(y).Width(w).Height(itemH).Radius(8).
		Role(ui.RoleTab).Label(label).AccessSelected(selected).Cursor(ui.CursorPointer)
	if selected {
		e.Current(ui.CurrentPage)
		ink, weight = t.blue, 600
		if t.dark {
			e.Background(Col(t.control))
		} else {
			e.Background(Col(t.surface)).Border(1, AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))
		}
	} else if e.Hovered() {
		e.Background(Col(t.hover))
	}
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
		e := ui.ButtonBase(c).Key("settings-section-" + strconv.Itoa(int(section.tab))).Absolute().Left(left).Top(y).
			Width(bw).Height(pillH).Radius(8).Label("设置分组 " + section.name).AccessSelected(selected).
			Cursor(ui.CursorPointer)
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
	border := AlphaCol(0, .08)
	if c.Theme().Dark {
		border = AlphaCol(0xFFFFFF, .08)
	}
	if c.Preferences().HighContrast {
		border = c.Theme().Border
	}
	return ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(14).
		Background(Col(ink)).Border(1, border)
}

func settingSeparator(c *ui.Context, p *Palette, x, y, w float32) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(1).Background(AlphaCol(p.Scheme.OnSurface, .09)).IgnoreInput(true)
}

const settingToggleH float32 = 58

func settingToggleRow(c *ui.Context, p *Palette, label, title, detail string, x, y, w float32, on bool, toggle func()) {
	ts := textScale(c)
	rowH := settingToggleH
	if ts > 1.01 {
		rowH = max(settingToggleH, 10+LineHeight(14*ts)+4+LineHeight(12*ts)+10)
	}
	if detail == "" {
		Label(c, title, x, y+(rowH-LineHeight(14*ts))/2, 14, p.Scheme.OnSurface, false, max(80, w-66))
	} else {
		detailY := y + 31
		if ts > 1.01 {
			detailY = y + 10 + LineHeight(14*ts) + 4
		}
		Label(c, title, x, y+10, 14, p.Scheme.OnSurface, false, max(80, w-66))
		Label(c, detail, x, detailY, 12, p.Scheme.OnSurfaceVariant, false, max(80, w-66))
	}
	t := theme60(p)
	toggle60(c, &t, label, x+w-51, y+(rowH-24)/2, on, toggle)
}
