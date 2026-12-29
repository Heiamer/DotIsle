package ui

import (
	"cmp"
	"dotisle/settings/i18n"
	"fmt"
	"slices"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// Large cards use a 24-DIP inset, a 60-DIP header and a 56-DIP action
// zone. Their content has its own layout, rather than stretching a small card.
func expandedOverview(r overviewRect) bool { return r.w >= 620 && r.h >= 340 }

func (a *App) expandedMusic(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	g := expandedGuides(r)
	a.cardHeader(r, tr(i18n.KeyUiDashboardAfb3c40c))
	status := tr(i18n.KeyUiDashboard6d97e334)
	if a.hasTrack() {
		status = tr(i18n.KeyWidgetFocusPaused)
		if a.playing() {
			status = tr(i18n.KeyWidgetNoisePlaying)
		}
	}
	cardBadge(p, status, r.x+r.w-overviewInset-64, r.y+20, 64, a.playing())
	cover := min(g.visualW, r.h-204)
	cx, cy := g.left, g.top+4
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bmp := a.coverBitmap(); bmp != nil {
		// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(cover) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(cover) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Image(bmp).Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cover), style.Height(cover), style.Radius(18))
	} else {
		// TODO(mygo 1.0): .Left(cx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(cy) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(cover) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(cover) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cover), style.Height(cover), style.Radius(18), style.Background(Col(s.High))).IgnoreInput(true)
		Icon("music_note", cx+(cover-56)/2, cy+(cover-56)/2, 56, s.OnSurfaceVariant)
	}
	tx, tw := g.bodyX, g.bodyW
	title, artist := a.trackTitle(), a.trackArtist()
	if !a.hasTrack() {
		title, artist = tr(i18n.KeyUiDashboardF80afec7), tr(i18n.KeyUiDashboard533e69f2)
	}
	overviewText(title, tx, cy, tw, overviewLead, s.OnSurface, 1)
	overviewText(artist, tx, cy+40, tw, overviewCaption, s.OnSurfaceVariant, 1)
	lyric := stateString(a.lyricFrame(), tr(i18n.KeyUiDashboard506eabc7), "currentLine")
	if !a.hasTrack() {
		lyric = tr(i18n.KeyUiDashboardD75fc52d)
	}
	lines := 1
	if cover >= 176 {
		lines = 2
	}
	overviewText(lyric, tx, cy+88, tw, overviewBody, s.OnSurface, lines)
	if cover >= 208 {
		overviewText(stateString(a.lyricFrame(), "", "currentTranslation"), tx, cy+144, tw, overviewCaption, s.OnSurfaceVariant, 2)
	}
	fraction, duration := a.mediaFraction()
	seekY := r.y + r.h - 124
	Seekbar(p, tr(i18n.KeyUiDashboard7a5c0fd3), r.x+24, seekY, r.w-48, 20, fraction, stateBool(a.State, "canSeek"), func(f float64) { a.seekTo(f, duration) })
	overviewText(formatTimerTime(int64(a.interpolatedPosition())), g.left, seekY+24, 64, overviewCaption, s.OnSurfaceVariant, 1)
	overviewText(formatTimerTime(int64(duration)), r.x+r.w-80, seekY+24, 56, overviewCaption, s.OnSurfaceVariant, 1)
	a.dashboardTransport(r.x+(r.w-172)/2, r.y+r.h-68)
}

func (a *App) expandedFocus(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	g := expandedGuides(r)
	a.cardHeader(r, tr(i18n.KeyWidgetFocusTitle))
	IconButton(p, tr(i18n.KeyUiDashboard82b317bc), r.x+r.w-56, r.y+16, 32, 32, "timer", false, true, func() { a.navigate(PageFocus) })
	var timer *goTimer
	if items := a.timerItems(); len(items) > 0 {
		timer = &items[0]
	}
	clock, detail, progress := fmt.Sprintf("%02d:00", deckMinutes), tr(i18n.KeyUiDashboard0c992745), float64(0)
	if timer != nil {
		clock, detail, progress = timer.clock(), timer.subtitle(), timer.progress()
	}
	ring := min(g.visualW, g.bottom-g.top-48)
	rx, ry := g.left+(g.visualW-ring)/2, (g.top+g.bottom-ring)/2
	widgetCircle(rx, ry, ring, progress, s.Primary, mix(s.Container, s.OnSurface, .07))
	CenteredText(clock, rx, ry+(ring-64)/2, ring, 64, min(float32(44), ring/4.5), s.OnSurface, true)
	x, w := g.bodyX, min(g.bodyW, float32(512))
	stackH := float32(180)
	if timer != nil {
		stackH = 112
	}
	y := (g.top + g.bottom - stackH) / 2
	overviewText(detail, x, y, w, overviewType{20, 28, 600}, s.OnSurface, 1)
	if timer == nil {
		chipW := (w - 24) / 3
		for i, minutes := range []int{15, 25, 45} {
			Chip(p, fmt.Sprintf(tr(i18n.KeyUiDashboardF998010c), minutes), x+float32(i)*(chipW+12), y+48, chipW, 40, fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), minutes), deckMinutes == minutes, func() { deckMinutes = minutes })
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
	Button(p, tr(i18n.KeyUiDashboard2ee280d5), x, y+stackH-48, w, 48, label, icon, false, a.Connected, func() {
		if timer == nil {
			a.command("timerCreate", a.quickFocusValue())
			return
		}
		a.command("timerAction", map[string]any{"id": timer.ID, "action": timer.primaryAction(), "revision": timer.Revision})
	})
}

func (a *App) expandedTodos(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	g := expandedGuides(r)
	a.cardHeader(r, tr(i18n.KeyWidgetTodoTitle))
	IconButton(p, tr(i18n.KeyUiDashboardCf873628), r.x+r.w-56, r.y+16, 32, 32, "add", false, true, func() { a.openTodoDialog("") })
	today, _ := a.todoNow()
	pending := []goTodo{}
	for _, item := range a.todoItems() {
		if !todoDone(item, today) {
			pending = append(pending, item)
		}
	}
	slices.SortStableFunc(pending, func(a, b goTodo) int { return cmp.Compare(a.Date+a.Time, b.Date+b.Time) })
	a.overviewCount(g, len(pending), tr(i18n.KeyUiDashboardExpandedA97516ca))
	x, w := g.bodyX, g.bodyW
	if len(pending) == 0 {
		y := (g.top + g.bottom - 136) / 2
		overviewText(tr(i18n.KeyUiDashboardExpanded54aff328), x, y, w, overviewLead, s.OnSurface, 1)
		overviewText(tr(i18n.KeyUiDashboardExpandedFbb3606a), x, y+44, w, overviewCaption, s.OnSurfaceVariant, 1)
		Button(p, tr(i18n.KeyUiDashboardExpandedA84ce5c6), x, y+88, 160, 44, tr(i18n.KeyUiDashboardCf873628), "add", false, true, func() { a.openTodoDialog("") })
		return
	}
	rows := int((g.bottom - g.top - 44) / 80)
	for i, item := range pending {
		if i >= rows {
			break
		}
		a.todoAgendaRow(item, i, x, g.top+float32(i)*80, w, 72, i == 0, false)
	}
	widgetTextAction(p, tr(i18n.KeyUiDashboard106fb074), tr(i18n.KeyUiDashboard2e8b21ce)+itoa(len(pending)), x, r.y+r.h-48, w, func() { a.navigate(PageTodos) })
}

func (a *App) expandedQuick(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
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
	rowH := (r.h - 96) / 3
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, row := range rows {
		y := r.y + 64 + float32(i)*rowH
		bg, fg := s.High, s.OnSurfaceVariant
		if row.on {
			bg, fg = s.Primary, s.OnPrimary
		}
		// TODO(mygo 1.0): .Left(r.x + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(y + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(bg)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(r.x+24), style.Top(y+14), style.Width(48), style.Height(48), style.Radius(24), style.Background(Col(bg))).IgnoreInput(true)
		Icon(row.icon, r.x+37, y+27, 22, fg)
		Label(row.title, r.x+92, y+13, 18, s.OnSurface, true, r.w-200)
		Label(row.detail, r.x+92, y+46, 13, s.OnSurfaceVariant, false, r.w-200)
		Switch(p, row.title, r.x+r.w-68, y+24, row.on, row.action)
		if i < 2 {
			// TODO(mygo 1.0): .Left(r.x + 92) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y + rowH - 8) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(r.w - 116) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .06)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(r.x+92), style.Top(y+rowH-8), style.Width(r.w-116), style.Height(1), style.Background(AlphaCol(s.OnSurface, .06))).IgnoreInput(true)
		}
	}
}

func (a *App) expandedNotifications(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	g := expandedGuides(r)
	a.cardHeader(r, tr(i18n.KeyUiDashboardExpanded95ee10e5))
	events := a.historyEvents()
	a.overviewCount(g, len(events), tr(i18n.KeyUiDashboardExpanded024027e4))
	x, w := g.bodyX, g.bodyW
	if len(events) == 0 {
		y := (g.top + g.bottom - 104) / 2
		overviewText(tr(i18n.KeyUiDashboardExpanded9fd18634), x, y, w, overviewLead, s.OnSurface, 1)
		overviewText(tr(i18n.KeyUiDashboardExpandedCcc17200), x, y+44, w, overviewCaption, s.OnSurfaceVariant, 1)
		widgetTextAction(p, tr(i18n.KeyUiDashboardExpanded65c3e022), tr(i18n.KeyUiDashboardExpandedB7b87b6b), x, y+80, w, func() { a.navigate(PageNotifications) })
		return
	}
	rows := int((g.bottom - g.top - 44) / 88)
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, event := range events {
		if i >= rows {
			break
		}
		y := g.top + float32(i)*88
		textX := x
		if event.Kind == "notice" {
			a.notificationRowIcon(event, x, y+10, 32, s.OnSurfaceVariant)
			textX += 44
		}
		overviewText(event.Title, textX, y, x+w-textX-88, overviewTitle, s.OnSurface, 1)
		overviewText(event.Clock, x+w-72, y+2, 72, overviewCaption, s.OnSurfaceVariant, 1)
		overviewText(event.AppName+" · "+event.Body, textX, y+32, x+w-textX, overviewCaption, s.OnSurfaceVariant, 2)
		if i < min(len(events), rows)-1 {
			// TODO(mygo 1.0): .Left(x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(y + 80) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Width(w) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .06)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y+80), style.Width(w), style.Height(1), style.Background(AlphaCol(s.OnSurface, .06))).IgnoreInput(true)
		}
	}
	widgetTextAction(p, tr(i18n.KeyUiDashboardExpanded65c3e022), tr(i18n.KeyUiDashboardExpandedB7b87b6b), x, r.y+r.h-48, w, func() { a.navigate(PageNotifications) })
}
