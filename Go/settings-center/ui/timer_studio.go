package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const timerStudioHeight = 356

func (a *App) timerCards(p *Palette, t *goTimer, lx, ly, w float32) {
	s := &p.Scheme
	left := (w - 16) * .54
	right := w - left - 16
	rx := lx + left + 16
	appleWidgetSurface(p, overviewRect{"", lx, ly, left, timerStudioHeight})
	appleWidgetSurface(p, overviewRect{"", rx, ly, right, timerStudioHeight})
	mode := []string{tr(i18n.KeyWidgetFocusPomodoro), tr(i18n.KeyWidgetCountdownTitle), tr(i18n.KeyIslandTimerStopwatch)}[max(0, min(focusUI.mode, 2))]
	title := mode
	if t != nil && t.Name != "" {
		title = t.Name
	}
	Label(title, lx+24, ly+20, 15, s.OnSurface, true, left-136)
	status := tr(i18n.KeyWidgetFocusReady)
	pillBg := AlphaCol(s.OnSurface, .06)
	pillFg := s.OnSurfaceVariant
	dotCol := s.Outline
	if t != nil {
		status = tr(i18n.KeyWidgetFocusPaused)
		if t.Running {
			status = tr(i18n.KeyWidgetFocusInProgress)
			pillBg = AlphaCol(s.Primary, .14)
			pillFg = s.Primary
			dotCol = s.Primary
		} else if t.Finished {
			status = tr(i18n.KeyCommonStatusCompleted)
			pillBg = AlphaCol(s.Primary, .12)
			pillFg = s.Primary
			dotCol = s.Primary
		}
	}
	// TODO(mygo 1.0): .Left(lx + left - 102) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(pillBg) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	pill := ui.Box().Style(style.Position(style.Absolute), style.Left(lx+left-102), style.Top(ly+17), style.Width(78), style.Height(26), style.Radius(13), style.Background(pillBg)).IgnoreInput(true)
	if !p.HighContrast {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		pill.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(pillFg, .18)))
	}
	pill.Children(func() {
		// TODO(mygo 1.0): .Background(Col(dotCol)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(10), style.Top(10), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(dotCol))).IgnoreInput(true)
		Label(status, 22, 5, 11, pillFg, true, 52)
	})
	clock := formatTimerTime(int64(focusUI.minutes * 60))
	if focusUI.seconds > 0 {
		clock = formatTimerTime(int64(focusUI.seconds))
	}
	if focusUI.mode == 2 {
		clock = "00:00"
	}
	if t != nil {
		clock = t.clock()
	}
	fraction := float64(0)
	if t != nil {
		fraction = t.progress()
	}
	ringSize := float32(194)
	cx, cy := lx+(left-ringSize)/2, ly+56
	ink := s.Primary
	if focusUI.mode == 2 {
		ink = s.OnSurface
	}
	// 内环微光垫底，增强计时舞台空间层次
	// TODO(mygo 1.0): .Left(cx + 12) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Radius((ringSize - 24) / 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Radius(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(AlphaCol(ink, .04)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(cx+12), style.Top(cy+12), style.Width(ringSize-24), style.Height(ringSize-24), style.Radius((ringSize-24)/2), style.Background(AlphaCol(ink, .04))).IgnoreInput(true)
	widgetCircle(cx, cy, ringSize, fraction, ink, mix(s.Container, s.OnSurface, .06))
	size := float32(42)
	if len(clock) > 5 {
		size = 32
	}
	CenteredText(clock, cx-24, cy+56, ringSize+48, 64, size, s.OnSurface, true)
	subtitle := []string{tr(i18n.KeyUiTimerStudioDf00bb4c), tr(i18n.KeyUiTimerStudio2e0e305f), tr(i18n.KeyUiPagesFocus56005b22)}[max(0, min(focusUI.mode, 2))]
	if t != nil {
		subtitle = t.subtitle()
	}
	CenteredText(subtitle, lx+24, cy+121, left-48, 22, 11.5, s.OnSurfaceVariant, false)
	if focusUI.mode == 0 {
		rounds, round := int64(max(focusUI.rounds, 1)), int64(0)
		if t != nil {
			rounds, round = max64(t.Rounds, 1), max64(t.Round, 0)
		}
		if rounds > 8 {
			CenteredText(fmt.Sprintf(tr(i18n.KeyUiTimerStudio6071c2c0), round, rounds), lx+24, ly+258, left-48, 22, 11, s.Primary, true)
		}
		dots := int(min(rounds, 8))
		for i := 0; i < dots && rounds <= 8; i++ {
			color := mix(s.Container, s.OnSurface, .12)
			dotW := float32(7)
			if int64(i) < round {
				color = s.Primary
			} else if int64(i) == round && t != nil && t.Running {
				color = s.Primary
				dotW = 14
			}
			// TODO(mygo 1.0): .Left(lx + left/2 - float32(dots*15)/2 + float32(i*15) + 2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(color)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(lx+left/2-float32(dots*15)/2+float32(i*15)+2), style.Top(ly+264), style.Width(dotW), style.Height(7), style.Radius(3.5), style.Background(Col(color))).IgnoreInput(true)
		}
	}
	label, icon := tr(i18n.KeyUiTimerStudio1359c722), "play_arrow"
	if t != nil {
		switch t.primaryAction() {
		case "pause":
			label, icon = tr(i18n.KeyCommonActionPause), "pause"
		case "resume":
			label = tr(i18n.KeyCommonActionResume)
		default:
			label = tr(i18n.KeyUiFocusSession60F17fc9b7)
		}
	}
	Button(p, label, lx+24, ly+292, left-104, 44, label, icon, false, a.Connected, func() {
		if t != nil {
			a.timerAction(t.ID, t.primaryAction())
		} else {
			a.startTimer("")
		}
	})
	IconButton(p, tr(i18n.KeyUiPagesHomeCardsF6e93951), lx+left-68, ly+292, 44, 44, "restart_alt", false, t != nil, func() {
		if t != nil {
			a.timerAction(t.ID, "reset")
		}
	})
	if focusUI.mode == 2 {
		Label(tr(i18n.KeyUiPagesFocus83b85bc5), rx+24, ly+22, 15, s.OnSurface, true, right-48)
		count := 0
		latest := int64(0)
		if t != nil {
			count = len(t.Laps)
			if count > 0 {
				latest = t.Laps[count-1]
				if count > 1 {
					latest -= t.Laps[count-2]
				}
			}
		}
		// TODO(mygo 1.0): .Left(rx + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(right - 48) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .035)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		statBox := ui.Box().Style(style.Position(style.Absolute), style.Left(rx+24), style.Top(ly+64), style.Width(right-48), style.Height(196), style.Radius(16), style.Background(AlphaCol(s.OnSurface, .035))).IgnoreInput(true)
		if !p.HighContrast {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			statBox.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(s.OnSurface, .06)))
		}
		Label(fmt.Sprintf("%02d", count), rx+42, ly+82, 46, s.OnSurface, true, right-84)
		Label(tr(i18n.KeyUiTimerStudio33578ac6), rx+42, ly+138, 12, s.OnSurfaceVariant, false, right-84)
		// TODO(mygo 1.0): .Left(rx + 42) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(right - 84) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .08)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(rx+42), style.Top(ly+172), style.Width(right-84), style.Height(1), style.Background(AlphaCol(s.OnSurface, .08))).IgnoreInput(true)
		Label(tr(i18n.KeyUiTimerStudio772b279c), rx+42, ly+186, 12, s.OnSurfaceVariant, false, right-84)
		Label(formatTimerTime(latest/1000), rx+42, ly+210, 26, s.Primary, true, right-84)
		Button(p, tr(i18n.KeyUiTimerStudioBa7885a8), rx+24, ly+292, right-48, 44, tr(i18n.KeyUiTimerStudioBa7885a8), "add", true, t != nil && t.Running && a.Connected, func() {
			if t != nil {
				a.timerAction(t.ID, "lap")
			}
		})
		return
	}
	Label(tr(i18n.KeyUiTimerStudioAd865a19), rx+24, ly+22, 15, s.OnSurface, true, right-120)
	widgetTextAction(p, tr(i18n.KeyUiTimerStudio1e87f07d), tr(i18n.KeyUiFocusSession60C493338e), rx+right-94, ly+14, 72, a.openTimerPrefs)
	// TODO(mygo 1.0): .Left(rx + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(right - 48) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .035)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	dialBox := ui.Box().Style(style.Position(style.Absolute), style.Left(rx+24), style.Top(ly+58), style.Width(right-48), style.Height(104), style.Radius(18), style.Background(AlphaCol(s.OnSurface, .035))).IgnoreInput(true)
	if !p.HighContrast {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		dialBox.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(s.OnSurface, .06)))
	}
	display := fmt.Sprintf("%d", focusUI.minutes)
	unit := tr(i18n.KeyUiPlugins28bf227b)
	if focusUI.seconds > 0 && focusUI.seconds%60 != 0 {
		display = formatTimerTime(int64(focusUI.seconds))
		unit = tr(i18n.KeyUiTimerStudioC5bbb4b7)
	}
	CenteredText(display, rx+72, ly+68, right-144, 62, 44, s.OnSurface, true)
	CenteredText(unit, rx+72, ly+128, right-144, 22, 11.5, s.OnSurfaceVariant, false)
	IconButton(p, tr(i18n.KeyUiTimerStudio404d34d6), rx+34, ly+90, 40, 40, "arrow_back", false, focusUI.minutes > 1, func() { focusUI.minutes = max(1, focusUI.minutes-1); focusUI.seconds = 0; focusUI.selected = "" })
	IconButton(p, tr(i18n.KeyUiTimerStudioBf8d8e60), rx+right-74, ly+90, 40, 40, "add", false, focusUI.minutes < 240, func() { focusUI.minutes = min(240, focusUI.minutes+1); focusUI.seconds = 0; focusUI.selected = "" })
	cw := (right - 56) / 2
	for i, minutes := range []int{5, 15, 25, 45} {
		Chip(p, fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), minutes), rx+24+float32(i%2)*(cw+8), ly+180+float32(i/2)*48, cw, 38, fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), minutes), focusUI.minutes == minutes && focusUI.seconds == 0, func() { focusUI.minutes = minutes; focusUI.seconds = 0; focusUI.selected = "" })
	}
	detail := tr(i18n.KeyUiTimerStudioA03ebc27)
	if focusUI.mode == 0 {
		detail = fmt.Sprintf(tr(i18n.KeyUiTimerStudio94454099), focusUI.rounds, focusUI.rest/60)
	}
	// TODO(mygo 1.0): .Left(rx + 24) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(right - 48) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(AlphaCol(s.OnSurface, .04)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	summaryPill := ui.Box().Style(style.Position(style.Absolute), style.Left(rx+24), style.Top(ly+292), style.Width(right-48), style.Height(40), style.Radius(12), style.Background(AlphaCol(s.OnSurface, .04))).IgnoreInput(true)
	summaryPill.Children(func() {
		CenteredText(detail, 12, 9, right-72, 22, 12, s.OnSurfaceVariant, false)
	})
}
