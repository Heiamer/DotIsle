package ui

import (
	"dotisle/settings/themes"
	"fmt"

	crychicbtn "github.com/ELY-Open-Source/CrychicUI/button"
	crychicket "github.com/ELY-Open-Source/CrychicUI/kit"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// The overview's cards. Each takes its box, so the grid and the single-column
// view share them.

// musicCardCompact60 用于「灵动岛 · 基础」页顶部的极简单行播放状态条（78px），把视觉重心还给灵动岛配置。
func (a *App) musicCardCompact60(t *tokens60, x, y, w, h float32) {
	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()
	card60(t, x, y, w, h, themes.RadiusCard60)

	const cover float32 = 48
	cx, cy := x+14, y+(h-cover)/2
	if bmp := a.coverBitmap(); bmp != nil {
		ui.Image(bmp).Fit(ui.Cover).Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(cover), s.Height(cover), s.Radius(10))
	} else {
		ui.Box().Style(s.Position(s.Absolute), s.Left(cx), s.Top(cy), s.Width(cover), s.Height(cover), s.Radius(10),
			s.Background(AlphaCol(t.music, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60("music_note", cover/2-11, cover/2-11, 22, t.music)
		})
	}

	const controlsW float32 = 114
	tx := cx + cover + 14
	tw := max(100, x+w-14-controlsW-12-tx)
	status, islandStatus := a.musicStatus60()
	dot := t.muted
	if playing {
		dot = t.green
	}
	ui.Box().Style(s.Position(s.Absolute), s.Left(tx), s.Top(y+18), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(dot))).IgnoreInput(true)
	statusW := textWidth60(status, 11.5) + 4
	islandW := textWidth60(islandStatus, 11.5) + 4
	titleMaxW := max(60, tw-12-statusW-islandW-18)
	titleText := a.trackTitle()
	titleW := min(titleMaxW, textWidth60(titleText, 14.5)+6)
	heading60(titleText, tx+12, y+11, 14.5, t.text, titleW)
	sx := tx + 12 + titleW + 8
	label60(status, sx, y+13, 11.5, t.secondary, 500, min(statusW, max(36, tx+tw-sx)))
	ix := sx + statusW + 6
	if ix+36 < tx+tw {
		label60(islandStatus, ix, y+13, 11.5, t.muted, 400, max(36, tx+tw-ix))
	}
	sub := ""
	if hasTrack {
		sub = a.trackArtist()
		if player := stateString(a.State, "", "player"); player != "" {
			if sub != "" {
				sub += " · " + player
			} else {
				sub = player
			}
		}
	}
	if sub != "" {
		label60(sub, tx, y+34, 12, t.secondary, 400, tw)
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
	a.overviewSeekbar60(t, tx, y+h-20, tw, 14, frac, canSeek, func(f float64) { a.seekTo(f, duration) })

	playLabel, playIcon := "继续播放", "play_arrow"
	if playing {
		playLabel, playIcon = "暂停播放", "pause"
	}
	enabled := hasTrack && a.Connected
	left := x + w - 14 - controlsW
	a.mediaButton60(t, "上一首", "skip_previous", "previous", left, y+(h-32)/2, 32, false, enabled)
	a.mediaButton60(t, playLabel, playIcon, "toggle", left+38, y+(h-38)/2, 38, true, enabled)
	a.mediaButton60(t, "下一首", "skip_next", "next", left+82, y+(h-32)/2, 32, false, enabled)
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
	btn := crychicbtn.IconButton(label, mapIconToCrychicLucide(icon), func() {
		a.mediaCommand(action)
		a.requestRebuild()
	}).Key("ov-media-"+action).Style(
		look, s.Padding(0), s.BorderWidth(0), s.TextColor(Col(ink)),
		s.Cursor(s.CursorPointer), s.Hover(s.Background(hover)),
		s.Pressed(s.Scale(0.94)), poseOnlySnappy,
	)
	_ = btn
}

func (a *App) usageCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "activity", "今日用机时长", x, y, w)
	screen, _ := a.State["screenTime"].(map[string]any)
	today, known := stateFloat(screen, "todayMs")
	if !known {
		centered60("等待用机数据", x, top, w, h-46, 13, t.muted, 400)
		return
	}
	legend := func(right float32, text string, color uint32) {
		ui.Box().Style(s.Position(s.Absolute), s.Left(right-40), s.Top(y+20), s.Width(7), s.Height(7), s.Radius(2), s.Background(Col(color))).IgnoreInput(true)
		label60(text, right-28, y+15, 12, t.secondary, 400, 30)
	}
	legend(x+w-64, "活跃", t.usage())
	legend(x+w-14, "专注", t.focus)

	// 使用 CrychicUI kit.Numeric 为今日用机时长主数字提供翻牌滚轮过渡
	crychicket.Numeric(compactDuration60(today)).Style(
		s.Position(s.Absolute), s.Left(x+16), s.Top(top+12), s.Width(200),
		s.Font(UIFont), s.FontFeatures("tnum"), s.FontSize(22), s.FixedLineHeight(LineHeight(22)),
		s.FontWeight(600), s.TextColor(Col(t.text)), s.SingleLine(true),
	)
	if yesterday, ok := stateFloat(screen, "yesterdayMs"); ok && yesterday > 0 {
		word, change := "多", (today-yesterday)/yesterday*100
		if change < 0 {
			word, change = "少", -change
		}
		label60(fmt.Sprintf("比昨天%s %.0f%%", word, change), x+28+textWidth60(compactDuration60(today), 22), top+21, 12, t.muted, 400, 140)
	}
	a.usageChart60(t, x+16, top+60, w-32, h-46-60-8)
}

// usage is the chart color of active time; focus time keeps its own color.
func (t *tokens60) usage() uint32 { return t.blue }

func (a *App) statusCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "monitor", "系统与外设", x, y, w)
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
