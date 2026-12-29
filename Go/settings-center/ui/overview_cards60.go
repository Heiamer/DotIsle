package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// The overview's cards. Each takes its box, so the grid and the single-column
// view share them.

func (a *App) musicCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()

	cover := h - 32
	cx, cy := x+16, y+16
	if bmp := a.coverBitmap(); bmp != nil {
		ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(cover), s.Height(cover), s.Radius(themes.RadiusInset60))
	} else {
		ui.Box().Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(cover), s.Height(cover), s.Radius(themes.RadiusInset60),
			s.Background(AlphaCol(t.music, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60("music_note", cover/2-14, cover/2-14, 28, t.music)
		})
	}

	const controlsW float32 = 136
	tx := cx + cover + 18
	tw := max(120, x+w-16-tx)
	textW := max(100, tw-controlsW-12)
	status, islandStatus := a.musicStatus60()
	dot := t.muted
	if playing {
		dot = t.green
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(tx), s.Top(y+22), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(dot))).IgnoreInput(true)
	label60(status, tx+12, y+16, 12, t.secondary, 500, 72)
	label60(islandStatus, tx+20+textWidth60(status, 12), y+16, 12, t.muted, 400, max(40, textW-90))
	heading60(a.trackTitle(), tx, y+37, 16, t.text, textW)
	if hasTrack {
		line := a.trackArtist()
		if player := stateString(a.State, "", "player"); player != "" {
			line += " · " + player
		}
		lyric := stateString(a.lyricFrame(), stateString(a.State, "", "lyric"), "currentLine")
		if lyric != "" {
			line += " · " + lyric
		}
		label60(line, tx, y+61, 12, t.secondary, 400, textW)
	}

	position, duration := a.interpolatedPosition(), float64(0)
	if v, ok := stateFloat(a.State, "duration"); ok {
		duration = v
	} else if ms, ok := stateFloat(a.State, "durationMs"); ok {
		duration = ms / 1000
	}
	frac := 0.0
	if duration > 0 {
		frac = clamp01(position / duration)
	}
	canSeek := a.Connected && hasTrack && duration > 0 && stateBool(a.State, "canSeek")
	barY := y + h - 38
	label60(clock60(position), tx, barY+1, 12, t.muted, 400, 40)
	a.overviewSeekbar60(t, tx+40, barY, max(60, tw-80), 18, frac, canSeek, func(f float64) { a.seekTo(f, duration) })
	rightLabel60(clock60(duration), tx+tw-38, barY+1, 38, 12, t.muted, false)

	playLabel, playIcon := tr(i18n.KeyUiOverviewCards60Ed41aa6c), "play_arrow"
	if playing {
		playLabel, playIcon = tr(i18n.KeyUiDashboard00673eae), "pause"
	}
	enabled := hasTrack && a.Connected
	left := x + w - 16 - controlsW
	a.mediaButton60(t, tr(i18n.KeyWidgetMenuPrevTrack), "skip_previous", "previous", left, y+24, 36, false, enabled)
	a.mediaButton60(t, playLabel, playIcon, "toggle", left+46, y+20, 44, true, enabled)
	a.mediaButton60(t, tr(i18n.KeyWidgetMenuNextTrack), "skip_next", "next", left+100, y+24, 36, false, enabled)
}

func (a *App) mediaButton60(t *tokens60, label, icon, action string, x, y, size float32, primary, enabled bool) {
	fill, ink := s.Color(s.Transparent), t.text
	hover := hoverFill60(t)
	if primary {
		fill, ink = Col(t.blue), t.onBlue
		hover = Col(mix(t.blue, t.onBlue, .12))
	}
	if !enabled {
		ink = t.muted
		if primary {
			fill = Col(t.inset)
		}
	}
	look := s.Of(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(size), s.Height(size), s.Radius(size/2),
		s.Justify(s.Center), s.Align(s.Center), s.Background(fill))
	glyph := func() { ui.Icon(Symbol(icon)).Style(s.FontSize(18), s.TextColor(Col(ink))) }
	if !enabled {
		ui.Box().Style(look).Label(label).IgnoreInput(true).Children(glyph)
		return
	}
	btn := ui.ButtonBase().Key("ov-media-"+action).Style(look, s.Cursor(s.CursorPointer), s.Hover(s.Background(hover)),
		s.Pressed(s.Scale(0.94)), ui.Animate(&ui.Transition{Animation: ui.Snappy})).Label(label)
	btn.OnClick(func() {
		a.mediaCommand(action)
		a.requestRebuild()
	})
	btn.Children(glyph)
}

func (a *App) usageCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "activity", tr(i18n.KeyUiOverviewCards60825781db), x, y, w)
	screen, _ := a.State["screenTime"].(map[string]any)
	today, known := stateFloat(screen, "todayMs")
	if !known {
		centered60(tr(i18n.KeyUiOverviewCards60E7db4637), x, top, w, h-46, 13, t.muted, 400)
		return
	}
	legend := func(right float32, text string, color uint32) {
		ui.Box().Style(s.Position(s.Absolute), s.Left(right-40), s.Top(y+20), s.Width(7), s.Height(7), s.Radius(2), s.Background(Col(color))).IgnoreInput(true)
		label60(text, right-28, y+15, 12, t.secondary, 400, 30)
	}
	legend(x+w-64, tr(i18n.KeyUiOverviewCards608c0daf7f), t.usage())
	legend(x+w-14, tr(i18n.KeyWidgetRingsFocus), t.focus)

	heading60(compactDuration60(today), x+16, top+12, 22, t.text, 200)
	if yesterday, ok := stateFloat(screen, "yesterdayMs"); ok && yesterday > 0 {
		word, change := tr(i18n.KeyUiOverviewCards60451b1366), (today-yesterday)/yesterday*100
		if change < 0 {
			word, change = tr(i18n.KeyUiOverviewCards60Fa495b65), -change
		}
		label60(fmt.Sprintf(tr(i18n.KeyUiOverviewCards6006e91d67), word, change), x+28+textWidth60(compactDuration60(today), 22), top+21, 12, t.muted, 400, 140)
	}
	a.usageChart60(t, x+16, top+60, w-32, h-46-60-8)
}

// usage is the chart color of active time; focus time keeps its own color.
func (t *tokens60) usage() uint32 { return t.blue }

func (a *App) statusCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "monitor", tr(i18n.KeyUiOverviewCards60104c5154), x, y, w)
	// 纯正硬件、外设与环境监测（彻底移除与分类无关的喝水记录与空闲 Agent 占位行）
	kinds := []string{"system", "hardware", "device", "weather"}
	rowH := (h - 46 - 8) / float32(len(kinds))
	for i, kind := range kinds {
		rowY := top + 4 + float32(i)*rowH
		a.statusRow60(t, x, rowY, w, rowH, kind)
		if i < len(kinds)-1 {
			rule60(t, x+44, rowY+rowH, w-60)
		}
	}
}

func (a *App) quickCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "sliders", tr(i18n.KeyUiOverviewCards60B485a634), x, y, w)
	islandOn := a.islandMasterEnabled()
	notifyOn := a.settings()["NotificationsEnabled"] != false
	fullHide := a.settings()["HideIslandWhenFullscreen"] != false
	rows := [...]struct {
		title  string
		on     bool
		toggle func()
	}{
		{tr(i18n.KeyUiOverviewCards60B3156da2), islandOn, func() { a.command("toggleVisibility", nil) }},
		{tr(i18n.KeyUiOverviewCards60F8a72a94), notifyOn, func() { a.pushNative("NotificationsEnabled", !notifyOn) }},
		{tr(i18n.KeyUiOverviewCards60775c0918), fullHide, func() { a.pushNative("HideIslandWhenFullscreen", !fullHide) }},
	}
	rowH := min(float32(54), (h-46-8)/float32(len(rows)))
	for i, row := range rows {
		rowY := top + 4 + float32(i)*rowH
		if i > 0 {
			rule60(t, x+16, rowY, w-32)
		}
		label60(row.title, x+16, rowY+(rowH-18)/2, 13, t.text, 400, w-80)
		toggle60(t, x+w-52, rowY+(rowH-24)/2, row.on, row.toggle).Label(row.title)
	}
}
