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
	"github.com/egoist/mygo/style"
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

func (a *App) overviewHeader60(t *tokens60, right float32) {
	const buttonW, segmentW = 86, 152
	segmented60(t, []string{"卡片视图", "滚动视图"}, right-buttonW-12-segmentW, 19, segmentW, 31, a.homeView60, func(i int) {
		a.homeView60 = i
		a.layout.OverviewView = [...]string{"cards", "scroll"}[i]
		a.saveCenterLayout60()
	})
	Button60(t, "编辑布局", right-buttonW, 21, buttonW, 27, "编辑布局", "", 1, true, func() {
		a.layoutEdit60 = true
		a.layoutDraft60 = a.visibleCards60()
	}).Style(style.Radius(13.5))
}

var defaultCards60 = []string{"music", "usage", "todos", "focus", "calendar", "quick"}

func (a *App) overviewOptions60() []string {
	options := append([]string{}, defaultCards60...)
	for _, key := range prefs.OverviewCardIDs {
		if key != "widget:screenTime" && key != "widget:calendar" && !containsString(options, key) {
			options = append(options, key)
		}
	}
	return append(options, a.pluginCardIDs()...)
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
		a.pushToast("布局保存失败：" + err.Error())
	}
}

func (a *App) overview60Page(x, y, w float32) float32 {
	a.usage60.observe(a.State, a.now60())
	t := theme60(&a.Palette)
	visible := a.visibleCards60()
	if len(visible) == 0 {
		label60("没有显示的概览卡片", x+20, y+18, 14, t.secondary, 400, w-40)
		return y + 54
	}

	// 滚动视图模式保留，以便用户切换单列宽轨全览
	if a.homeView60 == 1 {
		const pad float32 = 16
		const gap float32 = 12
		cursor := y + pad
		innerW := w - pad*2
		for _, key := range visible {
			height := float32(256)
			if key == "todos" || key == "focus" || key == "calendar" {
				height = 388
			}
			a.overviewItem60(&t, key, x+pad, cursor, innerW, height)
			cursor += height + gap
		}
		return cursor
	}

	// 100% 全幅深空多轨道控制台布局（仿精密活动时间线：左 68% 全幅多轨道工作区 + 右 32% 固定检查器）
	split := w >= 860
	var leftW, rightX, rightW float32
	if split {
		rightW = min(float32(360), max(float32(300), w*0.31))
		leftW = w - rightW
		rightX = x + leftW
	} else {
		leftW = w
		rightX = x
		rightW = w
	}

	// ---------------- 左区：全幅多轨道监控工作区（零圆角浮卡，纯 1px 发丝横纵线分割） ----------------
	ly := y

	// 1) 顶部：24 小时活跃与专注时间总览轨（152px，给下方留出充裕空间）
	if containsString(visible, "usage") {
		a.overviewTimelineTrack60(&t, x, ly, leftW, 152)
		ly += 152
		rule60(&t, x, ly, leftW)
	}

	// 2) 中部：多轨道实时监控表格（左 132px 轨道头 + 1px 竖线 + 右侧全幅数据轨）
	trackHeaderW := float32(132)
	if leftW < 620 {
		trackHeaderW = 104
	}
	tracksTop := ly

	// 轨 1：音频与媒体 · 正在播放（118px）
	if containsString(visible, "music") {
		a.overviewMediaTrack60(&t, x, ly, leftW, 118, trackHeaderW)
		ly += 118
		rule60(&t, x, ly, leftW)
	}

	// 轨 2：AI Agent 实时会话轨（66px）
	a.overviewAgentTrack60(&t, x, ly, leftW, 66, trackHeaderW)
	ly += 66
	rule60(&t, x, ly, leftW)

	// 轨 3：系统性能与外设遥测轨（118px）
	a.overviewSystemTrack60(&t, x, ly, leftW, 118, trackHeaderW)
	ly += 118
	rule60(&t, x, ly, leftW)

	// 轨 4：快捷控制开关轨（60px，3 独立微槽框+16px 间距，零碰撞）
	if containsString(visible, "quick") {
		a.overviewQuickTrack60(&t, x, ly, leftW, 60, trackHeaderW)
		ly += 60
		rule60(&t, x, ly, leftW)
	}

	// 多轨道左侧垂直分割线
	if ly > tracksTop {
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+trackHeaderW), style.Top(tracksTop), style.Width(1), style.Height(ly-tracksTop), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	}

	// 3) 底部：4 格等宽数字精密摘要卡带（82px）
	a.overviewBottomKpiStrip60(&t, x, ly, leftW, 82)
	ly += 82

	// 其余用户自定义/扩展卡片区（如有）
	extras := make([]string, 0)
	for _, key := range visible {
		if key != "music" && key != "usage" && key != "todos" && key != "focus" && key != "calendar" && key != "quick" {
			extras = append(extras, key)
		}
	}
	if len(extras) > 0 {
		ly += 12
		const eg float32 = 12
		cols := 2
		if leftW < 560 {
			cols = 1
		}
		cw := (leftW - 32 - eg*float32(cols-1)) / float32(cols)
		for i, key := range extras {
			a.overviewItem60(&t, key, x+16+float32(i%cols)*(cw+eg), ly+float32(i/cols)*248, cw, 236)
		}
		ly += float32((len(extras)+cols-1)/cols)*248 + 8
	}
	leftEnd := ly + 8

	// ---------------- 右区：固定「专注与待办检查器」（1px 全高竖线分割） ----------------
	ry := y
	if !split {
		ry = leftEnd
		rule60(&t, x, ry, w)
	}

	// 检查器 1：专注计时控制台（232px，圆环 104px，一屏与日历完全不截断）
	if containsString(visible, "focus") {
		a.overviewInspectorFocus60(&t, rightX, ry, rightW, 232)
		ry += 232
		rule60(&t, rightX, ry, rightW)
	}

	// 检查器 2：今日待办高密度清单（216px）
	if containsString(visible, "todos") {
		a.overviewInspectorTodos60(&t, rightX, ry, rightW, 216)
		ry += 216
		rule60(&t, rightX, ry, rightW)
	}

	// 检查器 3：迷你月历（198px，总高 646px < 696px 视口高，完整露出 1..31 零截断）
	if containsString(visible, "calendar") {
		a.calendarBody60(&t, rightX, ry, rightW, 198)
		ry += 198
	}
	rightEnd := ry + 8

	totalH := max(leftEnd, rightEnd)
	if split {
		ui.Box().Style(style.Position(style.Absolute), style.Left(rightX), style.Top(y), style.Width(1), style.Height(max(float32(clipH), totalH-y)), style.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	}
	return totalH
}

// overviewTimelineTrack60 渲染左区顶部 24 小时活跃与专注精密时间总览轨。
func (a *App) overviewTimelineTrack60(t *tokens60, x, y, w, h float32) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Background(Col(t.canvas))).IgnoreInput(true)
	screen, _ := a.State["screenTime"].(map[string]any)
	todayMs, hasToday := stateFloat(screen, "todayMs")
	totalLabel := "等待用机数据"
	if hasToday && todayMs > 0 {
		totalLabel = compactDuration60(todayMs)
	}
	heading60("今日用机时长", x+16, y+12, 13.5, t.text, 140)
	label60("00:00 至 23:00 活跃与专注分布", x+116, y+14, 12, t.muted, 400, 220)
	rightLabel60(totalLabel, x+w-200, y+10, 184, 16, t.text, true)

	// 图例微点
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-132), style.Top(y+35), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.green))).IgnoreInput(true)
	label60("活跃", x+w-122, y+30, 12, t.secondary, 400, 36)
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-78), style.Top(y+35), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.blue))).IgnoreInput(true)
	label60("专注", x+w-68, y+30, 12, t.secondary, 400, 36)

	a.usageChart60(t, x+16, y+44, w-32, h-54)
}

// overviewMediaTrack60 渲染左区媒体播放轨道行（严格对齐无障碍媒体控件标签、无曲目状态文案与 seek/media 指令契约）。
func (a *App) overviewMediaTrack60(t *tokens60, x, y, w, h, headW float32) {
	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()
	status, pillText := a.musicStatus60()
	dotCol := t.muted
	if playing {
		dotCol = t.green
	} else if hasTrack {
		dotCol = t.blue
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+14), style.Top(y+22), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(dotCol))).IgnoreInput(true)
	label60(status, x+26, y+16, 13, t.text, 500, headW-32)
	label60(pillText, x+26, y+36, 12, t.muted, 400, headW-32).Style(style.Overflow(style.Clip))

	rx := x + headW + 16
	rw := w - headW - 32
	const cover float32 = 72
	cy := y + (h-cover)/2
	if bmp := a.coverBitmap(); bmp != nil {
		ui.Image(bmp).Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(rx), style.Top(cy), style.Width(cover), style.Height(cover), style.Radius(themes.RadiusInset60))
	} else {
		ui.Box().Style(style.Position(style.Absolute), style.Left(rx), style.Top(cy), style.Width(cover), style.Height(cover), style.Radius(themes.RadiusInset60), style.Background(Col(t.surface)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).Children(func() {
			icon60("music_note", cover/2-12, cover/2-12, 24, t.muted)
		})
	}
	tx := rx + cover + 16
	tw := max(140, rw-cover-16-148)
	title := a.trackTitle()
	artist := a.trackArtist()
	if player := stateString(a.State, "", "player"); player != "" && hasTrack {
		artist += " · " + player
	}
	lyric := stateString(a.lyricFrame(), "", "currentLine")
	if lyric == "" {
		lyric = stateString(a.State, "", "lyric")
	}
	heading60(title, tx, y+14, 15, t.text, tw).Style(style.Overflow(style.Clip))
	if hasTrack && artist != "" {
		label60(artist, tx, y+35, 12, t.secondary, 400, tw).Style(style.Overflow(style.Clip))
	}
	if hasTrack && lyric != "" {
		label60(lyric, tx, y+55, 12, t.blue, 500, tw).Style(style.Overflow(style.Clip))
	}

	// 进度细轨 + 时间刻度（使用与 musicCard60 一致的秒级插值、canSeek 门控与 seekTo 指令）
	position, duration := a.interpolatedPosition(), float64(0)
	if v, ok := stateFloat(a.State, "duration"); ok {
		duration = v
	} else if dMs, ok := stateFloat(a.State, "durationMs"); ok {
		duration = dMs / 1000
	}
	frac := 0.0
	if duration > 0 {
		frac = clamp01(position / duration)
	}
	canSeek := a.Connected && hasTrack && duration > 0 && stateBool(a.State, "canSeek")
	label60(clock60(position), tx, y+82, 12, t.muted, 400, 44)
	a.overviewSeekbar60(t, tx+44, y+81, max(80, tw-88), 18, frac, canSeek, func(f float64) {
		a.seekTo(f, duration)
	})
	rightLabel60(clock60(duration), tx+tw-42, y+82, 42, 12, t.muted, false)

	// 右侧紧凑播控组（严格保留标准无障碍标签与 mediaCommand 路由）
	ctrlX := x + w - 144
	ctrlY := y + (h-34)/2
	playLabel := "继续播放"
	if playing {
		playLabel = "暂停播放"
	}
	ctrls := [3]struct {
		idx    int
		label  string
		action string
	}{
		{1, "上一首", "previous"},
		{2, playLabel, "toggle"},
		{3, "下一首", "next"},
	}
	canControl := hasTrack && a.Connected
	for i, c := range ctrls {
		c := c
		bx := ctrlX + float32(i)*40
		ink := boolColor(canControl, boolColor(c.idx == 2 && playing, t.blue, t.text), t.muted)
		if canControl {
			btn := ui.ButtonBase().Key("ov-media-"+c.action).Style(
				style.Position(style.Absolute), style.Left(bx), style.Top(ctrlY), style.Width(34), style.Height(34),
				style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.Cursor(style.CursorPointer),
				style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
				style.Hover(style.Background(Col(t.inset))),
			).Label(c.label)
			btn.OnClick(func() {
				a.mediaCommand(c.action)
				a.requestRebuild()
			})
			btn.Children(func() {
				drawMusicControl60(c.idx, ink, playing)
			})
		} else {
			box := ui.Box().Style(
				style.Position(style.Absolute), style.Left(bx), style.Top(ctrlY), style.Width(34), style.Height(34),
				style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)),
				style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
			).Label(c.label).IgnoreInput(true)
			box.Children(func() {
				drawMusicControl60(c.idx, ink, playing)
			})
		}
	}
}

func boolText(cond bool, a, b string) string {
	if cond {
		return a
	}
	return b
}

// overviewAgentTrack60 渲染左区 AI Agent 实时会话轨道行。
func (a *App) overviewAgentTrack60(t *tokens60, x, y, w, h, headW float32) {
	sessions := []any{}
	if raw, ok := a.State["aiSessions"].(map[string]any); ok {
		if list, ok := raw["sessions"].([]any); ok {
			sessions = list
		}
	}
	dotCol := t.muted
	if len(sessions) > 0 {
		dotCol = t.blue
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+14), style.Top(y+22), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(dotCol))).IgnoreInput(true)
	label60("AI Agent", x+26, y+16, 13, t.text, 500, headW-32)
	label60(fmt.Sprintf("%d 个活跃会话", len(sessions)), x+26, y+36, 12, t.muted, 400, headW-32)

	rx := x + headW + 16
	rw := w - headW - 32
	if len(sessions) == 0 {
		label60("当前无活跃编程 Agent 会话 · 本机 HTTP Hook 127.0.0.1:19876 待命中", rx, y+24, 12, t.secondary, 400, rw-108).Style(style.Overflow(style.Clip))
	} else {
		cx := rx
		for i, raw := range sessions {
			if i >= 3 || cx > rx+rw-200 {
				break
			}
			sess, _ := raw.(map[string]any)
			name := stateString(sess, "Agent", "displayName")
			tool := stateString(sess, stateString(sess, "运行中", "statusText"), "currentTool")
			pillText := name + " · " + tool
			pw := min(float32(210), max(float32(120), textWidth60(pillText, 12)+24))
			chip60(t, pillText, cx, y+21, pw, 24, t.blue, false)
			cx += pw + 8
		}
	}
	Button60(t, "ov-open-quota", x+w-104, y+19, 88, 28, "额度与会话", "", 1, true, func() {
		a.navigate(PageQuota60)
	})
}

// overviewSystemTrack60 渲染左区系统硬件与设备遥测多轨行。
func (a *App) overviewSystemTrack60(t *tokens60, x, y, w, h, headW float32) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+14), style.Top(y+22), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.water))).IgnoreInput(true)
	label60("系统与外设", x+26, y+16, 13, t.text, 500, headW-32)
	label60("CPU / 内存 / 天气", x+26, y+36, 12, t.muted, 400, headW-32)
	a.statusBody60(t, x+headW+12, y+6, w-headW-24, h-12)
}

// overviewQuickTrack60 渲染左区快捷控制横向开关轨（3 独立微框槽，槽间严格留 14px 呼吸间距，零挤压）。
func (a *App) overviewQuickTrack60(t *tokens60, x, y, w, h, headW float32) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+14), style.Top(y+25), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.focus))).IgnoreInput(true)
	label60("快捷控制", x+26, y+19, 13, t.text, 500, headW-32)

	islandOn := a.islandMasterEnabled()
	notifyOn := a.settings()["NotificationsEnabled"] != false
	fullHide := a.settings()["HideIslandWhenFullscreen"] != false
	items := [3]struct {
		label string
		on    bool
		act   func()
	}{
		{"灵动岛显示", islandOn, func() { a.command("toggleVisibility", nil) }},
		{"系统通知上岛", notifyOn, func() { a.pushNative("NotificationsEnabled", !notifyOn) }},
		{"全屏自动隐藏", fullHide, func() { a.pushNative("HideIslandWhenFullscreen", !fullHide) }},
	}
	const gap float32 = 14
	rx := x + headW + 16
	availW := w - headW - 32
	slotW := (availW - gap*2) / 3
	slotH := float32(36)
	sy := y + (h-slotH)/2
	for i, it := range items {
		it := it
		sx := rx + float32(i)*(slotW+gap)
		ui.Box().Style(
			style.Position(style.Absolute), style.Left(sx), style.Top(sy), style.Width(slotW), style.Height(slotH),
			style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)),
			style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
		).IgnoreInput(true)
		label60(it.label, sx+12, sy+9, 12, t.secondary, 500, slotW-60).Style(style.Overflow(style.Clip))
		toggle60(t, sx+slotW-46, sy+6, it.on, it.act).Label(it.label)
	}
}

// overviewBottomKpiStrip60 渲染左区最底部的 4 格精密等宽 KPI 摘要带（1:1 复刻深空仪表板底栏）。
func (a *App) overviewBottomKpiStrip60(t *tokens60, x, y, w, h float32) {
	screen, _ := a.State["screenTime"].(map[string]any)
	todayMs, hasToday := stateFloat(screen, "todayMs")
	activeVal := "—"
	if hasToday && todayMs > 0 {
		activeVal = compactDuration60(todayMs)
	}
	focusMs := a.focusToday60()
	focusVal := "0 分钟"
	if focusMs > 0 {
		focusVal = compactDuration60(focusMs)
	}
	todos := a.todayTodos60()
	doneCount := 0
	for _, td := range todos {
		if td.Completed {
			doneCount++
		}
	}
	quotaState, _ := a.quotaState60()
	quotaCount := len(quotaReadings60(quotaState))

	cards := [4]struct {
		icon, title, val, sub string
		color                 uint32
	}{
		{"overview", "活跃用机", activeVal, "今日累计", t.water},
		{"timer", "深度专注", focusVal, "番茄专注", t.blue},
		{"widgets", "今日待办", fmt.Sprintf("%d / %d", doneCount, len(todos)), "已完成 / 全部", t.green},
		{"bolt", "已连额度源", fmt.Sprintf("%d 个", quotaCount), "AI 额度监控", t.focus},
	}
	const gap float32 = 10
	cw := (w - 32 - gap*3) / 4
	for i, c := range cards {
		cx := x + 16 + float32(i)*(cw+gap)
		cy := y + 10
		ch := h - 18
		ui.Box().Style(style.Position(style.Absolute), style.Left(cx), style.Top(cy), style.Width(cw), style.Height(ch), style.Radius(themes.RadiusInset60), style.Background(Col(t.surface)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).IgnoreInput(true).Children(func() {
			ui.Box().Style(style.Position(style.Absolute), style.Left(10), style.Top((ch-28)/2), style.Width(28), style.Height(28), style.Radius(6), style.Background(AlphaCol(c.color, 0.14))).IgnoreInput(true).Children(func() {
				icon60(c.icon, 6, 6, 16, c.color)
			})
			label60(c.title, 46, 8, 12, t.muted, 400, cw-54).IgnoreInput(true)
			heading60(c.val, 46, 26, 16, t.text, cw-54).IgnoreInput(true)
		})
	}
}

// overviewInspectorFocus60 渲染右侧检查器顶部的专注计时控制台（无外框浮卡，直接贴合右侧分栏）。
func (a *App) overviewInspectorFocus60(t *tokens60, x, y, w, h float32) {
	task, hasTask := a.focusTask60()
	timer, hasTimer := a.currentGoTimer60()
	if hasTimer {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			task, hasTask = linked, true
		} else if timer.Name != "" {
			task.Title, hasTask = timer.Name, true
		}
	}
	heading60("专注计时", x+18, y+14, 14, t.text, w-90)
	if hasTask {
		rightLabel60(task.Title, x+92, y+15, w-110, 12, t.secondary, false)
	} else {
		rightLabel60("选择一件待办，开始专注", x+92, y+15, w-110, 12, t.muted, false)
	}

	clock := fmt.Sprintf("%02d:00", deckMinutes)
	subtitle := fmt.Sprintf("番茄钟 · %d 分钟", deckMinutes)
	fraction := 0.0
	if hasTimer {
		clock = timer.clock()
		fraction = timer.progress()
		subtitle = timer.subtitle()
	}
	dialSize := float32(104)
	a.dial60(t, x+(w-dialSize)/2, y+40, dialSize, fraction, clock, subtitle)

	presets := []int{15, 25, 45}
	selected := -1
	for i, m := range presets {
		if deckMinutes == m {
			selected = i
		}
	}
	segmented60(t, []string{"15 分", "25 分", "45 分"}, x+18, y+152, w-36, 28, selected, func(i int) {
		deckMinutes = presets[i]
		focusUI.minutes = presets[i]
		focusUI.seconds = presets[i] * 60
	})

	action := "start"
	label := "开始专注"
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
	Button60(t, label, x+18, y+188, w-36, 32, label, "", 0, true, func() {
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
	})
}

// overviewInspectorTodos60 渲染右侧检查器中部的今日待办高密度列表。
func (a *App) overviewInspectorTodos60(t *tokens60, x, y, w, h float32) {
	todos := a.todayTodos60()
	done := 0
	for _, td := range todos {
		if td.Completed {
			done++
		}
	}
	heading60("今日待办", x+18, y+14, 14, t.text, 100)
	label60(fmt.Sprintf("%d / %d", done, len(todos)), x+86, y+16, 12, t.muted, 400, 60)
	Button60(t, "全部待办", x+w-68, y+10, 52, 24, "全部 ›", "", 2, true, func() {
		a.navigate(PageFocus60)
	})
	if len(todos) > 0 {
		progressBar60(t, x+18, y+40, w-36, 3, float64(done)/float64(len(todos)), t.blue, t.inset)
	}
	if len(todos) == 0 {
		centered60("今天还没有待办", x+18, y+56, w-36, 76, 12.5, t.muted, 400)
	} else {
		rowY := y + 48
		today := a.now60().Format("2006-01-02")
		for i, td := range todos {
			if i >= 3 {
				break
			}
			a.todoRow60(t, td, x+12, rowY+float32(i)*38, w-24, 36, today)
		}
	}
	// 底部快速添加输入框
	inputY := y + h - 40
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+16), style.Top(inputY), style.Width(w-32), style.Height(30), style.Radius(themes.RadiusControl60), style.Background(Col(t.surface)), style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha))).Children(func() {
		draftSig := ui.NewSignal(a.overviewTodoDraft)
		ui.Effect(func() {
			if v := draftSig.Get(); v != a.overviewTodoDraft {
				a.overviewTodoDraft = v
			}
		})
		ui.TextInputBase(draftSig).
			Placeholder("+ 添加待办，回车同步到岛").
			OnTextKey(func(k ui.TextKey) bool {
				if k.Mods == 0 && k.Key == ui.KeyEnter {
					a.overviewTodoDraft = k.Text()
					a.sendQuickTodo60()
					return true
				}
				return false
			}).
			Style(style.Position(style.Absolute), style.Left(10), style.Top(6), style.Width(w-52), style.Height(18), style.FixedLineHeight(18), style.Font(UIFont), style.FontSize(12), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
			Label("快速添加待办")
	})
}

func (a *App) overviewItem60(t *tokens60, key string, x, y, w, h float32) {
	ui.Box().Key("overview-card-"+key).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(themes.RadiusCard60), style.Overflow(style.Clip)).Children(func() {
		switch key {
		case "music":
			a.musicCard60(t, 0, 0, w, h)
		case "usage":
			a.usageCard60(t, 0, 0, w, h)
		case "todos":
			a.todosCard60(t, 0, 0, w, h)
		case "focus":
			a.focusCard60(t, 0, 0, w, h)
		case "calendar":
			card60(t, 0, 0, w, h, themes.RadiusCard60)
			a.calendarBody60(t, 0, 0, w, 236)
			statusY := h - 164
			ui.Box().Style(style.Position(style.Absolute), style.Left(16), style.Top(statusY), style.Width(w-32), style.Height(144), style.Radius(themes.RadiusInset60), style.Background(Col(t.inset))).IgnoreInput(true)
			a.statusBody60(t, 16, statusY, w-32, 144)
		case "quick":
			a.quickCard60(t, 0, 0, w, h)
		default:
			a.renderOverviewCard(overviewRect{key, 0, 0, w, h})
		}
	})
}

// quickCard60 以正宗 COUI 17 风格重做概览底部的「快捷设置」卡片，替代旧 5.x 黑方块样式。
func (a *App) quickCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 24)
	heading60("快捷设置", x+20, y+18, 15, t.text, 140)
	Button60(t, "全部设置", x+w-88, y+14, 68, 28, "设置 ›", "", 2, true, func() {
		a.openSettings(TabRoot)
	})

	islandOn := a.islandMasterEnabled()
	notifyOn := a.settings()["NotificationsEnabled"] != false
	fullHide := a.settings()["HideIslandWhenFullscreen"] != false

	rows := [3]struct {
		title, detail, icon string
		color               uint32
		on                  bool
		toggle              func()
	}{
		{"灵动岛显示", "在屏幕顶部悬浮显示灵动岛", "island", t.blue, islandOn, func() {
			a.command("toggleVisibility", nil)
		}},
		{"系统通知上岛", "实时接收并柔和弹出应用消息", "bell", t.focus, notifyOn, func() {
			a.pushNative("NotificationsEnabled", !notifyOn)
		}},
		{"全屏自动隐藏", "全屏游戏或看视频时自动收起", "dark_mode", t.green, fullHide, func() {
			a.pushNative("HideIslandWhenFullscreen", !fullHide)
		}},
	}

	const rowH float32 = 66
	startY := y + 54
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, row := range rows {
		row := row
		ry := startY + float32(i)*rowH
		if i > 0 {
			rule60(t, x+68, ry, w-88)
		}
		// TODO(mygo 1.0): .Top(ry + 15) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(row.color, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(ry+15), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(row.color, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60(row.icon, 9, 9, 18, row.color)
		})
		label60(row.title, x+68, ry+14, 14, t.text, 500, w-146)
		label60(row.detail, x+68, ry+36, 12, t.secondary, 400, w-146).Style(style.Overflow(style.Clip))
		toggle60(t, x+w-62, ry+20, row.on, row.toggle).Label(row.title)
	}
}

// ---------------------------------------------------------------------------
// Music

func (a *App) musicCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 16)
	cover := float32(152)
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if bmp := a.coverBitmap(); bmp != nil {
		// TODO(mygo 1.0): .Top(y + (h-cover)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Image(bmp).Fit(ui.Cover).Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+(h-cover)/2), style.Width(cover), style.Height(cover), style.Radius(16))
	} else {
		// P0-4：无封面时采用内嵌槽底色与居中 28px 音符图标（text.tertiary）
		// TODO(mygo 1.0): .Top(y + (h-cover)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		box := ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y+(h-cover)/2), style.Width(cover), style.Height(cover), style.Radius(16), style.Background(Col(t.inset)))
		box.Children(func() {
			icon60("music_note", cover/2-14, cover/2-14, 28, t.muted)
		})
	}
	rightX := x + 190
	rightW := w - 210

	hasTrack := a.hasTrack()
	playing := hasTrack && a.playing()
	status, pillText := a.musicStatus60()
	statusInk := t.secondary
	if !hasTrack {
		statusInk = t.muted
	}
	dot := t.muted
	if playing && hasTrack {
		dot = t.green
	}
	// §6.1 删除右上黑色胶囊，改用纯文字（sem.health 圆点 + 12 secondary “● 岛上播放中”）
	label60(status, rightX, y+20, 12, statusInk, 400, 100)
	pillTw := textWidth60(pillText, 12) + 4
	dotX := rightX + rightW - pillTw - 12
	// TODO(mygo 1.0): .Left(dotX) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(dot)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(dotX), style.Top(y+26), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(dot))).IgnoreInput(true)
	rightLabel60(pillText, rightX+rightW-pillTw, y+20, pillTw, 12, t.secondary, false)

	heading60(a.trackTitle(), rightX, y+44, 20, t.text, rightW)
	artist := a.trackArtist()
	if player := stateString(a.State, "", "player"); player != "" && a.hasTrack() {
		artist += " · " + player
	}
	label60(artist, rightX, y+74, 13, t.secondary, 400, rightW)

	line := stateString(a.lyricFrame(), "歌词会在歌曲播放后自动匹配", "currentLine")
	translation := stateString(a.lyricFrame(), "", "currentTranslation")
	label60(line, rightX, y+100, 13, t.text, 500, rightW)
	if translation != "" {
		label60(translation, rightX, y+121, 13, t.secondary, 400, rightW)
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
	label60(clock60(position), rightX, y+148, 12, t.secondary, 400, 42)
	rightLabel60(clock60(duration), rightX+rightW-42, y+148, 42, 12, t.secondary, false)
	a.overviewSeekbar60(t, rightX+38, y+147, rightW-80, 20, fraction, canSeek, func(f float64) {
		a.seekTo(f, duration)
	})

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
	// §6.1 三控键（24px）居中右侧内容区
	groupW := float32(len(controls)*36 + (len(controls)-1)*18)
	startX := rightX + (rightW-groupW)/2
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, control := range controls {
		bx := startX + float32(i)*54
		ink := t.text
		if !control.enabled {
			ink = t.muted
		}
		if control.enabled {
			btn := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(bx), style.Top(y+178), style.Width(36), style.Height(36), style.Radius(18), style.Cursor(style.CursorPointer), style.Hover(style.Background(Col(t.hover)))).Label(control.label)
			if control.action != nil {
				act := control.action
				btn.OnClick(func() {
					act()
					a.requestRebuild()
				})
			}
			btn.Children(func() { drawMusicControl60(control.slot, ink, playing) })
		} else {
			box := ui.Box().Style(style.Position(style.Absolute), style.Left(bx), style.Top(y+178), style.Width(36), style.Height(36)).Label(control.label).IgnoreInput(true)
			box.Children(func() { drawMusicControl60(control.slot, ink, playing) })
		}
	}
	// 右下角改为可点击“展开到岛”图标按钮（带 tooltip）
	expandHover := ui.NewSignal(false)
	expandBtn := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(rightX+rightW-32), style.Top(y+180), style.Width(32), style.Height(32), style.Radius(8), style.Cursor(style.CursorPointer), style.Hover(style.Background(Col(t.hover)))).Label("展开到岛").OnHover(func(in bool) {
		expandHover.Set(in)
	})
	expandBtn.OnClick(func() {
		a.command("toggleVisibility", nil)
	})
	expandBtn.Children(func() {
		ui.Box().Style(style.Position(style.Absolute), style.Left(6), style.Top(6), style.Width(20), style.Height(20)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			expandInk := t.secondary
			if expandHover.Get() {
				expandInk = t.text
			}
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
	ui.Show(expandHover.Get, func() {
		tipW := float32(72)
		ui.Box().Style(style.Position(style.Absolute), style.Left(rightX+rightW-tipW), style.Top(y+148), style.Width(tipW), style.Height(24), style.Radius(6), style.Background(Col(t.control))).IgnoreInput(true)
		centered60("展开到岛", rightX+rightW-tipW, y+148, tipW, 24, 12, t.text, 500).IgnoreInput(true)
	})
}

func (a *App) musicStatus60() (string, string) {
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
func (a *App) overviewSeekbar60(t *tokens60, x, y, w, h float32, fraction float64, enabled bool, onCommit func(float64)) {
	control := sliderControl(&a.Palette, "概览播放进度", x, y, w, h, fraction, enabled, onCommit,
		func(_ *Palette, w, h float32, frac float64, enabled, _ bool) {
			railX, railW := float32(4), w-8
			railY := (h - 4) / 2
			var track, fill style.Color
			if enabled {
				track, fill = Col(t.inset), Col(t.blue)
			} else {
				track, fill = AlphaCol(t.muted, .22), AlphaCol(t.muted, .40)
			}
			// TODO(mygo 1.0): .Background(track) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(railX), style.Top(railY), style.Width(railW), style.Height(4), style.Radius(2), style.Background(track)).IgnoreInput(true)
			if frac > 0 {
				// TODO(mygo 1.0): .Background(fill) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(railX), style.Top(railY), style.Width(railW*float32(clamp01(frac))), style.Height(4), style.Radius(2), style.Background(fill)).IgnoreInput(true)
			}
			if enabled {
				// TODO(mygo 1.0): .Left(railX + float32(clamp01(frac))*(railW-10)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				// TODO(mygo 1.0): .Background(Col(t.onBlue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				knob := ui.Box().Style(style.Position(style.Absolute), style.Left(railX+float32(clamp01(frac))*(railW-10)), style.Top((h-10)/2), style.Width(10), style.Height(10), style.Radius(5), style.Background(Col(t.onBlue))).IgnoreInput(true)
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				knob.Style(style.BorderWidth(1), style.BorderColor(Col(t.blue)))
				if !t.dark && !t.highContrast {
					// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
					knob.Style(style.Shadow(style.BoxShadow{X: 0, Y: 1, Blur: 3, Spread: 0, Color: AlphaCol(0x0F172A, .18)}))
				}
			}
		})
	if enabled {
		// TODO(mygo 1.0): .Cursor is an attribute now: put s.Cursor(…) in the element's Style, given a signal or a function of the state
		control.Style(style.Cursor(style.CursorPointer))
	} else {
		// Disabled seek: no pointer affordance and no hit-test interception.
		control.IgnoreInput(true)
		// TODO(mygo 1.0): .Cursor is an attribute now: put s.Cursor(…) in the element's Style, given a signal or a function of the state
		control.Style(style.Cursor(style.CursorDefault))
	}
}

// drawMusicControl60 paints the four fixed 34 DIP control slots. Previous and
// next use the reference's double-triangle geometry; the heart is an outline
// because the native pipe exposes no favorite command.
func drawMusicControl60(index int, ink uint32, playing bool) {
	ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(36), style.Height(36)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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

func (a *App) usageCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 16)
	screen, _ := a.State["screenTime"].(map[string]any)
	today, known := stateFloat(screen, "todayMs")
	todayText := "正在连接"
	if known {
		todayText = compactDuration60(today)
	}
	heading60("今日用机时长", x+20, y+14, 15, t.text, 160)
	rightLabel60(todayText, x+w-176, y+14, 156, 18, t.text, true)
	label60("00:00 至 23:00 活跃与专注分布", x+20, y+34, 12, t.secondary, 400, 220)
	// 图例置于标题大数字下方右侧：留出清晰垂直间距避免与大数字底边重叠
	legendY := y + 36
	// TODO(mygo 1.0): .Background(Col(t.green)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-122), style.Top(legendY+5), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.green))).IgnoreInput(true)
	label60("活跃", x+w-112, legendY, 12, t.secondary, 400, 36)
	// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+w-70), style.Top(legendY+5), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.blue))).IgnoreInput(true)
	label60("专注", x+w-60, legendY, 12, t.secondary, 400, 40)

	if !known {
		label60("等待用机数据", x+20, y+88, 13, t.muted, 400, w-40)
	} else {
		a.usageChart60(t, x+20, y+68, w-40, 96)
	}

	tileY := y + h - 58
	tileW := desktop.Grid{Width: w, Left: 20, Right: 20, Gap: 12, Columns: 2}.Resolve().Width
	for i := 0; i < 2; i++ {
		// TODO(mygo 1.0): .Left(x + 20 + float32(i)*(tileW+12)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(tileW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+20+float32(i)*(tileW+12)), style.Top(tileY), style.Width(tileW), style.Height(42), style.Radius(10), style.Background(Col(t.inset))).IgnoreInput(true)
	}
	label60("深度专注", x+32, tileY+13, 12, t.secondary, 400, 72)
	focusMs := a.focusToday60()
	rightLabel60(compactDuration60(focusMs), x+20+tileW-94, tileY+11, 82, 15, t.text, true)
	label60("较昨日", x+32+tileW+12, tileY+13, 12, t.secondary, 400, 60)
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
	rightLabel60(compare, x+32+2*tileW-94, tileY+11, 82, 15, color, true)
}

func (a *App) usageChart60(t *tokens60, x, y, w, h float32) {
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
		// TODO(mygo 1.0): .Top(gridY) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		grid := ui.Box().Style(style.Position(style.Absolute), style.Left(plotX), style.Top(gridY), style.Width(plotW), style.Height(1)).IgnoreInput(true)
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
		label60(label.text, x, plotY+plotH*(1-label.frac)-8, 12, t.muted, 400, 46)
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
		// TODO(mygo 1.0): .Left(bx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Top(plotY + plotH - barH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(barH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.green)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(bx), style.Top(plotY+plotH-barH), style.Width(barW), style.Height(barH), style.Radius(3), style.Background(Col(t.green))).IgnoreInput(true)
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if focus[i] > 0 {
			focusH := float32(focus[i]/maxMs) * plotH
			if focusH < 3 {
				focusH = 3
			}
			if focusH > barH {
				focusH = barH
			}
			// TODO(mygo 1.0): .Left(bx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(plotY + plotH - focusH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Height(focusH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(bx), style.Top(plotY+plotH-focusH), style.Width(barW), style.Height(focusH), style.Radius(3), style.Background(Col(t.blue))).IgnoreInput(true)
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
		label60(mark.text, lx, plotY+plotH+4, 12, ink, weight, 46)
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

func (a *App) todosCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 16)
	date, _ := a.todoNow()
	items := a.todayTodos60()
	total, done := len(items), 0
	for _, todo := range items {
		if todoDone(todo, date) {
			done++
		}
	}
	heading60("今日待办", x+20, y+16, 15, t.text, 140)
	Button60(t, "全部", x+w-72, y+12, 56, 28, "全部 ›", "", 2, true, func() {
		a.todoFilter60 = 0
		a.navigate(PageFocus60)
	})
	label60(fmt.Sprintf("%d / %d", done, total), x+20, y+44, 13, t.secondary, 400, 120)
	frac := 0.0
	if total > 0 {
		frac = float64(done) / float64(total)
	}
	progressBar60(t, x+20, y+68, w-40, 4, frac, t.blue, t.inset)

	listY := y + 84
	rowH := float32(44)
	inputY := y + h - 56
	maxRows := int((inputY - listY - 8) / rowH)
	if maxRows < 1 {
		maxRows = 1
	}
	if total == 0 {
		label60("今天还没有待办", x+20, listY+16, 13, t.text, 600, w-40)
		label60("在下方写下一件要做的事。", x+20, listY+40, 12, t.secondary, 400, w-40)
	} else {
		for i, todo := range items {
			if i >= maxRows {
				break
			}
			a.todoRow60(t, todo, x+12, listY+float32(i)*rowH, w-24, rowH, date)
		}
	}
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	field := ui.Box().Style(style.Position(style.Absolute), style.Left(x+16), style.Top(inputY), style.Width(w-32), style.Height(40), style.Radius(10), style.Background(Col(t.inset)))
	field.Children(func() {
		icon60("plus", 12, 12, 16, t.blue)
		draftSig := ui.NewSignal(a.overviewTodoDraft)
		ui.Effect(func() {
			a.overviewTodoDraft = draftSig.Get()
		})
		ui.TextInputBase(draftSig).
			Placeholder("添加待办，回车同步到岛").
			OnSubmit(func() {
				a.sendQuickTodo60()
				draftSig.Set(a.overviewTodoDraft)
				a.requestRebuild()
			}).
			Style(style.Position(style.Absolute), style.Left(34), style.Top(11), style.Width(w-76), style.Height(18), style.FixedLineHeight(18), style.Font(UIFont), style.FontSize(13), style.TextColor(Col(t.text)), style.Background(style.Transparent), style.BorderWidth(0), style.BorderColor(style.Transparent)).
			Label("添加今日待办")
	})
}

func (a *App) todoRow60(t *tokens60, todo goTodo, x, y, w, h float32, date string) {
	done := todoDone(todo, date)
	selected := a.focusTaskID60 == todo.ID
	if !selected && a.focusTaskID60 == "" {
		if focus, ok := a.focusTask60(); ok && focus.ID == todo.ID {
			selected = true
		}
	}
	row := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(10), style.Cursor(style.CursorPointer)).Label("选择待办：" + todo.Title)
	if selected {
		row.Style(style.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha)))
	} else {
		row.Style(style.Hover(style.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
	}
	row.OnClick(func() {
		a.focusTaskID60 = todo.ID
		a.requestRebuild()
	})
	row.Children(func() {
		check := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(10), style.Top((h-16)/2), style.Width(16), style.Height(16), style.Radius(8), style.Cursor(style.CursorPointer)).Label("完成：" + todo.Title)
		check.OnClick(func() {
			a.command("todoComplete", map[string]any{"id": todo.ID, "completed": !done})
		})
		check.Children(func() {
			// TODO(mygo 1.0): this switch runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			switch {
			case done:
				// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(16), style.Height(16), style.Radius(8), style.Background(Col(t.blue))).IgnoreInput(true)
				icon60("check", 2, 2, 12, t.onBlue)
			case selected:
				// TODO(mygo 1.0): .Border(Col(t.focus)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(16), style.Height(16), style.Radius(8), style.BorderWidth(1.8), style.BorderColor(Col(t.focus))).IgnoreInput(true)
				// TODO(mygo 1.0): .Background(Col(t.focus)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(5), style.Top(5), style.Width(6), style.Height(6), style.Radius(3), style.Background(Col(t.focus))).IgnoreInput(true)
			default:
				// TODO(mygo 1.0): .Border(AlphaCol(t.muted, .55)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Position(style.Absolute), style.Left(0), style.Top(0), style.Width(16), style.Height(16), style.Radius(8), style.BorderWidth(1.5), style.BorderColor(AlphaCol(t.muted, .55))).IgnoreInput(true)
			}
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
		label60(title, 34, (h-18)/2, 13, titleColor, weight, w-96)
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
		rightLabel60(right, w-58, (h-16)/2, 48, 12, ink, bold)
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

func (a *App) focusCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 16)
	heading60("专注计时", x+20, y+16, 15, t.text, 120)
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
	label60(taskTitle, x+20, y+38, 12, t.secondary, 400, w-40)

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
	a.dial60(t, dialX, dialY, dialSize, fraction, remaining, total)

	presetY := y + 270
	segmented60(t, []string{"15 分", "25 分", "45 分"}, x+18, presetY, w-36, 32, map[int]int{15: 0, 25: 1, 45: 2}[deckMinutes], func(i int) {
		deckMinutes = []int{15, 25, 45}[i]
	})
	if a.extensionEnabled(PageHydration60) {
		switchRow60(t, "结束后提醒喝水", x+20, y+310, w-40, true, func() {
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
	Button60(t, label, x+18, actionY, w-36, 40, label, "", 0, true, func() {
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
	})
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

func (a *App) dial60(t *tokens60, x, y, size float32, fraction float64, value, subtitle string) {
	a.focusRing60(t, x, y, size, fraction)
	centeredWeight60(value, x, y+size/2-26, size, 42, 34, t.text, 600)
	centered60(subtitle, x, y+size/2+18, size, 20, 12, t.secondary, 400)
}

// ---------------------------------------------------------------------------
// Calendar and live status

func (a *App) calendarCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 16)
	a.calendarBody60(t, x, y, w, h)
}

func (a *App) calendarBody60(t *tokens60, x, y, w, h float32) {
	now := a.now60()
	viewMonth := time.Date(now.Year(), now.Month(), 1, 0, 0, 0, 0, now.Location()).AddDate(0, a.calendarMonthOffset60, 0)
	monthLabel := fmt.Sprintf("%d 年 %d 月", viewMonth.Year(), int(viewMonth.Month()))
	heading60(monthLabel, x+20, y+16, 15, t.text, w-120)
	if a.calendarMonthOffset60 != 0 {
		Button60(t, "回到今天", x+w-84, y+12, 68, 28, "回到今天", "", 2, true, func() {
			a.calendarMonthOffset60 = 0
		})
	}

	names := [...]string{"日", "一", "二", "三", "四", "五", "六"}
	cellW := (w - 32) / 7
	for i, name := range names {
		centered60(name, x+16+float32(i)*cellW, y+44, cellW, 18, 12, t.muted, 400)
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
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for day := 1; day <= days; day++ {
		index := offset + day - 1
		row, col := index/7, index%7
		cx := x + 16 + float32(col)*cellW
		cy := gridY + float32(row)*rowH
		today := a.calendarMonthOffset60 == 0 && day == now.Day()
		if today {
			// TODO(mygo 1.0): .Left(cx + cellW/2 - 12) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Top(cy + (rowH-24)/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(cx+cellW/2-12), style.Top(cy+(rowH-24)/2), style.Width(24), style.Height(24), style.Radius(12), style.Background(Col(t.blue))).IgnoreInput(true)
		}
		ink, weight := t.secondary, 400
		if today {
			ink, weight = t.onBlue, 600
		}
		centered60(fmt.Sprintf("%d", day), cx, cy, cellW, rowH, 13, ink, weight)
	}
}

func (a *App) statusCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 16)
	a.statusBody60(t, x, y, w, h)
}

func (a *App) statusBody60(t *tokens60, x, y, w, h float32) {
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
			rule60(t, x+44, y+padY+float32(i)*rowH, w-60)
		}
		a.statusRow60(t, x, y+padY+float32(i)*rowH, w, rowH, kind)
	}
}

func (a *App) statusRow60(t *tokens60, x, y, w, h float32, kind string) {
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
		icon60("memory", x+16, iconTop, 16, t.blue)
		label60("CPU  "+cpu, x+44, textTop, 13, t.text, 500, w/2-38)
		rightLabel60("内存  "+ram, x+w/2, textTop, w/2-16, 13, t.text, false)
	case "weather":
		weather, _ := a.State["weather"].(map[string]any)
		city := stateString(weather, "", "city")
		temp, tok := stateFloat(weather, "temperature")
		edit := ui.ButtonBase().Key("overview-weather-city").Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Cursor(style.CursorPointer)).Label("设置天气城市").Disabled(!a.Connected)
		// TODO(mygo 1.0): this handler changes a.cityPromptAsked, a.cityPrompt, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
		edit.OnClick(func() {
			a.cityPromptAsked = true
			a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		})
		icon60("light_mode", x+16, iconTop, 16, t.orange)
		if city == "" || !tok {
			label, action := "当地天气", "设置城市"
			if configured := a.configuredWeatherCity(); configured != "" {
				label, action = configured+" · 更新中", "更改城市"
				if stateString(weather, "", "error") != "" {
					label, action = "天气获取失败", "重新设置"
				}
			}
			label60(label, x+44, textTop, 13, t.secondary, 400, w-122).IgnoreInput(true)
			rightLabel60(action, x+w-100, textTop, 84, 12, t.blue, false).IgnoreInput(true)
			return
		}
		label60(fmt.Sprintf("%s %d° %s", city, int(math.Round(temp)), weatherLabel60(weather)), x+44, textTop, 13, t.text, 400, w-122).IgnoreInput(true)
		high, hok := stateFloat(weather, "high")
		low, lok := stateFloat(weather, "low")
		right := "实时"
		if hok && lok {
			right = fmt.Sprintf("%d° / %d°", int(math.Round(high)), int(math.Round(low)))
		}
		if stateBool(weather, "stale") {
			right = "待更新"
		}
		rightLabel60(right, x+w-92, textTop+1, 76, 12, t.secondary, false).IgnoreInput(true)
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
		icon60(icon, x+16, iconTop, 16, t.text)
		label60(name, x+44, textTop, 13, t.text, 400, w-128)
		if known {
			ring60(x+w-34, y+(h-18)/2, 18, 2.2, pct/100, ink, t.inset)
			rightLabel60(fmt.Sprintf("%.0f%%", pct), x+w-88, textTop, 46, 13, ink, true)
		} else {
			rightLabel60("—", x+w-66, textTop, 50, 13, t.muted, false)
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
		icon60("eco", x+16, iconTop, 16, t.water)
		label60(fmt.Sprintf("%.0f / %.0f mL", drank, goal), x+44, textTop, 13, t.text, 400, w-146)
		action := fmt.Sprintf("+%.0f mL", serving)
		btn := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(x+w-92), style.Top(y+(h-28)/2), style.Width(76), style.Height(28), style.Radius(8), style.Background(Col(t.control)), style.Cursor(style.CursorPointer), style.Hover(style.Background(Col(mix(t.control, t.text, .06))))).Label("记录喝水")
		btn.OnClick(func() {
			a.command("hydrationRecord", nil)
		})
		btn.Children(func() {
			centered60(action, 0, 0, 76, 28, 12, t.text, 500)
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

func (a *App) layoutEditor60(t *tokens60, w, h float32) {
	const width float32 = 480
	height := min(float32(550), h-32)
	listH := height - 155
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep a.layoutEdit60 in a *ui.Signal and pass it
	dialogBaseCompat(&a.layoutEdit60, a.requestRebuild, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .30)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(width)).Style(style.Height(height))
		modalSurface60(&panel, t)
		panel.Children(func() {
			heading60("自定义概览布局", 26, 22, 20, t.text, 300)
			label60("选择要显示的卡片", 26, 54, 12, t.secondary, 400, 400)
			options := a.overviewOptions60()
			// TODO(mygo 1.0): .Height(listH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.ScrollView().Key("overview-visibility-list").Style(style.Position(style.Absolute), style.Left(24), style.Top(80), style.Width(width-48), style.Height(listH)).Children(func() {
				// TODO(mygo 1.0): .Height(float32(len(options)) * 42) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(style.Width(style.Fill), style.Height(float32(len(options))*42)).Children(func() {
					for i, key := range options {
						rowY := float32(i) * 42
						label := overviewLabel60(key)
						label60(label, 6, rowY+10, 13, t.text, 400, 322)
						on := containsString(a.layoutDraft60, key)
						// TODO(mygo 1.0): toggle60 no longer takes a context: give the key to the element it makes with .Key
						toggle60(t, width-104, rowY+6, on, func() {
							if on {
								a.layoutDraft60 = removeString(a.layoutDraft60, key)
							} else {
								a.layoutDraft60 = append(a.layoutDraft60, key)
							}
						}).Label("显示" + label).Role(ui.RoleCheckBox).Checked(on)
					}
				})
			})
			footer := height - 58
			Button60(t, "恢复默认", 26, footer, 100, 36, "恢复默认", "", 1, true, func() {
				a.layoutDraft60 = append([]string{}, defaultCards60...)
			})
			Button60(t, "取消", 260, footer, 88, 36, "取消", "", 1, true, func() { a.layoutEdit60 = false })
			Button60(t, "保存", 358, footer, 96, 36, "保存", "", 0, true, func() {
				saved := make([]string, 0, len(a.layoutDraft60))
				for _, key := range options {
					if containsString(a.layoutDraft60, key) {
						saved = append(saved, key)
					}
				}
				for _, key := range a.layout.OverviewCards {
					if prefs.ValidPluginKey(key) && !containsString(options, key) {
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
