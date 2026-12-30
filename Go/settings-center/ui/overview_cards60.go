package ui

import (
	"fmt"
	"math"
	"time"

	"dotisle/settings/themes"

	crychicbtn "github.com/ELY-Open-Source/CrychicUI/button"
	crychicket "github.com/ELY-Open-Source/CrychicUI/kit"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// The overview's cards. Each takes its box, so the grid and the single-column
// view share them.

func (a *App) musicCard60(t *tokens60, x, y, w, h float32) {
	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()
	card60(t, x, y, w, h, 0)
	if playing && !t.reducedMotion && !t.highContrast {
		// 正在播放时基于全局单调时钟相位绘制 360° 连续圆角锥形流光细边，
		// 彻底避免概览页播放进度每秒刷新重建树时局部计时器归零导致的顶边流光跳回闪烁。
		const beamPeriod = 4800 * time.Millisecond
		accentCol := Col(t.blue)
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
			s.Radius(themes.RadiusCard60),
		).IgnoreInput(true).Draw(func(p *ui.Painter, r ui.Rect) {
			if p.ReduceMotion() || r.W < 4 || r.H < 4 {
				return
			}
			p.AnimationFrame()
			periodNs := beamPeriod.Nanoseconds()
			nowNs := p.Now().UnixNano()
			phase := float32(((nowNs%periodNs)+periodNs)%periodNs) / float32(periodNs)
			scale := max(p.Scale(), 1)
			snap := func(v float32) float32 { return float32(math.Round(float64(v*scale))) / scale }
			width := max(snap(1.5), 1/scale)
			half := width / 2
			x0, y0, x1, y1 := snap(r.X)+half, snap(r.Y)+half, snap(r.X+r.W)-half, snap(r.Y+r.H)-half
			c := max(min(themes.RadiusCard60, r.W/2, r.H/2)-half, 0)
			k := c * (1 - 0.5523)
			line := new(ui.Path).MoveTo(x0+c, y0).LineTo(x1-c, y0).CubeTo(x1-k, y0, x1, y0+k, x1, y0+c).
				LineTo(x1, y1-c).CubeTo(x1, y1-k, x1-k, y1, x1-c, y1).
				LineTo(x0+c, y1).CubeTo(x0+k, y1, x0, y1-k, x0, y1-c).
				LineTo(x0, y0+c).CubeTo(x0, y0+k, x0+k, y0, x0+c, y0).Close()
			none := accentCol.Alpha(0)
			soft := accentCol.Alpha(0.72)
			p.StrokePathConicGradient(line, width, ui.ConicGradient{
				Angle: 360 * phase,
				Stops: []ui.GradientStop{
					{Color: none, At: 0},
					{Color: none, At: 0.78},
					{Color: soft, At: 0.94},
					{Color: none, At: 1},
				},
			})
		})
	}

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
	mediaSt := ParseMediaControlState(a.State)
	canSeek := a.Connected && hasTrack && duration > 0 && mediaSt.CanSeek
	barY := y + h - 38
	label60(clock60(position), tx, barY+1, 12, t.muted, 400, 40)
	a.overviewSeekbar60(t, tx+40, barY, max(60, tw-80), 18, frac, canSeek, func(f float64) { a.seekTo(f, duration) })
	rightLabel60(clock60(duration), tx+tw-38, barY+1, 38, 12, t.muted, false)
	if hasTrack && !mediaSt.CanSeek && mediaSt.SeekStatus != "" {
		label60(mediaSt.SeekStatus, tx, barY-16, 11, t.muted, 400, tw)
	}

	playLabel, playIcon := "继续播放", "play_arrow"
	if playing {
		playLabel, playIcon = "暂停播放", "pause"
	}
	enabled := hasTrack && a.Connected
	left := x + w - 16 - controlsW
	a.mediaButton60(t, "上一首", "skip_previous", "previous", left, y+24, 36, false, enabled)
	a.mediaButton60(t, playLabel, playIcon, "toggle", left+46, y+20, 44, true, enabled)
	a.mediaButton60(t, "下一首", "skip_next", "next", left+100, y+24, 36, false, enabled)

	// 辅助播控行：循环 / 随机 / 会话锁定 / 激活来源播放器（严格按真实能力位启禁）
	auxY := y + 68
	repeatKind := ButtonKindInset
	if mediaSt.RepeatMode != "none" {
		repeatKind = ButtonKindChipOn
	}
	Button60(t, "ov-media-repeat", left-12, auxY, 50, 22, RepeatModeLabel(mediaSt.RepeatMode), "", repeatKind, enabled && mediaSt.CanChangeRepeat, func() {
		a.mediaCommand("repeat")
	})
	shuffleKind := ButtonKindInset
	if mediaSt.ShuffleActive {
		shuffleKind = ButtonKindChipOn
	}
	Button60(t, "ov-media-shuffle", left+42, auxY, 44, 22, "随机", "", shuffleKind, enabled && mediaSt.CanChangeShuffle, func() {
		a.mediaCommand("shuffle")
	})
	lockLabel := "锁定"
	lockKind := ButtonKindInset
	if mediaSt.SessionLocked {
		lockLabel = "已锁"
		lockKind = ButtonKindChipOn
	}
	Button60(t, "ov-media-lock", left+90, auxY, 42, 22, lockLabel, "", lockKind, enabled, func() {
		a.command("media", map[string]any{"action": "setSessionLock", "locked": !mediaSt.SessionLocked})
	})
	if mediaSt.Source != "" {
		Button60(t, "ov-media-activate", tx+tw-68, y+12, 68, 22, "打开应用", "", ButtonKindInset, enabled, func() {
			a.mediaCommand("activateApp")
		})
	}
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

func (a *App) quickCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "sliders", "快捷控制", x, y, w)
	islandOn := a.islandMasterEnabled()
	notifyOn := a.settings()["NotificationsEnabled"] != false
	fullHide := a.settings()["HideIslandWhenFullscreen"] != false
	rows := [...]struct {
		title  string
		on     bool
		toggle func()
	}{
		{"灵动岛显示", islandOn, func() { a.command("toggleVisibility", nil) }},
		{"系统通知上岛", notifyOn, func() { a.pushNative("NotificationsEnabled", !notifyOn) }},
		{"全屏自动隐藏", fullHide, func() { a.pushNative("HideIslandWhenFullscreen", !fullHide) }},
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
