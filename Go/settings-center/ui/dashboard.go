// Compact, live overview cards. Every value and action uses the existing core contract.
package ui

import (
	"cmp"
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"slices"
	"strings"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const overviewCardHeight float32 = 264

func (a *App) renderOverviewCard(r overviewRect) {
	a.overviewCardSurface(r)
	a.renderOverviewCardBody(r)
}

// A scrolling page owns its shell; nested information tiles still use the
// complete renderer above, so their individual surfaces remain intact.
func (a *App) renderOverviewCardBody(r overviewRect) {
	if strings.HasPrefix(r.key, "plugin:") {
		a.pluginCard(r)
		return
	}
	if overviewIsMore(r.key) {
		a.overviewMore(r)
		return
	}
	if r.h < 180 {
		Label(overviewName(r.key), r.x+20, r.y+20, 14, a.Palette.Scheme.OnSurface, true, r.w-40)
		return
	}
	switch r.key {
	case "aiQuota":
		a.dashboardQuota(r)
	case "music":
		previous := a.Palette
		a.Palette = a.musicCardPalette()
		defer func() { a.Palette = previous }()
		a.dashboardMusic(r)
	case "widget:system":
		a.dashboardSystem(r)
	case "focus":
		a.dashboardFocus(r)
	case "todos":
		a.dashboardTodos(r)
	case "quick":
		a.dashboardQuick(r)
	case "clock":
		a.overviewClock(r)
	case "information":
		a.overviewInformation(r)
	default:
		a.overviewExtra(r)
	}
}

func (a *App) cardHeader(r overviewRect, title string) {
	s := &a.Palette.Scheme
	if r.w >= 620 {
		overviewText(title, r.x+overviewInset, r.y+20, r.w-160, overviewTitle, s.OnSurface, 1)
		return
	}
	Label(title, r.x+20, r.y+18, 15, s.OnSurface, true, r.w-80)
}

func cardBadge(p *Palette, text string, x, y, w float32, active bool) {
	bg := AlphaCol(0x111827, 0.05)
	fg := p.Scheme.OnSurfaceVariant
	if p.Dark {
		bg = AlphaCol(0xFFFFFF, 0.085)
	}
	if active {
		fg = p.Scheme.OnSurface
	}
	if p.HighContrast {
		bg = Col(p.Scheme.High)
		if active {
			bg = Col(mix(p.Scheme.Container, p.Scheme.Primary, .12))
			fg = p.Scheme.Primary
		}
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(24), style.Radius(12), style.Background(bg)).IgnoreInput(true)
	if active {
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+9), style.Top(y+9.5), style.Width(5), style.Height(5), style.Radius(2.5), style.Background(Col(0x10B981))).IgnoreInput(true)
		CenteredText(text, x+6, y, w-6, 24, 10, fg, true).IgnoreInput(true)
		return
	}
	CenteredText(text, x, y, w, 24, 10, fg, true).IgnoreInput(true)
}

func (a *App) dashboardMusic(r overviewRect) {
	if expandedOverview(r) {
		a.expandedMusic(r)
		return
	}
	p, s := &a.Palette, &a.Palette.Scheme
	x, y, w := r.x, r.y, r.w
	a.cardHeader(r, tr(i18n.KeyUiDashboardAfb3c40c))
	status := tr(i18n.KeyUiDashboard6d97e334)
	if a.hasTrack() {
		status = tr(i18n.KeyWidgetFocusPaused)
		if a.playing() {
			status = tr(i18n.KeyWidgetNoisePlaying)
		}
	}
	cardBadge(p, status, x+w-84, y+14, 64, a.playing())
	cover, tx, titleSize := float32(64), float32(100), float32(18)
	if w < 360 {
		cover, tx, titleSize = 44, 76, 15
	}
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bmp := a.coverBitmap(); bmp != nil {
		// TODO(mygo 1.0): .Left(x + 20) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(y + 52) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Image(bmp).Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+52), style.Width(cover), style.Height(cover), style.Radius(12))
	} else {
		coverBg := AlphaCol(0x111827, 0.045)
		coverBorder := AlphaCol(0x111827, 0.06)
		if p.Dark {
			coverBg = AlphaCol(0xFFFFFF, 0.07)
			coverBorder = AlphaCol(0xFFFFFF, 0.09)
		}
		// TODO(mygo 1.0): .Left(x + 20) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(y + 52) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+52), style.Width(cover), style.Height(cover), style.Radius(12), style.Background(coverBg), style.BorderWidth(1), style.BorderColor(coverBorder))
		Icon("music_note", x+20+(cover-24)/2, y+52+(cover-24)/2, 24, s.OnSurfaceVariant)
	}
	title, artist := a.trackTitle(), a.trackArtist()
	if !a.hasTrack() {
		title, artist = tr(i18n.KeyUiDashboardF80afec7), tr(i18n.KeyUiDashboard533e69f2)
	}
	Label(title, x+tx, y+55, titleSize, s.OnSurface, true, w-tx-20)
	Label(artist, x+tx, y+84, 11, s.OnSurfaceVariant, false, w-tx-20)
	lyric := stateString(a.lyricFrame(), "", "currentLine")
	if lyric == "" {
		lyric = tr(i18n.KeyUiDashboard506eabc7)
		if !a.hasTrack() {
			lyric = tr(i18n.KeyUiDashboardD75fc52d)
		}
	}
	Label(lyric, x+20, y+127, 13, s.OnSurfaceVariant, false, w-40)
	Label(stateString(a.lyricFrame(), "", "currentTranslation"), x+20, y+148, 10, s.OnSurfaceVariant, false, w-40)
	fraction, duration := a.mediaFraction()
	Seekbar(p, tr(i18n.KeyUiDashboard7a5c0fd3), x+20, y+r.h-98, w-40, 20, fraction, stateBool(a.State, "canSeek"), func(f float64) { a.seekTo(f, duration) })
	Label(formatTimerTime(int64(a.interpolatedPosition())), x+20, y+r.h-79, 10, s.OnSurfaceVariant, false, 48)
	Label(formatTimerTime(int64(duration)), x+w-62, y+r.h-79, 10, s.OnSurfaceVariant, false, 44)
	a.dashboardTransport(x+(w-172)/2, y+r.h-56)
}

func (a *App) dashboardTransport(x, y float32) {
	p := &a.Palette
	enabled := a.hasTrack()
	IconButton(p, tr(i18n.KeyWidgetMenuPrevTrack), x, y+2, 40, 40, "skip_previous", false, enabled, func() { a.mediaCommand("previous") })
	icon, label := "play_arrow", tr(i18n.KeyUiDashboardEc6b94fc)
	if a.playing() {
		icon, label = "pause", tr(i18n.KeyUiDashboard00673eae)
	}
	IconButton(p, label, x+64, y, 44, 44, icon, true, enabled, func() { a.mediaCommand("toggle") })
	IconButton(p, tr(i18n.KeyWidgetMenuNextTrack), x+132, y+2, 40, 40, "skip_next", false, enabled, func() { a.mediaCommand("next") })
}

func (a *App) dashboardFocus(r overviewRect) {
	if expandedOverview(r) {
		a.expandedFocus(r)
		return
	}
	p, s := &a.Palette, &a.Palette.Scheme
	x, y, w := r.x, r.y, r.w
	a.cardHeader(r, tr(i18n.KeyWidgetFocusTitle))
	IconButton(p, tr(i18n.KeyUiDashboard82b317bc), x+w-50, y+10, 32, 32, "timer", false, true, func() { a.navigate(PageFocus) })
	var timer *goTimer
	if items := a.timerItems(); len(items) > 0 {
		timer = &items[0]
	}
	clock, detail := fmt.Sprintf("%02d:00", deckMinutes), tr(i18n.KeyUiDashboard0c992745)
	if timer != nil {
		clock, detail = timer.clock(), timer.subtitle()
	}
	progress := float64(0)
	if timer != nil {
		progress = timer.progress()
	}
	ringInk, ringTrack := uint32(0x16181D), uint32(0xE5E7EB)
	ringWell := AlphaCol(0x111827, 0.035)
	if p.Dark {
		ringInk, ringTrack = 0xF3F4F6, 0x2B2E36
		ringWell = AlphaCol(0xFFFFFF, 0.045)
	}
	if p.HighContrast {
		ringInk, ringTrack = s.Primary, mix(s.Container, s.OnSurface, .08)
	}
	// TODO(mygo 1.0): .Left(x + w - 76) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(y + 56) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-76), style.Top(y+56), style.Width(56), style.Height(56), style.Radius(28), style.Background(ringWell)).IgnoreInput(true)
	widgetCircle(x+w-74, y+58, 52, progress, ringInk, ringTrack)
	ringLabel := tr(i18n.KeyUiAboutNeoswissB796f2d4)
	if timer != nil {
		if progress > 0 {
			ringLabel = fmt.Sprintf("%d%%", int(math.Round(progress*100)))
		} else if timer.Running {
			ringLabel = tr(i18n.KeyUiDashboardFa1dfd2a)
		}
	}
	CenteredText(ringLabel, x+w-74, y+73, 52, 20, 10, s.OnSurfaceVariant, true).IgnoreInput(true)
	Label(clock, x+20, y+52, 42, s.OnSurface, true, w-106)
	Label(detail, x+22, y+110, 11.5, s.OnSurfaceVariant, false, w-44)
	if timer == nil {
		trayBg := AlphaCol(0x111827, 0.04)
		trayRim := AlphaCol(0x111827, 0.06)
		if p.Dark {
			trayBg = AlphaCol(0xFFFFFF, 0.055)
			trayRim = AlphaCol(0xFFFFFF, 0.08)
		}
		// TODO(mygo 1.0): .Left(x + 20) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(y + 144) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(w - 40) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+144), style.Width(w-40), style.Height(38), style.Radius(19), style.Background(trayBg), style.BorderWidth(1), style.BorderColor(trayRim)).IgnoreInput(true)
		chipW := (w - 48) / 3
		for i, minutes := range []int{15, 25, 45} {
			xx := x + 24 + float32(i)*chipW
			selected := deckMinutes == minutes
			// TODO(mygo 1.0): .Left(xx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y + 148) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(chipW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			button := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(xx), style.Top(y+148), style.Width(chipW), style.Height(30), style.Radius(15), style.Cursor(style.CursorPointer)).Label(fmt.Sprintf(tr(i18n.KeyUiDashboardF998010c), minutes))
			bg, fg := style.Transparent, s.OnSurfaceVariant
			if selected {
				if p.HighContrast {
					bg, fg = Col(mix(s.Container, s.Primary, .12)), s.Primary
				} else if p.Dark {
					bg, fg = AlphaCol(0xFFFFFF, 0.16), 0xFFFFFF
					// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
					// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
					button.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, 0.18))).Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x000000, 0.25)}))
				} else {
					bg, fg = Col(0xFFFFFF), 0x16181D
					// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
					// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
					button.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0x111827, 0.08))).Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x111827, 0.10)}))
				}
			}
			// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
			button.Style(style.Background(bg))
			hoverLayer(&button, bg, s.OnSurface, true)
			// TODO(mygo 1.0): this handler changes deckMinutes, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
			button.OnClick(func() {
				deckMinutes = minutes
			})
			button.Children(func() {
				CenteredText(fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), minutes), 0, 0, chipW, 30, 12, fg, selected)
			})
		}
	}
	label, icon := tr(i18n.KeyCommonActionStartFocus), "play_arrow"
	if timer != nil {
		switch timer.primaryAction() {
		case "pause":
			label, icon = tr(i18n.KeyWidgetMenuPauseFocus), "pause"
		case "resume":
			label = tr(i18n.KeyWidgetMenuResumeFocus)
		case "next":
			label, icon = tr(i18n.KeyUiDashboard8915da48), "skip_next"
		default:
			label = tr(i18n.KeyUiDashboard08e34e8c)
		}
	}
	Button(p, tr(i18n.KeyUiDashboard2ee280d5), x+20, y+r.h-56, w-40, 40, label, icon, false, a.Connected, func() {
		if timer == nil {
			a.command("timerCreate", a.quickFocusValue())
			return
		}
		a.command("timerAction", map[string]any{"id": timer.ID, "action": timer.primaryAction(), "revision": timer.Revision})
	})
}

func (a *App) dashboardTodos(r overviewRect) {
	if r.w >= 620 && a.pendingTodos() == 0 {
		a.overviewEmpty(r, false)
		return
	}
	if expandedOverview(r) {
		a.expandedTodos(r)
		return
	}
	p := &a.Palette
	x, y, w := r.x, r.y, r.w
	a.cardHeader(r, tr(i18n.KeyWidgetTodoTitle))
	IconButton(p, tr(i18n.KeyUiDashboardCf873628), x+w-50, y+10, 32, 32, "add", false, true, func() { a.openTodoDialog("") })
	today, _ := a.todoNow()
	items := a.todoItems()
	slices.SortStableFunc(items, func(a, b goTodo) int { return cmp.Compare(a.Date+a.Time, b.Date+b.Time) })
	pending := []goTodo{}
	for _, item := range items {
		if !todoDone(item, today) {
			pending = append(pending, item)
		}
	}
	if len(pending) == 0 {
		a.todoAgendaEmpty(r)
	}
	rows := int((r.h - 100) / 64)
	for i, item := range pending {
		if i >= rows {
			break
		}
		a.todoAgendaRow(item, i, x+10, y+48+float32(i)*64, w-20, 58, i == 0, false)
	}
	widgetTextAction(p, tr(i18n.KeyUiDashboard106fb074), tr(i18n.KeyUiDashboard2e8b21ce)+itoa(len(pending)), x+22, y+r.h-40, w-44, func() { a.navigate(PageTodos) })
}

func (a *App) dashboardQuick(r overviewRect) {
	if expandedOverview(r) {
		a.expandedQuick(r)
		return
	}
	p, s := &a.Palette, &a.Palette.Scheme
	x, y, w := r.x, r.y, r.w
	a.cardHeader(r, tr(i18n.KeyUiDashboardE5fcb6fe))
	rows := []struct {
		title, detail, icon string
		on                  bool
		action              func()
	}{
		{tr(i18n.KeyUiCoui2049dca265), tr(i18n.KeyUiDashboard7ee6a41d), "dialpad", a.Prefs.Island, func() { a.command("toggleVisibility", nil) }},
		{tr(i18n.KeyUiDashboard00188fe7), tr(i18n.KeyUiDashboard7e32c564), "volume_up", a.notificationsPaused(), func() { a.pushNative("PauseNotifications", !a.notificationsPaused()) }},
		{tr(i18n.KeyUiDashboard59f58bfe), tr(i18n.KeyUiDashboardBfba2b3f), "dark_mode", a.Palette.Dark, a.toggleDark},
	}
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, row := range rows {
		top := y + 52 + float32(i)*66
		rowBg := AlphaCol(0x111827, 0.032)
		rowRim := AlphaCol(0x111827, 0.05)
		if p.Dark {
			rowBg = AlphaCol(0xFFFFFF, 0.045)
			rowRim = AlphaCol(0xFFFFFF, 0.07)
		}
		if row.on {
			rowBg = AlphaCol(s.Primary, 0.065)
			rowRim = AlphaCol(s.Primary, 0.16)
			if p.Dark {
				rowBg = AlphaCol(0xFFFFFF, 0.085)
				rowRim = AlphaCol(0xFFFFFF, 0.16)
			}
		}
		// TODO(mygo 1.0): .Left(x + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(top) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(w - 28) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+14), style.Top(top), style.Width(w-28), style.Height(58), style.Radius(16), style.Background(rowBg), style.BorderWidth(1), style.BorderColor(rowRim)).IgnoreInput(true)
		bg := AlphaCol(0x111827, 0.055)
		fg := s.OnSurfaceVariant
		if p.Dark {
			bg = AlphaCol(0xFFFFFF, 0.08)
		}
		if row.on {
			if p.HighContrast {
				bg, fg = Col(s.Primary), s.OnPrimary
			} else if p.Dark {
				bg, fg = Col(0xF3F4F6), 0x111316
			} else {
				bg, fg = Col(0x16181D), 0xFFFFFF
			}
		}
		// TODO(mygo 1.0): .Left(x + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(top + 12) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+24), style.Top(top+12), style.Width(34), style.Height(34), style.Radius(12), style.Background(bg)).IgnoreInput(true)
		Icon(row.icon, x+32, top+20, 18, fg)
		Label(row.title, x+68, top+10, 13.5, s.OnSurface, true, w-146)
		Label(row.detail, x+68, top+32, 10.5, s.OnSurfaceVariant, false, w-146)
		Switch(p, row.title, x+w-68, top+16, row.on, row.action)
	}
}
