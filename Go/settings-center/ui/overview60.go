// B — DotIsle 1.0 overview: layered music card, live screen-time chart,
// today's todos, focus timer and the dynamic seven-column calendar.
package ui

import (
	"fmt"
	"math"
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/desktop"
	"dotisle/settings/island"
	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

// usageTracker60 accumulates real per-hour deltas from the island snapshots.
// ScreenTime itself only publishes aggregate day totals, so the control center
// derives hourly buckets from successive snapshots while it is resident. No
// synthetic distribution is invented for hours before the first snapshot.
type usageTracker60 struct {
	day       string
	seeded    bool
	lastToday float64
	lastFocus float64
	active    [24]float64
	focus     [24]float64
}

func (u *usageTracker60) observe(state map[string]any, now time.Time) {
	day := now.Format("2006-01-02")
	if u.day != day {
		u.day = day
		u.seeded = false
		u.active = [24]float64{}
		u.focus = [24]float64{}
	}
	screen, _ := state["screenTime"].(map[string]any)
	today, _ := stateFloat(screen, "todayMs")
	focusTotal := float64(0)
	if raw, ok := state["timers"].([]any); ok {
		for _, entry := range raw {
			if timer, ok := entry.(map[string]any); ok {
				if elapsed, ok := stateFloat(timer, "elapsedMs"); ok && elapsed > 0 {
					focusTotal += elapsed
				}
			}
		}
	}
	if !u.seeded {
		u.lastToday, u.lastFocus, u.seeded = today, focusTotal, true
		return
	}
	if delta := today - u.lastToday; delta > 0 && delta <= 10*60*1000 {
		u.active[now.Hour()] += delta
	}
	if delta := focusTotal - u.lastFocus; delta > 0 && delta <= 10*60*1000 {
		u.focus[now.Hour()] += delta
	}
	u.lastToday, u.lastFocus = today, focusTotal
}

func (a *App) overviewHeader60(c *ui.Context, t *tokens60, right float32) {
	const buttonW, segmentW = 86, 152
	segmented60(c, t, []string{"卡片视图", "滚动视图"}, right-buttonW-12-segmentW, 19, segmentW, 31, a.homeView60, func(i int) {
		a.homeView60 = i
		a.layout.OverviewView = [...]string{"cards", "scroll"}[i]
		a.saveCenterLayout60()
	})
	Button60(c, t, "编辑布局", right-buttonW, 21, buttonW, 27, "编辑布局", "", 1, true, func() {
		a.layoutEdit60 = true
		a.layoutDraft60 = a.visibleCards60()
	}).Radius(13.5)
}

var defaultCards60 = []string{"music", "usage", "todos", "focus", "calendar", "quick"}

func (a *App) overviewOptions60() []string {
	options := append([]string{}, defaultCards60...)
	widgetsOn := a.extensionEnabled(PageWidgets)
	for _, key := range prefs.OverviewCardIDs {
		if key != "widget:screenTime" && key != "widget:calendar" && !containsString(options, key) {
			if !widgetsOn && overviewWidgetKey(key) {
				continue
			}
			options = append(options, key)
		}
	}
	if widgetsOn {
		options = append(options, a.pluginCardIDs()...)
	}
	return options
}

func overviewLabel60(key string) string {
	switch key {
	case "music":
		return "音乐与歌词"
	case "usage":
		return "用机时长"
	case "todos":
		return "今日待办"
	case "calendar":
		return "日历与状态"
	}
	return overviewName(key)
}

func (a *App) visibleCards60() []string {
	keys := a.layout.OverviewCards
	if keys == nil {
		keys = defaultCards60
	}
	out := make([]string, 0, len(keys))
	options := a.overviewOptions60()
	for _, key := range keys {
		if containsString(options, key) && !containsString(out, key) {
			out = append(out, key)
		}
	}
	return out
}

func containsString(items []string, value string) bool {
	for _, item := range items {
		if item == value {
			return true
		}
	}
	return false
}

func (a *App) cardVisible60(key string) bool { return containsString(a.visibleCards60(), key) }

func (a *App) saveCenterLayout60() {
	if a.Data == "" {
		return
	}
	if err := prefs.SaveCenterLayout(filepath.Join(a.Data, "center-layout.json"), a.layout); err != nil {
		a.reportMappedError("布局", "布局保存", err)
	}
}

func (a *App) dismissQuickStart60() {
	a.loadCenterLayout()
	if !a.layout.QuickStartDismissed {
		a.layout.QuickStartDismissed = true
		a.saveCenterLayout60()
	}
	a.Refresh()
}

func (a *App) quickStartBanner60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	ts := textScale(c)
	compact := w/ts < 960
	h := float32(64)
	if compact {
		h = 104
	}
	if ts > 1.01 {
		h = h * (1 + (ts-1)*0.45)
	}
	fillAlpha := 0.08
	borderAlpha := 0.20
	if t.dark {
		fillAlpha = 0.16
		borderAlpha = 0.28
	}
	box := ui.Box(c.Key("overview-quick-start-banner")).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(themes.RadiusCard60).Clip().
		Background(AlphaCol(t.blue, fillAlpha))
	if t.dark || c.Preferences().HighContrast {
		box.Border(1, AlphaCol(t.blue, borderAlpha))
	}
	box.Children(func() {
		// Accent dot + title
		ui.Box(c).Absolute().Left(18).Top(22).Width(8).Height(8).Radius(4).Background(Col(t.blue)).IgnoreInput(true)
		heading60(c, "快速上手", 32, 16, 14, t.text, max(float32(60), min(float32(76)*ts, w-48)))

		// Action controls on the right
		closeX := max(float32(0), w-36)
		closeBtn := ui.ButtonBase(c.Key("quick-start-close")).Absolute().Left(closeX).Top(16).Width(26).Height(26).
			Radius(13).Label("关闭快速上手").Cursor(ui.CursorPointer)
		couiPressMotion(c, t.reducedMotion, &closeBtn, true, true, 26*26)
		if closeBtn.Hovered() {
			closeBtn.Background(AlphaCol(t.text, 0.08))
		}
		if closeBtn.Clicked() {
			a.dismissQuickStart60()
		}
		closeBtn.Children(func() { icon60(c, "close", 6, 6, 14, t.secondary).IgnoreInput(true) })

		dismissW := float32(72)
		practiceW := float32(84)
		dismissX := max(float32(0), closeX-dismissW-8)
		practiceX := max(float32(0), dismissX-practiceW-8)
		btnTop := float32(16)
		Button60(c, t, "不再提示", dismissX, btnTop, dismissW, 30, "不再提示", "", 3, true, a.dismissQuickStart60)
		Button60(c, t, "练习手势", practiceX, btnTop, practiceW, 30, "练习手势", "", 0, true, a.startGestureTutorial)

		// Three core gesture tips (click/hover expand, wheel switch, right-click hide + blue strip recovery)
		tips := []struct {
			icon string
			text string
			w    float32
		}{
			{"open_with", "点击或悬停展开胶囊", 150},
			{"shuffle", "滚轮切换多活动卡片", 150},
			{"mouse", "右键隐藏，点击顶部蓝色边条恢复", 224},
		}
		if !compact {
			tx := float32(116)
			avail := practiceX - tx - 12
			for _, tip := range tips {
				tipW := tip.w * ts
				if tx+tipW > 116+avail {
					break
				}
				icon60(c, tip.icon, tx, 24, 15, t.blue)
				label60(c, tip.text, tx+20, 22, 12.5, t.secondary, 400, max(float32(20), tipW-22))
				tx += tipW + 10
			}
		} else {
			tx := float32(18)
			rowY := float32(58)
			if ts > 1.01 {
				rowY = 58 * (1 + (ts-1)*0.35)
			}
			for _, tip := range tips {
				availTipW := w - 16 - tx
				if availTipW < 60 {
					break
				}
				tipW := min(tip.w*ts, availTipW)
				if tx+tipW > w-16 && tx > 18 {
					break
				}
				icon60(c, tip.icon, tx, rowY+2, 14, t.blue)
				label60(c, tip.text, tx+18, rowY, 12, t.secondary, 400, max(float32(20), tipW-20))
				tx += tipW + 8
			}
		}
	})
	return h
}

func overview60Columns(w, ts float32, preferred int) int {
	if ts < 1 {
		ts = 1
	}
	effW := w / ts
	cols := preferred
	if effW < 540 {
		cols = 1
	} else if effW < 860 && cols > 2 {
		cols = 2
	}
	if cols < 1 {
		cols = 1
	}
	return cols
}

func (a *App) overviewStatusBar60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	ts := textScale(c)
	settingsW := min(float32(108)*ts, max(float32(84), textWidth60("全部设置", 13*ts)+28))
	islandW := min(float32(118)*ts, max(float32(92), textWidth60("灵动岛配置", 13*ts)+28))
	themeLabel := "浅色外观"
	if a.Palette.Dark {
		themeLabel = "深色外观"
	}
	themeW := min(float32(104)*ts, max(float32(84), textWidth60(themeLabel, 13*ts)+26))
	stripLabel := "常驻小条"
	stripW := min(float32(104)*ts, max(float32(84), textWidth60(stripLabel, 13*ts)+26))
	totalBtnW := settingsW + islandW + themeW + stripW + 24

	compact := w < totalBtnW+240
	btnH := max(float32(30), LineHeight(13*ts)+10)
	h := max(float32(52), btnH+20)
	if compact {
		h = max(float32(92), LineHeight(themes.FontBodyM*ts)+btnH+36)
	}
	card60(c, t, x, y, w, h, themes.RadiusCard60)

	st := a.healthStatus60()
	dotColor := st.semanticColor(t)
	cfg := a.persistentConfigSnapshot()
	stripOn := persistentStr(cfg, "mode", "active_only") != "active_only"

	// Left: live status summary
	statusLineH := LineHeight(themes.FontBodyM * ts)
	statusY := y + (h-statusLineH)/2
	if compact {
		statusY = y + 14
	}
	dotY := statusY + max(float32(4), (statusLineH-8)/2)
	ui.Box(c).Absolute().Left(x + 20).Top(dotY).Width(8).Height(8).Radius(4).Background(Col(dotColor)).IgnoreInput(true)
	statusText := st.label
	if a.Connected && st.level == healthHealthy {
		if stripOn {
			statusText = "灵动岛运行中 · 屏幕小条已开启"
		} else {
			statusText = "灵动岛运行中 · 随时待命"
		}
	}
	statusMaxW := max(float32(80), (x+w-16-totalBtnW-12)-(x+36))
	if compact {
		statusMaxW = max(float32(120), w-52)
	}
	label60(c, statusText, x+36, statusY, themes.FontBodyM, t.text, 500, statusMaxW)

	// Right / Second row: quick toggles + direct navigation pills
	btnY := y + (h-btnH)/2
	if compact {
		btnY = y + h - btnH - 12
	}

	curRight := x + w - 16
	if curRight-settingsW >= x+16 {
		Button60(c, t, "全部设置", curRight-settingsW, btnY, settingsW, btnH, "全部设置", "", 1, true, func() {
			a.openSettings(TabRoot)
		})
		curRight -= settingsW + 8
	}
	if curRight-islandW >= x+16 {
		Button60(c, t, "灵动岛配置", curRight-islandW, btnY, islandW, btnH, "灵动岛配置", "", 1, true, func() {
			a.navigate(PageIsland60)
		})
		curRight -= islandW + 8
	}
	if curRight-themeW >= x+16 {
		Button60(c, t, "快速切换外观", curRight-themeW, btnY, themeW, btnH, themeLabel, "", 3, true, func() {
			a.toggleDark()
		})
		curRight -= themeW + 8
	}
	if curRight-stripW >= x+16 {
		kind := 3
		if stripOn {
			kind = 0
		}
		Button60(c, t, "快速开关常驻小条", curRight-stripW, btnY, stripW, btnH, stripLabel, "", kind, true, func() {
			if stripOn {
				cfg["mode"] = "active_only"
			} else {
				cfg["mode"] = "always_on"
			}
			a.commitPersistentConfig(cfg)
		})
	}
	return h
}

func (a *App) overview60Page(c *ui.Context, x, y, w float32) float32 {
	a.usage60.observe(a.State, a.now60())
	t := theme60(&a.Palette)
	ts := textScale(c)
	const gap float32 = 16
	cursor := y
	if !a.layout.QuickStartDismissed {
		cursor += a.quickStartBanner60(c, &t, x, cursor, w) + gap
	}
	visible := a.visibleCards60()
	if len(visible) == 0 {
		if a.layout.QuickStartDismissed {
			cursor += a.overviewStatusBar60(c, &t, x, cursor, w) + gap
		}
		label60(c, "没有显示的概览卡片", x, cursor+18, 14, t.secondary, 400, w)
		return cursor + 54*ts
	}
	scaleCardH := func(base float32) float32 {
		if ts <= 1.01 {
			return base
		}
		return base * (1 + (ts-1)*0.45)
	}
	if a.homeView60 == 1 {
		for _, key := range visible {
			height := float32(276)
			if key == "todos" || key == "focus" || key == "calendar" {
				height = 409
			}
			height = scaleCardH(height)
			a.overviewItem60(c, &t, key, x, cursor, w, height)
			cursor += height + gap
		}
		if a.layout.QuickStartDismissed {
			cursor += a.overviewStatusBar60(c, &t, x, cursor, w) + gap
		}
		return cursor - gap
	}
	for groupIdx, group := range []struct {
		keys    []string
		columns int
		height  float32
	}{
		{[]string{"music", "usage"}, 2, 246},
		{[]string{"todos", "focus", "calendar"}, 3, 409},
		{a.overviewOptions60()[5:], 3, 276},
	} {
		keys := make([]string, 0, len(group.keys))
		for _, key := range group.keys {
			if containsString(visible, key) {
				keys = append(keys, key)
			}
		}
		columns := overview60Columns(w, ts, group.columns)
		rowH := scaleCardH(group.height)
		for start := 0; start < len(keys); start += columns {
			end := min(start+columns, len(keys))
			count := end - start
			width := desktop.Grid{Width: w, Gap: gap, Columns: uint32(count)}.Resolve().Width
			for index, key := range keys[start:end] {
				a.overviewItem60(c, &t, key, x+float32(index)*(width+gap), cursor, width, rowH)
			}
			cursor += rowH + gap
		}
		if groupIdx == 1 && a.layout.QuickStartDismissed {
			cursor += a.overviewStatusBar60(c, &t, x, cursor, w) + gap
		}
	}
	return cursor - gap
}

func (a *App) overviewItem60(c *ui.Context, t *tokens60, key string, x, y, w, h float32) {
	ui.Box(c.Key("overview-card-" + key)).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(themes.RadiusCard60).Clip().Children(func() {
		switch key {
		case "music":
			a.musicCard60(c, t, 0, 0, w, h)
		case "usage":
			a.usageCard60(c, t, 0, 0, w, h)
		case "todos":
			a.todosCard60(c, t, 0, 0, w, h)
		case "focus":
			a.focusCard60(c, t, 0, 0, w, h)
		case "calendar":
			card60(c, t, 0, 0, w, h, themes.RadiusCard60)
			a.calendarBody60(c, t, 0, 0, w, 236)
			statusY := h - 164
			ui.Box(c).Absolute().Left(20).Top(statusY).Width(w - 40).Height(144).Radius(14).Background(Col(t.inset)).IgnoreInput(true)
			a.statusBody60(c, t, 20, statusY, w-40, 144)
		default:
			a.renderOverviewCard(c, overviewRect{key, 0, 0, w, h})
		}
	})
}

// ---------------------------------------------------------------------------
// Music

func (a *App) musicCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 16)
	compact := w < 360
	cover := float32(152)
	coverX, coverY := x+20, y+(h-cover)/2
	coverRadius := float32(16)
	rightX, rightW := x+190, w-210
	bodyX, bodyW := rightX, rightW
	if compact {
		cover = 72
		coverX, coverY = x+16, y+16
		coverRadius = 12
		rightX, rightW = x+100, max(float32(80), w-116)
		bodyX, bodyW = x+16, max(float32(120), w-32)
	}
	if bmp := a.coverBitmap(); bmp != nil {
		ui.Image(c, bmp).Absolute().Left(coverX).Top(coverY).Width(cover).Height(cover).Fit(ui.Cover).Radius(coverRadius)
	} else {
		// P0-4：无封面时采用内嵌槽底色与居中音符图标（text.tertiary）
		iconSz := float32(28)
		if compact {
			iconSz = 22
		}
		box := ui.Box(c).Absolute().Left(coverX).Top(coverY).Width(cover).Height(cover).Radius(coverRadius).
			Background(Col(t.inset))
		box.Children(func() {
			icon60(c, "music_note", (cover-iconSz)/2, (cover-iconSz)/2, iconSz, t.muted)
		})
	}

	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()
	status, pillText := a.musicStatus60()
	statusInk := t.secondary
	if a.ConnErr != "" {
		statusInk = t.red
	} else if !hasTrack {
		statusInk = t.muted
	}
	dot := t.muted
	if a.ConnErr != "" {
		dot = t.red
	} else if playing && hasTrack {
		dot = t.green
	}
	// §6.1 删除右上黑色胶囊，改用纯文字（sem.health 圆点 + 12 secondary “● 岛上播放中”）
	statusY := y + 20
	if compact {
		statusY = y + 16
	}
	pillTw := textWidth60(pillText, 12) + 4
	if rightW >= pillTw+74 {
		statusW := max(float32(48), rightW-pillTw-18)
		label60(c, status, rightX, statusY, 12, statusInk, 400, statusW)
		dotX := rightX + rightW - pillTw - 12
		ui.Box(c).Absolute().Left(dotX).Top(statusY + 6).Width(6).Height(6).Radius(3).Background(Col(dot)).IgnoreInput(true)
		rightLabel60(c, pillText, rightX+rightW-pillTw, statusY, pillTw, 12, t.secondary, false)
	} else {
		label60(c, status, rightX, statusY, 12, statusInk, 400, rightW)
	}

	if compact {
		heading60(c, a.trackTitle(), rightX, y+38, 17, t.text, rightW)
	} else {
		heading60(c, a.trackTitle(), rightX, y+44, 20, t.text, rightW)
	}
	artist := a.trackArtist()
	if player := stateString(a.State, "", "player"); player != "" && a.hasTrack() {
		artist += " · " + player
	}
	if compact {
		label60(c, artist, rightX, y+67, 12, t.secondary, 400, rightW)
	} else {
		label60(c, artist, rightX, y+75, 13, t.secondary, 400, rightW)
	}

	line := stateString(a.lyricFrame(), "歌词会在歌曲播放后自动匹配", "currentLine")
	translation := stateString(a.lyricFrame(), "", "currentTranslation")
	if compact {
		label60(c, line, bodyX, y+96, 13, t.text, 500, bodyW)
		if translation != "" {
			label60(c, translation, bodyX, y+118, 12, t.secondary, 400, bodyW)
		}
	} else {
		label60(c, line, bodyX, y+100, 13, t.text, 500, bodyW)
		if translation != "" {
			label60(c, translation, bodyX, y+121, 13, t.secondary, 400, bodyW)
		}
	}

	position, duration := a.interpolatedPosition(), float64(0)
	if v, ok := stateFloat(a.State, "duration"); ok {
		duration = v
	}
	fraction := 0.0
	if duration > 0 {
		fraction = clamp01(position / duration)
	}
	canSeek := a.Connected && hasTrack && duration > 0 && stateBool(a.State, "canSeek")
	timeInk := t.secondary
	if !a.Connected {
		timeInk = t.muted
	}
	const timeW float32 = 40
	label60(c, clock60(position), bodyX, y+148, 12, timeInk, 400, timeW)
	rightLabel60(c, clock60(duration), bodyX+bodyW-timeW, y+148, timeW, 12, timeInk, false)
	if seekW := bodyW - timeW*2 - 4; seekW > 16 {
		a.overviewSeekbar60(c, t, bodyX+timeW+2, y+147, seekW, 20, fraction, canSeek, func(f float64) {
			a.seekTo(f, duration)
		})
	}

	transportEnabled := a.Connected && hasTrack
	toggleLabel := "继续播放"
	if playing {
		toggleLabel = "暂停播放"
	}
	controls := []struct {
		slot    int
		label   string
		enabled bool
		action  func()
	}{
		{1, "上一首", transportEnabled, func() { a.mediaCommand("previous") }},
		{2, toggleLabel, transportEnabled, func() { a.mediaCommand("toggle") }},
		{3, "下一首", transportEnabled, func() { a.mediaCommand("next") }},
	}
	// §6.1 三控键（24px）居中内容区，窄卡下预留右侧“展开到岛”按钮空间避免重叠
	groupW := float32(len(controls)*36 + (len(controls)-1)*18)
	controlsAvailW := bodyW
	if compact {
		controlsAvailW = max(groupW, bodyW-40)
	}
	startX := bodyX + max(float32(0), (controlsAvailW-groupW)/2)
	for i, control := range controls {
		bx := startX + float32(i)*54
		ink := t.text
		if !control.enabled {
			ink = mix(t.muted, t.surface, .32)
		}
		if control.enabled {
			btn := ui.ButtonBase(c).Absolute().Left(bx).Top(y + 178).Width(36).Height(36).Radius(18).Label(control.label).Cursor(ui.CursorPointer)
			if btn.Hovered() {
				btn.Background(Col(t.hover))
			}
			if btn.Clicked() && control.action != nil {
				control.action()
			}
			btn.Children(func() { drawMusicControl60(c, control.slot, ink, playing) })
		} else {
			box := ui.Box(c).Absolute().Left(bx).Top(y + 178).Width(36).Height(36).Radius(18).Label(control.label).IgnoreInput(true)
			if control.slot == 2 {
				box.Background(AlphaCol(t.muted, .14))
			}
			box.Children(func() { drawMusicControl60(c, control.slot, ink, playing) })
		}
	}
	// 右下角改为可点击“展开到岛”图标按钮（带 tooltip）
	expandBtn := ui.ButtonBase(c).Absolute().Left(bodyX + bodyW - 32).Top(y + 180).Width(32).Height(32).Radius(8).
		Label("展开到岛")
	expandInk := t.secondary
	if a.Connected {
		expandBtn.Cursor(ui.CursorPointer)
		if expandBtn.Hovered() {
			expandBtn.Background(Col(t.hover))
			expandInk = t.text
		}
		if expandBtn.Clicked() {
			a.command("toggleVisibility", nil)
		}
	} else {
		expandBtn.Disabled(true).DimDisabled(false).Cursor(ui.CursorDefault)
		expandInk = mix(t.muted, t.surface, .32)
	}
	expandBtn.Children(func() {
		ui.Box(c).Absolute().Left(6).Top(6).Width(20).Height(20).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			var p ui.Path
			// 右上外展方框 + 对角展开箭头
			p.MoveTo(r.X+11, r.Y+4)
			p.LineTo(r.X+16, r.Y+4)
			p.LineTo(r.X+16, r.Y+9)
			p.MoveTo(r.X+16, r.Y+4)
			p.LineTo(r.X+10.5, r.Y+9.5)
			p.MoveTo(r.X+9, r.Y+16)
			p.LineTo(r.X+4, r.Y+16)
			p.LineTo(r.X+4, r.Y+11)
			p.MoveTo(r.X+4, r.Y+16)
			p.LineTo(r.X+9.5, r.Y+10.5)
			pc.StrokePath(&p, 1.5, Col(expandInk))
		})
	})
	if a.Connected && expandBtn.Hovered() {
		tipW := float32(72)
		ui.Box(c).Absolute().Left(bodyX + bodyW - tipW).Top(y + 148).Width(tipW).Height(24).Radius(6).
			Background(Col(t.control)).IgnoreInput(true)
		centered60(c, "展开到岛", bodyX+bodyW-tipW, y+148, tipW, 24, 12, t.text, 500).IgnoreInput(true)
	}
}

func (a *App) musicStatus60() (string, string) {
	if a.ConnErr != "" {
		return "连接异常 · " + a.ConnErr, "岛上未连接"
	}
	if !a.hasTrack() {
		return "等待播放器", "岛上无歌曲"
	}
	if a.playing() {
		return "正在播放", "岛上播放中"
	}
	return "已暂停", "岛上已暂停"
}

// overviewSeekbar60 uses the shared slider gesture (click, drag preview and one
// release commit) while preserving the B card's 4 DIP rail geometry. Disabled
// bars fall back to a plain box with no input and no pointer affordance.
func (a *App) overviewSeekbar60(c *ui.Context, t *tokens60, x, y, w, h float32, fraction float64, enabled bool, onCommit func(float64)) {
	control := sliderControl(c, &a.Palette, "概览播放进度", x, y, w, h, fraction, enabled, onCommit,
		func(c *ui.Context, _ *Palette, w, h float32, frac float64, enabled, _ bool) {
			railX, railW := float32(4), w-8
			railY := (h - 4) / 2
			var track, fill ui.Color
			if enabled {
				track, fill = Col(t.inset), Col(t.blue)
			} else {
				track, fill = AlphaCol(t.muted, .22), AlphaCol(t.muted, .40)
			}
			ui.Box(c).Absolute().Left(railX).Top(railY).Width(railW).Height(4).Radius(2).Background(track).IgnoreInput(true)
			if frac > 0 {
				ui.Box(c).Absolute().Left(railX).Top(railY).Width(railW * float32(clamp01(frac))).Height(4).Radius(2).Background(fill).IgnoreInput(true)
			}
			if enabled {
				knob := ui.Box(c).Absolute().Left(railX + float32(clamp01(frac))*(railW-10)).Top((h - 10) / 2).
					Width(10).Height(10).Radius(5).Background(Col(0xFFFFFF)).NoShadow().IgnoreInput(true)
				knob.Border(1.5, Col(t.blue))
			}
		})
	if enabled {
		control.Cursor(ui.CursorPointer)
	} else {
		// Disabled seek: no pointer affordance and no hit-test interception.
		control.IgnoreInput(true)
		control.Cursor(ui.CursorDefault)
	}
}

// drawMusicControl60 paints the four fixed 34 DIP control slots. Previous and
// next use the reference's double-triangle geometry; the heart is an outline
// because the native pipe exposes no favorite command.
func drawMusicControl60(c *ui.Context, index int, ink uint32, playing bool) {
	ui.Box(c).Absolute().Left(0).Top(0).Width(36).Height(36).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
		cx, cy := r.X+r.W/2, r.Y+r.H/2
		switch index {
		case 0:
			var heart ui.Path
			heart.MoveTo(cx, cy+8)
			heart.CubeTo(cx-10, cy+1, cx-10, cy-8, cx-4, cy-8)
			heart.CubeTo(cx-1.5, cy-8, cx, cy-6, cx, cy-4.5)
			heart.CubeTo(cx, cy-6, cx+1.5, cy-8, cx+4, cy-8)
			heart.CubeTo(cx+10, cy-8, cx+10, cy+1, cx, cy+8)
			heart.Close()
			pc.StrokePath(&heart, 1.5, Col(ink))
		case 1:
			var first, second ui.Path
			first.MoveTo(cx-10, cy)
			first.LineTo(cx-2, cy-8)
			first.LineTo(cx-2, cy+8)
			first.Close()
			second.MoveTo(cx-0.5, cy)
			second.LineTo(cx+8, cy-8)
			second.LineTo(cx+8, cy+8)
			second.Close()
			pc.FillPath(&first, Col(ink))
			pc.FillPath(&second, Col(ink))
		case 2:
			if playing {
				pc.Fill(ui.Rect{X: cx - 7.5, Y: cy - 8.5, W: 5, H: 17}, Col(ink), 2.5)
				pc.Fill(ui.Rect{X: cx + 2.5, Y: cy - 8.5, W: 5, H: 17}, Col(ink), 2.5)
			} else {
				var tri ui.Path
				tri.MoveTo(cx-6.5, cy-9)
				tri.LineTo(cx+8.5, cy)
				tri.LineTo(cx-6.5, cy+9)
				tri.Close()
				pc.FillPath(&tri, Col(ink))
			}
		case 3:
			var first, second ui.Path
			first.MoveTo(cx+10, cy)
			first.LineTo(cx+2, cy-8)
			first.LineTo(cx+2, cy+8)
			first.Close()
			second.MoveTo(cx+0.5, cy)
			second.LineTo(cx-8, cy-8)
			second.LineTo(cx-8, cy+8)
			second.Close()
			pc.FillPath(&first, Col(ink))
			pc.FillPath(&second, Col(ink))
		}
	})
}

func clock60(seconds float64) string {
	if seconds < 0 || math.IsNaN(seconds) {
		return "0:00"
	}
	total := int(seconds)
	if total >= 3600 {
		return fmt.Sprintf("%d:%02d:%02d", total/3600, (total/60)%60, total%60)
	}
	return fmt.Sprintf("%d:%02d", total/60, total%60)
}

// ---------------------------------------------------------------------------
// Usage

func (a *App) usageCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 16)
	screen, _ := a.State["screenTime"].(map[string]any)
	today, known := stateFloat(screen, "todayMs")
	todayText := "正在连接"
	if known {
		todayText = compactDuration60(today)
	}
	innerW := max(float32(120), w-40)
	metricW := min(float32(156), max(float32(84), innerW*0.42))
	titleW := max(float32(60), innerW-metricW-10)
	heading60(c, "今日用机时长", x+20, y+14, 15, t.text, titleW)
	rightLabel60(c, todayText, x+w-20-metricW, y+14, metricW, 18, t.text, true)

	// 副标题与图例置于标题和大数字下方（DirectWrite 18pt 实测高 ~26 DIP），留足垂直与水平间距
	legendY := y + 44
	subW := min(float32(220), max(float32(48), w-152))
	label60(c, "00:00 至 23:00 活跃与专注分布", x+20, legendY, 12, t.secondary, 400, subW)
	ui.Box(c).Absolute().Left(x + w - 122).Top(legendY + 5).Width(6).Height(6).Radius(3).
		Background(Col(t.green)).IgnoreInput(true)
	label60(c, "活跃", x+w-112, legendY, 12, t.secondary, 400, 36)
	ui.Box(c).Absolute().Left(x + w - 70).Top(legendY + 5).Width(6).Height(6).Radius(3).
		Background(Col(t.blue)).IgnoreInput(true)
	label60(c, "专注", x+w-60, legendY, 12, t.secondary, 400, 40)

	if !known {
		label60(c, "等待用机数据", x+20, y+88, 13, t.muted, 400, w-40)
	} else {
		a.usageChart60(c, t, x+20, y+68, w-40, 96)
	}

	tileY := y + h - 58
	tileW := desktop.Grid{Width: w, Left: 20, Right: 20, Gap: 12, Columns: 2}.Resolve().Width
	for i := 0; i < 2; i++ {
		ui.Box(c).Absolute().Left(x + 20 + float32(i)*(tileW+12)).Top(tileY).Width(tileW).Height(42).Radius(10).
			Background(Col(t.inset)).IgnoreInput(true)
	}
	tilePad := float32(12)
	if tileW < 150 {
		tilePad = 8
	}
	tileInner := max(float32(40), tileW-tilePad*2)
	tileValW := min(float32(82), max(float32(44), tileInner*0.52))
	tileLblW := max(float32(30), tileInner-tileValW-4)

	tile0X := x + 20
	label60(c, "深度专注", tile0X+tilePad, tileY+13, 12, t.secondary, 400, tileLblW)
	focusMs := a.focusToday60()
	rightLabel60(c, compactDuration60(focusMs), tile0X+tileW-tilePad-tileValW, tileY+11, tileValW, 15, t.text, true)

	tile1X := x + 20 + tileW + 12
	label60(c, "较昨日", tile1X+tilePad, tileY+13, 12, t.secondary, 400, tileLblW)
	compare := "暂无对比"
	color := t.muted
	if yesterday, ok := stateFloat(screen, "yesterdayMs"); ok && yesterday > 0 {
		change := (today - yesterday) / yesterday * 100
		if change >= 0 {
			compare = fmt.Sprintf("+%.0f%%", change)
			color = t.green
		} else {
			compare = fmt.Sprintf("%.0f%%", change)
			color = t.red
		}
	}
	rightLabel60(c, compare, tile1X+tileW-tilePad-tileValW, tileY+11, tileValW, 15, color, true)
}

func (a *App) usageChart60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	active, focus := a.hourlyUsage60()
	maxMs := float64(60 * 60 * 1000)
	for i := 0; i < 24; i++ {
		if v := active[i] + focus[i]; v > maxMs {
			maxMs = v
		}
	}
	plotX, plotY, plotW, plotH := x+49, y+6, w-53, h-24
	for _, frac := range []float32{.33, .66, 1} {
		gridY := plotY + plotH*(1-frac)
		grid := ui.Box(c).Absolute().Left(plotX).Top(gridY).Width(plotW).Height(1).IgnoreInput(true)
		grid.Draw(func(pc *ui.Painter, r ui.Rect) {
			var line ui.Path
			line.MoveTo(r.X, r.Y+.5)
			line.LineTo(r.X+r.W, r.Y+.5)
			line.Dash(0, 3, 4)
			pc.StrokePath(&line, 1, AlphaCol(t.text, .08))
		})
	}
	topLabel := fmt.Sprintf("%.0f分钟", maxMs/60000)
	midLabel := fmt.Sprintf("%.0f分钟", maxMs/120000)
	for _, label := range []struct {
		text string
		frac float32
	}{{topLabel, 1}, {midLabel, .5}, {"0分钟", 0}} {
		label60(c, label.text, x, plotY+plotH*(1-label.frac)-8, 12, t.muted, 400, 46)
	}
	// B uses the activity and focus colors on the same measured hourly scale.
	barW := float32(8)
	barGap := (plotW - barW*24) / 23
	if barGap < 2 {
		barW = max(float32(3), (plotW-46)/24)
		barGap = (plotW - barW*24) / 23
	}
	for i := 0; i < 24; i++ {
		bx := plotX + float32(i)*(barW+barGap)
		total := active[i] + focus[i]
		if total <= 0 {
			continue
		}
		barH := float32(total/maxMs) * plotH
		if barH < 3 {
			barH = 3
		}
		if barH > plotH {
			barH = plotH
		}
		ui.Box(c).Absolute().Left(bx).Top(plotY + plotH - barH).Width(barW).Height(barH).Radius(3).
			Background(Col(t.green)).IgnoreInput(true)
		if focus[i] > 0 {
			focusH := float32(focus[i]/maxMs) * plotH
			if focusH < 3 {
				focusH = 3
			}
			if focusH > barH {
				focusH = barH
			}
			ui.Box(c).Absolute().Left(bx).Top(plotY + plotH - focusH).Width(barW).Height(focusH).Radius(3).
				Background(Col(t.blue)).IgnoreInput(true)
		}
	}
	labels := []struct {
		hour int
		text string
	}{{0, "00:00"}, {6, "06:00"}, {12, "12:00"}, {18, "18:00"}, {23, "23:00"}}
	now := a.now60()
	nearest := labels[0]
	best := 24
	for _, mark := range labels {
		dist := mark.hour - now.Hour()
		if dist < 0 {
			dist = -dist
		}
		if dist < best {
			best, nearest = dist, mark
		}
	}
	for _, mark := range labels {
		lx := plotX + float32(mark.hour)*(barW+barGap) - 10
		if mark.hour == 23 {
			lx = plotX + plotW - 38
		} else if mark.hour == 0 {
			lx = plotX - 2
		}
		ink, weight := t.muted, 400
		if mark.hour == nearest.hour {
			ink, weight = t.blue, 500
		}
		label60(c, mark.text, lx, plotY+plotH+4, 12, ink, weight, 46)
	}
}

func (a *App) hourlyUsage60() ([24]float64, [24]float64) {
	active, focus := a.usage60.active, a.usage60.focus
	screen, _ := a.State["screenTime"].(map[string]any)
	read := func(key string, dst *[24]float64) bool {
		raw, ok := screen[key].([]any)
		if !ok {
			return false
		}
		for i := 0; i < 24 && i < len(raw); i++ {
			if v, ok := raw[i].(float64); ok {
				dst[i] = v
			}
		}
		return true
	}
	read("hourlyActive", &active)
	read("hourlyFocus", &focus)
	return active, focus
}

func (a *App) focusToday60() float64 {
	stats, ok := a.State["focusStats"].(map[string]any)
	if !ok {
		root, _ := a.State["widgetData"].(map[string]any)
		stats, _ = root["focusStats"].(map[string]any)
	}
	if ms, ok := stateFloat(stats, "todayMs"); ok {
		return ms
	}
	sum := float64(0)
	for _, v := range a.usage60.focus {
		sum += v
	}
	return sum
}

func compactDuration60(ms float64) string {
	if ms <= 0 {
		return "0 分钟"
	}
	if ms < 60000 {
		return "不到 1 分钟"
	}
	minutes := int(math.Round(ms / 60000))
	if minutes >= 60 {
		if minutes%60 == 0 {
			return fmt.Sprintf("%d 小时", minutes/60)
		}
		return fmt.Sprintf("%d 小时 %d 分", minutes/60, minutes%60)
	}
	return fmt.Sprintf("%d 分钟", minutes)
}

// ---------------------------------------------------------------------------
// Todos

func (a *App) todayTodos60() []goTodo {
	date, _ := a.todoNow()
	items := []goTodo{}
	for _, todo := range a.todoItems() {
		if todo.Daily || todo.Date == date {
			items = append(items, todo)
		}
	}
	// The native store order is the user's manual order; keep it so completed
	// items do not jump rows when their state changes.
	return items
}

func (a *App) focusTask60() (goTodo, bool) {
	date, _ := a.todoNow()
	items := a.todayTodos60()
	if timer, ok := a.currentGoTimer60(); ok && timer.TodoID != "" {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			return linked, true
		}
	}
	if a.focusTaskID60 != "" {
		for _, todo := range items {
			if todo.ID == a.focusTaskID60 {
				return todo, true
			}
		}
	}
	for _, todo := range items {
		if !todoDone(todo, date) {
			return todo, true
		}
	}
	return goTodo{}, false
}

func (a *App) todosCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 16)
	date, _ := a.todoNow()
	items := a.todayTodos60()
	total, done := len(items), 0
	for _, todo := range items {
		if todoDone(todo, date) {
			done++
		}
	}
	heading60(c, "今日待办", x+20, y+16, 15, t.text, 140)
	Button60(c, t, "全部", x+w-72, y+12, 56, 28, "全部 ›", "", 2, true, func() {
		a.todoFilter60 = 0
		a.navigate(PageFocus60)
	})
	label60(c, fmt.Sprintf("%d / %d", done, total), x+20, y+44, 13, t.secondary, 400, 120)
	frac := 0.0
	if total > 0 {
		frac = float64(done) / float64(total)
	}
	progressBar60(c, t, x+20, y+68, w-40, 4, frac, t.blue, t.inset)

	listY := y + 84
	rowH := float32(44)
	inputY := y + h - 56
	maxRows := int((inputY - listY - 8) / rowH)
	if maxRows < 1 {
		maxRows = 1
	}
	if total == 0 {
		label60(c, "今天还没有待办", x+20, listY+16, 13, t.text, 600, w-40)
		label60(c, "在下方写下一件要做的事。", x+20, listY+40, 12, t.secondary, 400, w-40)
	} else {
		for i, todo := range items {
			if i >= maxRows {
				break
			}
			a.todoRow60(c, t, todo, x+12, listY+float32(i)*rowH, w-24, rowH, date)
		}
	}
	field := ui.Box(c).Absolute().Left(x + 16).Top(inputY).Width(w - 32).Height(40).Radius(10).Background(Col(t.inset))
	field.Children(func() {
		icon60(c, "plus", 12, 12, 16, t.blue)
		input := MinHitTarget(ui.TextInputBase(c, &a.overviewTodoDraft).Absolute().Left(34).Top(0).Width(w-76).Height(40).FixedLineHeight(18).
			Font(UIFont).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).
			Placeholder("添加待办，回车同步到岛").Label("添加今日待办"))
		if input.Submitted() {
			a.sendQuickTodo60()
		}
	})
}

func (a *App) todoRow60(c *ui.Context, t *tokens60, todo goTodo, x, y, w, h float32, date string) {
	done := todoDone(todo, date)
	selected := a.focusTaskID60 == todo.ID
	if !selected && a.focusTaskID60 == "" {
		if focus, ok := a.focusTask60(); ok && focus.ID == todo.ID {
			selected = true
		}
	}
	row := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(10).Label("选择待办：" + todo.Title).Cursor(ui.CursorPointer)
	if selected {
		row.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha))
	} else if row.Hovered() {
		row.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	if row.Clicked() {
		a.focusTaskID60 = todo.ID
	}
	row.Children(func() {
		hitX, hitY, hitW, hitH, padX, padY := MinHitBounds(10, (h-16)/2, 16, 16)
		check := MinHitTarget(ui.ButtonBase(c).Absolute().Left(hitX).Top(hitY).Width(hitW).Height(hitH).Radius(hitH / 2).
			Label("完成：" + todo.Title).Cursor(ui.CursorPointer))
		if check.Clicked() {
			a.command("todoComplete", map[string]any{"id": todo.ID, "completed": !done})
		}
		check.Children(func() {
			ui.Box(c).Absolute().Left(padX).Top(padY).Width(16).Height(16).IgnoreInput(true).Children(func() {
				switch {
				case done:
					ui.Box(c).Absolute().Left(0).Top(0).Width(16).Height(16).Radius(8).Background(Col(t.blue)).IgnoreInput(true)
					icon60(c, "check", 2, 2, 12, 0xFFFFFF)
				case selected:
					ui.Box(c).Absolute().Left(0).Top(0).Width(16).Height(16).Radius(8).Border(1.8, Col(t.focus)).IgnoreInput(true)
					ui.Box(c).Absolute().Left(5).Top(5).Width(6).Height(6).Radius(3).Background(Col(t.focus)).IgnoreInput(true)
				default:
					ui.Box(c).Absolute().Left(0).Top(0).Width(16).Height(16).Radius(8).Border(1.5, AlphaCol(t.muted, .55)).IgnoreInput(true)
				}
			})
		})
		title := todo.Title
		if done {
			title = strikeTitle(title)
		}
		titleColor := t.text
		weight := 400
		if done {
			titleColor = t.muted
		} else if selected {
			weight = 500
		}
		label60(c, title, 34, (h-18)/2, 13, titleColor, weight, w-96)
		right := todo.Time
		if right == "" {
			right = "今日"
		}
		ink := t.muted
		bold := false
		if selected && !done {
			if timer, ok := a.currentGoTimer60(); ok && (timer.TodoID == todo.ID || timer.TodoID == "") {
				if timer.Running {
					right = "计时中"
				} else {
					right = "已暂停"
				}
			} else {
				right = "当前任务"
			}
			ink, bold = t.focus, true
		}
		rightLabel60(c, right, w-58, (h-16)/2, 48, 12, ink, bold)
	})
}

func strikeTitle(text string) string {
	// MyGo text has no strike-through style; the muted ink and check mark carry
	// the completed state without inventing characters around the title.
	return text
}

func (a *App) sendQuickTodo60() {
	title := strings.TrimSpace(a.overviewTodoDraft)
	if title == "" {
		return
	}
	date, _ := a.todoNow()
	payload := map[string]any{"id": "", "title": title, "date": date, "time": "", "content": "", "daily": false, "color": "#0088FF"}
	a.overviewTodoDraft = ""
	a.startAsync(func() {
		reply, err := island.Request("todoSave", payload)
		a.applyAsync(func() {
			a.applyCommandReply("todoSave", reply, err)
			a.Refresh()
		})
	})
}

// ---------------------------------------------------------------------------
// Focus timer

func (a *App) focusCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 16)
	heading60(c, "专注计时", x+20, y+16, 15, t.text, 120)
	task, hasTask := a.focusTask60()
	timer, hasTimer := a.currentGoTimer60()
	if hasTimer {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			task, hasTask = linked, true
		} else if timer.Name != "" {
			task.Title, hasTask = timer.Name, true
		}
	}
	taskTitle := "选择一件待办，开始专注"
	if hasTask {
		taskTitle = task.Title
	}
	label60(c, taskTitle, x+20, y+38, 12, t.secondary, 400, w-40)

	remaining, total := fmt.Sprintf("%02d:00", deckMinutes), fmt.Sprintf("番茄钟 · %d 分钟", deckMinutes)
	fraction := 0.0
	if hasTimer {
		remaining = timer.clock()
		fraction = timer.progress()
		mins := max(1, int(math.Round(float64(timer.Duration)/60)))
		switch timer.Mode {
		case "pomodoro":
			total = fmt.Sprintf("番茄钟 · %d 分钟", mins)
		case "workflow":
			total = "流程专注"
		case "stopwatch":
			total = "正向计时"
		default:
			total = fmt.Sprintf("倒计时 · %d 分钟", mins)
		}
	}
	dialSize := min(float32(134), w-40)
	dialX := x + (w-dialSize)/2
	dialY := y + 92
	a.dial60(c, t, dialX, dialY, dialSize, fraction, remaining, total)

	presetY := y + 270
	segmented60(c, t, []string{"15 分", "25 分", "45 分"}, x+18, presetY, w-36, 32, map[int]int{15: 0, 25: 1, 45: 2}[deckMinutes], func(i int) {
		deckMinutes = []int{15, 25, 45}[i]
	})
	if a.extensionEnabled(PageHydration60) {
		switchRow60(c, t, "结束后提醒喝水", x+20, y+310, w-40, true, func() {
			if a.Connected {
				a.command("reminderPluginConfigure", map[string]any{"id": "hydration", "enabled": false})
			}
		})
	}

	actionY := y + h - 56
	label, action := "开始专注", "start"
	if hasTimer {
		action = timer.primaryAction()
		switch action {
		case "pause":
			label = "暂停专注"
		case "resume":
			label = "继续专注"
		case "next":
			label = "下一阶段"
		case "restart":
			label = "重新开始"
		}
	}
	Button60(c, t, label, x+18, actionY, w-36, 40, label, "", 0, true, func() {
		if !hasTimer {
			payload := map[string]any{"mode": "pomodoro", "duration": deckMinutes * 60, "focus": deckMinutes * 60, "rest": 300, "rounds": 1}
			if hasTask {
				payload["name"] = task.Title
				payload["todoId"] = task.ID
			}
			a.sendTimerCreate(payload)
			return
		}
		if action == "start" {
			return
		}
		a.timerAction(timer.ID, action)
	}).Radius(20)
}

func (a *App) todoByID60(id string) (goTodo, bool) {
	if id == "" {
		return goTodo{}, false
	}
	for _, todo := range a.todoItems() {
		if todo.ID == id {
			return todo, true
		}
	}
	return goTodo{}, false
}

func (a *App) dial60(c *ui.Context, t *tokens60, x, y, size float32, fraction float64, value, subtitle string) {
	a.focusRing60(c, t, x, y, size, fraction)
	centeredWeight60(c, value, x, y+size/2-30, size, 42, 34, t.text, 600)
	centered60(c, subtitle, x, y+size/2+20, size, 20, 12, t.secondary, 400)
}

// ---------------------------------------------------------------------------
// Calendar and live status

func (a *App) calendarBody60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	now := a.now60()
	viewMonth := time.Date(now.Year(), now.Month(), 1, 0, 0, 0, 0, now.Location()).AddDate(0, a.calendarMonthOffset60, 0)
	monthLabel := fmt.Sprintf("%d 年 %d 月", viewMonth.Year(), int(viewMonth.Month()))
	heading60(c, monthLabel, x+20, y+16, 15, t.text, w-120)
	if a.calendarMonthOffset60 != 0 {
		Button60(c, t, "回到今天", x+w-84, y+12, 68, 28, "回到今天", "", 2, true, func() {
			a.calendarMonthOffset60 = 0
		})
	}

	names := [...]string{"日", "一", "二", "三", "四", "五", "六"}
	cellW := (w - 32) / 7
	for i, name := range names {
		centered60(c, name, x+16+float32(i)*cellW, y+44, cellW, 18, 12, t.muted, 400)
	}
	first := viewMonth
	offset := int(first.Weekday())
	days := time.Date(viewMonth.Year(), viewMonth.Month()+1, 0, 0, 0, 0, 0, viewMonth.Location()).Day()
	weeks := (offset + days + 6) / 7
	rowH := float32(28)
	if weeks >= 6 {
		rowH = 25
	}
	gridY := y + 66
	for day := 1; day <= days; day++ {
		index := offset + day - 1
		row, col := index/7, index%7
		cx := x + 16 + float32(col)*cellW
		cy := gridY + float32(row)*rowH
		today := a.calendarMonthOffset60 == 0 && day == now.Day()
		if today {
			ui.Box(c).Absolute().Left(cx + cellW/2 - 12).Top(cy + (rowH-24)/2).Width(24).Height(24).Radius(12).Background(Col(t.blue)).IgnoreInput(true)
		}
		ink, weight := t.text, 400
		if today {
			ink, weight = 0xFFFFFF, 600
		}
		centered60(c, fmt.Sprintf("%d", day), cx, cy, cellW, rowH, 13, ink, weight)
	}
}

func (a *App) statusBody60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	kinds := []string{"system", "weather", "device"}
	if a.extensionEnabled(PageHydration60) {
		kinds = append(kinds, "water")
	}
	padY := (h - float32(len(kinds))*44) / 2
	if padY < 6 {
		padY = 6
	}
	rowH := (h - padY*2) / float32(len(kinds))
	for i, kind := range kinds {
		if i > 0 {
			rule60(c, t, x+44, y+padY+float32(i)*rowH, w-60)
		}
		a.statusRow60(c, t, x, y+padY+float32(i)*rowH, w, rowH, kind)
	}
}

func (a *App) statusRow60(c *ui.Context, t *tokens60, x, y, w, h float32, kind string) {
	textTop := y + (h-18)/2
	iconTop := y + (h-16)/2
	switch kind {
	case "system":
		m := a.widgetSystemMetrics()
		cpu, ram := "—", "—"
		if m.hasCPU {
			cpu = fmt.Sprintf("%.0f%%", m.cpu)
		}
		if m.hasMemory {
			ram = fmt.Sprintf("%.0f%%", m.memory)
		}
		icon60(c, "memory", x+16, iconTop, 16, t.blue)
		label60(c, "CPU  "+cpu, x+44, textTop, 13, t.text, 500, max(float32(40), w/2-48))
		rightLabel60(c, "内存  "+ram, x+w/2+4, textTop, max(float32(40), w/2-20), 13, t.text, false)
	case "weather":
		weather, _ := a.State["weather"].(map[string]any)
		city := stateString(weather, "", "city")
		temp, tok := stateFloat(weather, "temperature")
		edit := ui.ButtonBase(c.Key("overview-weather-city")).Absolute().Left(x).Top(y).Width(w).Height(h).
			Label("设置天气城市")
		if a.Connected {
			edit.Cursor(ui.CursorPointer)
			if edit.Clicked() {
				a.cityPromptAsked = true
				a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
			}
		} else {
			edit.Disabled(true).DimDisabled(false).Cursor(ui.CursorDefault)
		}
		weatherIconInk := t.orange
		if !a.Connected {
			weatherIconInk = t.muted
		}
		icon60(c, "light_mode", x+16, iconTop, 16, weatherIconInk)
		if city == "" || !tok {
			label, action := "当地天气", "设置城市"
			if configured := a.configuredWeatherCity(); configured != "" {
				label, action = configured+" · 更新中", "更改城市"
				if stateString(weather, "", "error") != "" {
					label, action = "天气获取失败", "重新设置"
				}
			}
			labelInk, actionInk := t.secondary, t.blue
			if !a.Connected {
				labelInk, actionInk = t.muted, t.muted
				action = "需连接灵动岛"
			}
			label60(c, label, x+44, textTop, 13, labelInk, 400, max(float32(40), w-160)).IgnoreInput(true)
			rightLabel60(c, action, x+w-108, textTop, 92, 12, actionInk, false).IgnoreInput(true)
			return
		}
		cityInk, rightInk := t.text, t.secondary
		if !a.Connected {
			cityInk, rightInk = t.muted, t.muted
		}
		label60(c, fmt.Sprintf("%s %d° %s", city, int(math.Round(temp)), weatherLabel60(weather)), x+44, textTop, 13, cityInk, 400, max(float32(40), w-144)).IgnoreInput(true)
		high, hok := stateFloat(weather, "high")
		low, lok := stateFloat(weather, "low")
		right := "实时"
		if hok && lok {
			right = fmt.Sprintf("%d° / %d°", int(math.Round(high)), int(math.Round(low)))
		}
		if stateBool(weather, "stale") {
			right = "待更新"
		}
		rightLabel60(c, right, x+w-92, textTop+1, 76, 12, rightInk, false).IgnoreInput(true)
	case "device":
		devices := a.wirelessBatteries()
		icon := "headphones"
		name := "未连接无线设备"
		pct := float64(0)
		known := false
		ink := t.muted
		if len(devices) > 0 {
			device := devices[0]
			name = device.name
			if device.kind == "mouse" {
				icon = "mouse"
			}
			if device.known {
				known = true
				pct = device.percent
				ink = t.green
				if device.percent < 20 {
					ink = t.orange
				}
			}
		}
		icon60(c, icon, x+16, iconTop, 16, t.text)
		label60(c, name, x+44, textTop, 13, t.text, 400, max(float32(40), w-140))
		if known {
			ring60(c, x+w-34, y+(h-18)/2, 18, 2.2, pct/100, ink, t.inset)
			rightLabel60(c, fmt.Sprintf("%.0f%%", pct), x+w-88, textTop, 46, 13, ink, true)
		} else {
			rightLabel60(c, "—", x+w-66, textTop, 50, 13, t.muted, false)
		}
	case "water":
		hydration, _ := a.State["hydrationToday"].(map[string]any)
		drank, _ := stateFloat(hydration, "drankMl")
		goal := float64(2000)
		serving := float64(250)
		if plugins, ok := a.State["reminderPlugins"].(map[string]any); ok {
			if hydrationPlan, ok := plugins["hydration"].(map[string]any); ok {
				if v, ok := stateFloat(hydrationPlan, "goalMl"); ok && v > 0 {
					goal = v
				}
				if s, ok := stateFloat(hydrationPlan, "servingMl"); ok && s > 0 {
					serving = s
				}
			}
		}
		icon60(c, "eco", x+16, iconTop, 16, t.water)
		label60(c, fmt.Sprintf("%.0f / %.0f mL", drank, goal), x+44, textTop, 13, t.text, 400, w-146)
		action := fmt.Sprintf("+%.0f mL", serving)
		btn := ui.ButtonBase(c).Absolute().Left(x + w - 92).Top(y + (h-28)/2).Width(76).Height(28).Radius(8).
			Background(Col(t.control)).Label("记录喝水").Cursor(ui.CursorPointer)
		if btn.Hovered() {
			btn.Background(Col(mix(t.control, t.text, .06)))
		}
		if btn.Clicked() {
			a.command("hydrationRecord", nil)
		}
		btn.Children(func() {
			centered60(c, action, 0, 0, 76, 28, 12, t.text, 500)
		})
	}
}

func weatherLabel60(weather map[string]any) string {
	code, _ := stateFloat(weather, "code")
	switch {
	case code == 0:
		return "晴朗"
	case code >= 1 && code <= 3:
		return "多云"
	case code == 45 || code == 48:
		return "有雾"
	case code >= 51 && code <= 67:
		return "有雨"
	case code >= 71 && code <= 77:
		return "有雪"
	case code >= 80 && code <= 86:
		return "阵雨"
	case code >= 95 && code <= 99:
		return "雷雨"
	}
	return "天气更新中"
}

func (a *App) layoutEditor60(c *ui.Context, t *tokens60, w, h float32) {
	const width float32 = 480
	height := min(float32(550), h-32)
	listH := height - 155
	ui.DialogBase(c, &a.layoutEdit60, func(backdrop, panel ui.Element) {
		backdrop.Background(AlphaCol(0, .30))
		panel.Width(width).Height(height)
		modalSurface60(&panel, t)
		panel.Children(func() {
			heading60(c, "自定义概览布局", 26, 22, 20, t.text, 300)
			label60(c, "选择要显示的卡片", 26, 54, 12, t.secondary, 400, 400)
			options := a.overviewOptions60()
			ui.Scroll(c.Key("overview-visibility-list")).Absolute().Left(24).Top(80).Width(width - 48).Height(listH).Children(func() {
				ui.Box(c).FillWidth().Height(float32(len(options)) * 42).Children(func() {
					for i, key := range options {
						rowY := float32(i) * 42
						label := overviewLabel60(key)
						label60(c, label, 6, rowY+10, 13, t.text, 400, 322)
						on := containsString(a.layoutDraft60, key)
						toggle60(c.Key("overview-visibility-"+key), t, "显示"+label, width-104, rowY+6, on, func() {
							if on {
								a.layoutDraft60 = removeString(a.layoutDraft60, key)
							} else {
								a.layoutDraft60 = append(a.layoutDraft60, key)
							}
						}).Role(ui.RoleCheckBox)
					}
				})
			})
			footer := height - 58
			Button60(c, t, "恢复默认", 26, footer, 100, 36, "恢复默认", "", 1, true, func() {
				a.layoutDraft60 = append([]string{}, defaultCards60...)
			})
			Button60(c, t, "取消", 260, footer, 88, 36, "取消", "", 1, true, func() { a.layoutEdit60 = false })
			Button60(c, t, "保存", 358, footer, 96, 36, "保存", "", 0, true, func() {
				saved := make([]string, 0, len(a.layoutDraft60))
				for _, key := range options {
					if containsString(a.layoutDraft60, key) {
						saved = append(saved, key)
					}
				}
				for _, key := range a.layout.OverviewCards {
					if (prefs.ValidPluginKey(key) || overviewWidgetKey(key)) && !containsString(options, key) {
						saved = append(saved, key)
					}
				}
				a.layout.OverviewCards = saved
				a.saveCenterLayout60()
				a.layoutEdit60 = false
			})
		})
	})
}

func removeString(items []string, value string) []string {
	out := []string{}
	for _, item := range items {
		if item != value {
			out = append(out, item)
		}
	}
	return out
}
