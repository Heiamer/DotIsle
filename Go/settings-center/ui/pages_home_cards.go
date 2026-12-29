// The five deck card bodies (overview.rs fn content), each at Original geometry.
package ui

import (
	"dotisle/settings/i18n"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// deckMusicCard is music_card::render on the Grid: cover column left, lyric column
// right, transport centered over the progress line.
func (a *App) deckMusicCard(p *Palette, w, h float32) {
	s := &p.Scheme
	inset := float32(24)
	column := float32(math8Round(float64(w) * 0.24 / 8))
	if column < 192 {
		column = 192
	}
	if column > 224 {
		column = 224
	}
	right := inset + column + 32
	coverSize := clampF32(h-222, 64, 112)
	titleY := 64 + coverSize + 12
	controlsW := float32(164)

	// Cover column.
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bmp := a.coverBitmap(); bmp != nil {
		// TODO(mygo 1.0): .Left(inset + (column-coverSize)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Image(bmp).
			Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(inset+(column-coverSize)/2), style.Top(64), style.Width(coverSize), style.Height(coverSize), style.Radius(15))
	} else {
		// TODO(mygo 1.0): .Left(inset + (column-coverSize)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(s.SecondaryContainer)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(inset+(column-coverSize)/2), style.Top(64), style.Width(coverSize), style.Height(coverSize), style.Radius(15), style.Background(Col(s.SecondaryContainer))).Children(func() {
			size := coverSize * 0.32
			if svg := Symbol("music_note"); svg != nil {
				// TODO(mygo 1.0): .FontSize(size) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontSize(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .TextColor(Col(s.OnSurfaceVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Left((coverSize - size) / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Top((coverSize - size) / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Icon(svg).Style(style.FontSize(size), style.TextColor(Col(s.OnSurfaceVariant)), style.Position(style.Absolute), style.Left((coverSize-size)/2), style.Top((coverSize-size)/2))
			}
		})
	}
	CenteredText(a.trackTitle(), inset, titleY, column, 28, 20, s.OnSurface, true)
	CenteredText(a.trackArtist(), inset, titleY+34, column, 18, 12, s.OnSurfaceVariant, false)

	// Lyrics: three lines centered vertically in the lyrics area (Grid lyrics rect).
	a.deckLyrics(p, right, 64, w-right-inset, h-156)

	// Transport: under cover, y = height - 78 (Grid.controls).
	a.playerControls(inset+(column-controlsW)/2, h-78, false)
	// Progress: right column, y = height - 64 (Grid.progress).
	fraction, duration := a.mediaFraction()
	Seekbar(p, tr(i18n.KeyUiDashboard7a5c0fd3), right, h-64, w-right-inset, 24, fraction,
		stateBool(a.State, "canSeek"), func(f float64) { a.seekTo(f, duration) })
}

// deckLyrics shows previous/current/next at the music-card sizes.
func (a *App) deckLyrics(p *Palette, x, y, w, h float32) {
	s := &p.Scheme
	previous := stateString(a.lyricFrame(), "", "previousLine")
	current := stateString(a.lyricFrame(), tr(i18n.KeyUiPagesHomeCards0c446fd6), "currentLine")
	next := stateString(a.lyricFrame(), "", "nextLine")
	translated := stateString(a.lyricFrame(), "", "currentTranslation")

	rows := []struct {
		text  string
		size  float32
		color uint32
		bold  bool
	}{
		{previous, 17, s.OnSurfaceVariant, false},
		{current, 25, s.OnSurface, true},
		{next, 17, s.OnSurfaceVariant, false},
	}
	total := float32(0)
	for _, row := range rows {
		if row.text != "" {
			total += LineHeight(row.size)
		}
	}
	if translated != "" {
		total += 23
	}
	cursor := y + (h-total)/2
	for _, row := range rows {
		if row.text == "" {
			continue
		}
		Label(row.text, x, cursor, row.size, row.color, row.bold, w)
		cursor += LineHeight(row.size)
	}
	if translated != "" {
		Label(translated, x, cursor, 13, s.OnSurfaceVariant, false, w)
	}
}

// deckFocusCard mirrors overview.rs content case 1.
func (a *App) deckFocusCard(p *Palette, w, h float32) {
	s := &p.Scheme
	var timer *goTimer
	if timers := a.timerItems(); len(timers) > 0 {
		timer = &timers[0]
	}
	clock := "25:00"
	subtitle := tr(i18n.KeyUiPagesHomeCards300ccfa1)
	if timer != nil {
		clock = timer.clock()
		subtitle = timer.subtitle()
	}
	Label(clock, 26, 64, 62, s.OnSurface, true, w-310)
	Label(subtitle, 30, 151, 13, s.OnSurfaceVariant, false, w-320)
	bx := w - 246
	label, icon := tr(i18n.KeyCommonActionStartFocus), "play_arrow"
	if timer != nil {
		switch timer.primaryAction() {
		case "pause":
			label, icon = tr(i18n.KeyWidgetMenuPauseFocus), "pause"
		case "resume":
			label, icon = tr(i18n.KeyWidgetMenuResumeFocus), "play_arrow"
		case "next":
			label, icon = tr(i18n.KeyUiDashboard8915da48), "skip_next"
		default:
			label = tr(i18n.KeyUiDashboard08e34e8c)
		}
	}
	if timer != nil {
		Button(p, tr(i18n.KeyUiDashboard2ee280d5), bx, 72, 216, 48, label, icon, false, true, func() {
			a.command("timerAction", map[string]any{
				"id": timer.ID, "action": timer.primaryAction(), "revision": timer.Revision})
		})
		Button(p, tr(i18n.KeyUiPagesHomeCardsF6e93951), bx, 132, 102, 38, tr(i18n.KeyCommonActionReset), "restart_alt", true, true, func() {
			a.command("timerAction", map[string]any{
				"id": timer.ID, "action": "reset", "revision": timer.Revision})
		})
	} else {
		Button(p, tr(i18n.KeyCommonActionStartFocus), bx, 72, 216, 48, label, icon, false, true, func() {
			a.command("timerCreate", a.quickFocusValue())
		})
		Button(p, tr(i18n.KeyUiPagesHomeCardsEe3fc495), bx, 132, 102, 38, tr(i18n.KeyCommonActionReset), "restart_alt", true, true, func() {
			a.command("timerCreate", a.quickFocusValue())
		})
	}
	Button(p, tr(i18n.KeyUiPagesHomeCards320d0754), bx+114, 132, 102, 38, tr(i18n.KeyUiPagesHomeCardsEd9b23d0), "", true, true, func() {
		a.navigate(PageFocus)
	})
	if timer != nil {
		trackY := h - 83
		// TODO(mygo 1.0): .Background(Col(s.OutlineVariant)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(30), style.Top(trackY), style.Width(w-60), style.Height(6), style.Radius(3), style.Background(Col(s.OutlineVariant)))
		// TODO(mygo 1.0): .Width(float32(float64(w-60) * timer.progress())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(30), style.Top(trackY), style.Width(float32(float64(w-60)*timer.progress())), style.Height(6), style.Radius(3), style.Background(Col(s.Primary)))
		Label(timer.subtitle(), 30, h-57, 12, s.OnSurfaceVariant, false, w-60)
	} else {
		Label(tr(i18n.KeyUiPagesHomeCards427069f0), 30, h-84, 11, s.OnSurfaceVariant, false, 100)
		minutes := [3]int{15, 25, 45}
		for j, min := range minutes {
			Chip(p, tr(i18n.KeyUiPagesHomeCards1adf9a54), 28+float32(j)*110, h-57, 100, 34,
				itoa(min)+tr(i18n.KeyWidgetUnitSpMinutes), deckMinutes == min, func() {
					deckMinutes = min
					a.savePrefs()
				})
		}
		Label(tr(i18n.KeyUiPagesHomeCardsE23b0d10), w-246, h-47, 11, s.OnSurfaceVariant, false, 216)
	}
}

// deckTodosCard mirrors overview.rs content case 2.
func (a *App) deckTodosCard(p *Palette, w, h float32) {
	s := &p.Scheme
	Label(itoa(a.pendingTodos())+tr(i18n.KeyUiPagesHomeCardsFeb12f4e), 28, 65, 12, s.OnSurfaceVariant, false, w-360)
	Button(p, tr(i18n.KeyUiPagesHomeCards31855adc), w-278, 60, 116, 34, tr(i18n.KeyUiPagesHomeCards31855adc), "", true, true, func() {
		a.showQuickReminder = true
	})
	Button(p, tr(i18n.KeyUiDashboardCf873628), w-150, 60, 124, 34, tr(i18n.KeyUiDashboardCf873628), "add", false, true, func() {
		a.todoDialog = true
	})
	now, _ := a.todoNow()
	all := a.todoItems()
	var items []goTodo
	for _, t := range all {
		if !todoDone(t, now) {
			items = append(items, t)
		}
	}
	if len(items) == 0 {
		if svg := Symbol("eco"); svg != nil {
			Icon("eco", 32, 127, 36, s.Primary)
		}
		Label(tr(i18n.KeyUiPagesHomeCardsDa0e0d6b), 90, 119, 25, s.OnSurface, true, w-122)
		Label(tr(i18n.KeyUiPagesHomeCardsD9c639e1), 92, 162, 13, s.OnSurfaceVariant, false, w-124)
	}
	for j, item := range items {
		if j >= 2 {
			break
		}
		y := 108 + float32(j)*64
		// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.High, 0.6)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(22), style.Top(y), style.Width(w-44), style.Height(56), style.Radius(16), style.Background(AlphaCol(s.High, 0.6)))
		IconButton(p, tr(i18n.KeyUiPagesHomeCards7d28902b), 28, y+7, 40, 40, "check", false, true, func() {
			a.command("todoComplete", map[string]any{"id": item.ID, "completed": true})
		})
		Label(item.Title, 82, y+6, 15, s.OnSurface, true, w-266)
		meta := item.Date + "  " + item.Time
		if item.Daily {
			meta += tr(i18n.KeyUiPagesHomeCards22763e23)
		}
		Label(meta, 82, y+32, 11, s.OnSurfaceVariant, false, w-266)
		id := item.ID
		Button(p, tr(i18n.KeyUiPagesHomeCards0a8982f4), w-174, y+10, 84, 36, tr(i18n.KeyIslandAiEdit), "", true, true, func() {
			a.openTodoDialog(id)
		})
		IconButton(p, tr(i18n.KeyUiPagesHomeCardsD80b71c9), w-78, y+10, 36, 36, "delete", false, true, func() {
			a.command("todoDelete", map[string]any{"id": id})
		})
	}
	Button(p, tr(i18n.KeyUiPagesHomeCardsF3045db8), 26, h-45, 124, 32, tr(i18n.KeyUiOverviewToday6001105ea4), "", true, true, func() {
		a.navigate(PageTodos)
	})
}

// deckNotificationsCard mirrors overview.rs content case 3.
func (a *App) deckNotificationsCard(p *Palette, w, h float32) {
	s := &p.Scheme
	paused := stateBool(a.settings(), "PauseNotifications")
	events, _ := a.State["notificationHistory"].([]any)
	count := len(events)
	text := tr(i18n.KeyUiPagesHomeCardsAa92e8b1) + itoa(count) + tr(i18n.KeyUiPagesHomeCardsB1786162)
	if paused {
		text = tr(i18n.KeyUiPagesHomeCards7ea1f543)
	}
	Label(text, 28, 65, 12, s.OnSurfaceVariant, false, w-360)
	Button(p, tr(i18n.KeyUiPagesHomeCardsEb29c6a0), w-294, 60, 130, 34,
		map[bool]string{true: tr(i18n.KeyUiPagesHomeCards9d088c33), false: tr(i18n.KeyUiPagesHomeCards43fb98fb)}[paused],
		map[bool]string{true: "play_arrow", false: "pause"}[paused], true, true, func() {
			a.pushNative("PauseNotifications", !paused)
		})
	Button(p, tr(i18n.KeyUiPagesHomeCardsC4dcab8a), w-152, 60, 126, 34, tr(i18n.KeyUiPagesHomeCardsEd2172fd), "", true, true, func() {
		a.navigate(PageNotifications)
	})
	if count == 0 {
		Icon("volume_up", 32, 135, 34, s.Primary)
		Label(tr(i18n.KeyUiPagesHomeCardsE286b539), 90, 121, 25, s.OnSurface, true, w-122)
		Label(tr(i18n.KeyUiPagesHomeCardsA85762ab), 92, 165, 13, s.OnSurfaceVariant, false, w-124)
	}
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for j, raw := range events {
		if j >= 2 {
			break
		}
		event, _ := raw.(map[string]any)
		y := 108 + float32(j)*64
		// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.High, 0.6)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(22), style.Top(y), style.Width(w-44), style.Height(56), style.Radius(16), style.Background(AlphaCol(s.High, 0.6)))
		a.notificationRowIcon(goHistoryEvent{
			ID: stateString(event, "", "id"), Kind: stateString(event, "", "kind"), SourceID: notificationSourceID(event),
		}, 36, y+17, 20, s.OnSurfaceVariant)
		Label(stateString(event, tr(i18n.KeyUiPagesHomeCards7a66c0d0), "title"), 74, y+5, 14, s.OnSurface, true, w-270)
		Label(stateString(event, "", "body"), 74, y+31, 11, s.OnSurfaceVariant, false, w-270)
		Label(stateString(event, "", "clock"), w-174, y+8, 10, s.OnSurfaceVariant, false, 132)
		id := stateString(event, "", "id")
		sourceID := notificationSourceID(event)
		kind, _ := event["kind"].(string)
		if kind == "notice" {
			Button(p, tr(i18n.KeyUiPagesHomeCardsCaa50235), w-174, y+24, 132, 28, tr(i18n.KeyUiPagesHomeCardsCaa50235), "", true, true, func() {
				a.command("historyOpen", historyOpenPayload(id, sourceID))
			})
		} else if todoID, ok := event["todoId"].(string); ok {
			Button(p, tr(i18n.KeyUiPagesHomeCards0034e7bd), w-174, y+24, 132, 28, tr(i18n.KeyUiPagesHomeCards0034e7bd), "", true, true, func() {
				a.openTodoDialog(todoID)
			})
		}
	}
	Button(p, tr(i18n.KeyUiPagesHomeCardsC2043914), 26, h-45, 132, 32, tr(i18n.KeyUiPagesHomeCardsC2043914), "settings", true, true, func() {
		a.openSettings(242)
	})
}

// deckWidgetsCard mirrors overview.rs content case 4: six add entries.
func (a *App) deckWidgetsCard(p *Palette, w, h float32) {
	s := &p.Scheme
	Label(tr(i18n.KeyUiPagesHomeCardsDd5cb147), 28, 65, 13, s.OnSurfaceVariant, false, w-56)
	kinds := []struct {
		label, detail, icon string
	}{
		{tr(i18n.KeyUiDesktopAppleCb6d970c), tr(i18n.KeyUiPagesHomeCards0710d5e4), "timer"},
		{tr(i18n.KeyUiPagesHomeCards2ecbc116), tr(i18n.KeyUiPagesHomeCardsB553fd3d), "timer"},
		{tr(i18n.KeyCommonTodoTitle), tr(i18n.KeyUiPagesHomeCards5b07be1c), "checklist"},
		{tr(i18n.KeyWidgetFocusTitle), tr(i18n.KeyUiPagesHomeCards57202515), "play_arrow"},
		{tr(i18n.KeyUiDashboardAfb3c40c), tr(i18n.KeyUiPagesHomeCards5ff27500), "music_note"},
		{tr(i18n.KeyIslandOsdSysStatus), tr(i18n.KeyUiPagesHomeCards329469fd), "settings"},
	}
	cw := (w - 76) / 3
	for j, kind := range kinds {
		x := 26 + float32(j%3)*(cw+12)
		y := 102 + float32(j/3)*64
		canAdd := a.widgetCount() < 16
		// TODO(mygo 1.0): .Left(x) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(y) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.High, 0.6)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		row := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(cw), style.Height(54), style.Radius(16), style.Background(AlphaCol(s.High, 0.6))).
			Label(tr(i18n.KeyUiFocusTodos6094191ce2) + kind.label + tr(i18n.KeyUiCoui204c54093a))
		if !canAdd {
			row.Disabled(true)
		}
		hoverLayer(&row, AlphaCol(s.High, 0.6), s.OnSurface, canAdd)
		if canAdd {
			idx := j
			row.OnClick(func() {
				a.command("widgetAdd", map[string]any{
					"kind": homeWidgetKind(idx), "size": homeWidgetDefaultSize(idx)})
				a.requestRebuild()
			})
		}
		row.Children(func() {
			Icon(kind.icon, x+14, y+16, 22, s.Primary)
			Label(kind.label, x+48, y+8, 14, s.OnSurface, true, cw-82)
			Label(kind.detail, x+48, y+31, 10, s.OnSurfaceVariant, false, cw-76)
			Icon("add", x+cw-28, y+19, 16, s.OnSurfaceVariant)
		})
	}
	Button(p, tr(i18n.KeyUiPagesHomeCardsCd597d97), 26, h-45, 180, 32, tr(i18n.KeyUiPagesHomeCards49e4f3f5), "", true, true, func() {
		a.navigate(PageWidgets)
	})
}
