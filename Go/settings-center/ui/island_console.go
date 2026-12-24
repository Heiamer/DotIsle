// Island control console for the production Shell60 center.
// Daily island controls write immediately through existing settings keys and
// pipe commands. The music layout editor keeps its own Apply step.
package ui

import (
	"fmt"
	"maps"
	"path/filepath"
	"reflect"
	"slices"
	"strings"

	"dotisle/settings/prefs"
	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func (a *App) islandConsolePage(c *ui.Context, x, y, w float32) float32 {
	a.ensureIslandDraft60()
	a.syncIslandNative60(&a.islandDraft)
	if !a.islandGuidePrimed {
		a.islandGuidePrimed = true
		a.islandGuideOpen = true
	}
	t := theme60(&a.Palette)
	const gap float32 = 12
	cursor := y

	cursor = a.islandNowCard(c, &t, x, cursor, w) + gap
	cursor = a.islandActivityCard(c, &t, x, cursor, w) + gap
	cursor = a.islandCapabilityList(c, &t, x, cursor, w) + gap
	cursor = a.islandAppearanceNow(c, &t, x, cursor, w) + gap
	cursor = a.islandModulesGroup20(c, &t, x, cursor, w) + gap
	cursor = a.islandPersistent60(c, &t, x, cursor, w) + gap
	cursor = a.islandMultiMonitor60(c, &t, x, cursor, w) + gap
	cursor = a.islandGestureCard(c, &t, x, cursor, w) + gap
	cursor = a.islandResetRow(c, &t, x, cursor, w)
	return cursor
}

func (a *App) islandNowCard(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	h := float32(248)
	if w < 780 {
		h = 372
	}
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "岛此刻", x+20, y+14, 16, t.text, 160)
	label60(c, a.islandNowSummary(), x+92, y+18, 12, t.secondary, 400, w-112).Clip()

	previewW := w - 40
	controlsX := x + 20
	controlsW := w - 40
	previewX := x + 20
	if w >= 780 {
		previewW = (w - 52) * 0.56
		controlsX = previewX + previewW + 12
		controlsW = w - 32 - previewW - 12
	}
	a.islandPreviewCard60(c, t, previewX, y+42, previewW, 150)
	expand := ui.ButtonBase(c).Key("island-preview-expand").Absolute().
		Left(previewX + 12).Top(y + 168).Width(previewW - 24).Height(18).
		Label("在岛上展开当前活动").Cursor(ui.CursorPointer)
	if expand.Clicked() && a.Connected {
		a.command("expand", nil)
	}

	rowY := y + 44
	if w < 780 {
		rowY = y + 200
	}
	a.islandPrimaryControls(c, t, controlsX, rowY, controlsW)
	return y + h
}

func (a *App) islandPrimaryControls(c *ui.Context, t *tokens60, x, y, w float32) {
	visible := a.State["islandVisible"] != false
	showLabel := "隐藏岛"
	if !visible {
		showLabel = "显示岛"
	}
	Button60(c, t, "显示在屏幕上", x, y, w, 32, showLabel, "", 0, a.Connected, func() {
		a.command("toggleVisibility", nil)
	})
	if !visible {
		label60(c, "找回：点顶部蓝条，或托盘「显示灵动岛」", x, y+34, 12, t.secondary, 400, w).Clip()
	}

	placeY := y + 56
	label60(c, "现在放在哪", x, placeY, 12, t.secondary, 500, w)
	place := a.islandPlacementIndex()
	segmented60(c, t, []string{"顶部", "左侧", "右侧", "任务栏"}, x, placeY+18, w, 30, place, func(i int) {
		a.setIslandPlacement(i)
	})

	dual := a.islandBool("IslandDualSatellite", a.islandDraft.dualSatellite)
	label60(c, "双活卫星岛", x, placeY+56, 13, t.text, 500, w-56)
	toggle60(c.Key("island-dual-now"), t, x+w-44, placeY+54, dual, func() {
		a.writeIslandNow("IslandDualSatellite", !dual)
	}).Label("双活卫星岛")

	hide := a.islandBool("HideIslandWhenFullscreen", true)
	label60(c, "全屏时收起", x, placeY+84, 13, t.text, 500, w-56)
	toggle60(c.Key("island-fullscreen-now"), t, x+w-44, placeY+82, hide, func() {
		a.writeIslandNow("HideIslandWhenFullscreen", !hide)
	}).Label("全屏时收起")
}

func (a *App) islandActivityCard(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	const h float32 = 228
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "当前活动", x+20, y+12, 16, t.text, 140)
	label60(c, "在岛上滚轮也可以切换", x+108, y+16, 12, t.secondary, 400, w-280).Clip()

	activities := a.islandActivityChoices()
	pick := a.islandSelectedActivity(activities)
	chipX := x + 20
	for _, item := range activities {
		item := item
		bw := textWidth60(item.label, 12) + 22
		if chipX+bw > x+w-20 {
			break
		}
		selected := item.id == pick
		btn := ui.ButtonBase(c).Key("island-activity-" + item.id).Absolute().
			Left(chipX).Top(y + 40).Width(bw).Height(26).Radius(13).
			Label("切换到" + item.label).Cursor(ui.CursorPointer)
		if selected {
			btn.Background(Col(t.rowActive))
		} else if btn.Hovered() {
			btn.Background(Col(t.hover))
		}
		if btn.Clicked() {
			a.islandActivityPick = item.id
			a.islandActivityPickBase = stateString(a.State, "", "activeComponent")
			if a.Connected && item.component != "" {
				a.command("islandSelect", item.component)
			}
		}
		ink := t.secondary
		if selected {
			ink = t.blue
		}
		btn.Children(func() {
			centered60(c, item.label, 0, 0, bw, 26, 12, ink, 500).IgnoreInput(true)
		})
		chipX += bw + 8
	}

	bodyY := y + 76
	switch pick {
	case "focus":
		a.islandFocusControls(c, t, x+20, bodyY, w-40)
	case "todos":
		a.islandTodoControls(c, t, x+20, bodyY, w-40)
	case "strip":
		a.islandStripSummary(c, t, x+20, bodyY, w-40)
	case "quota":
		a.islandQuotaControls(c, t, x+20, bodyY, w-40)
	case "calendar":
		a.islandCalendarControls(c, t, x+20, bodyY, w-40)
	case "music":
		a.islandMusicControls(c, t, x+20, bodyY, w-40)
	case "idle":
		a.islandIdleControls(c, t, x+20, bodyY, w-40)
	default:
		a.islandOtherActivityControls(c, t, x+20, bodyY, w-40, pick, activities)
	}
	return y + h
}

type islandActivityChoice struct {
	id, label, component string
}

func (a *App) islandActivityChoices() []islandActivityChoice {
	out := []islandActivityChoice{}
	seen := map[string]bool{}
	add := func(id, label, component string) {
		if seen[id] {
			return
		}
		seen[id] = true
		out = append(out, islandActivityChoice{id, label, component})
	}
	raw := []any{}
	nativeComponents := false
	if value, ok := a.State["components"]; ok {
		switch list := value.(type) {
		case []any:
			raw, nativeComponents = list, true
		case []string:
			for _, id := range list {
				raw = append(raw, id)
			}
			nativeComponents = true
		}
	}
	for _, item := range raw {
		id, _ := item.(string)
		switch {
		case id == "music" || strings.HasPrefix(id, "music"):
			add("music", "音乐", id)
		case strings.HasPrefix(id, "timer"):
			add("focus", "专注", id)
		case id == "todos":
			add("todos", "待办", id)
		case id == "resident":
			add("strip", "小条", id)
		case id == "quota":
			add("quota", "额度", id)
		case id == "calendar":
			add("calendar", "日程", id)
		case id == "shelf:main":
			add("shelf", "暂存架", id)
		case id == "clipboard:main":
			add("clipboard", "剪贴板", id)
		case id == "inbox:main":
			add("inbox", "收件箱", id)
		case strings.HasPrefix(id, "ai_session"):
			add("ai_session", "AI 会话", id)
		case strings.HasPrefix(id, "plugincard:"):
			add("plugincard", "插件卡片", id)
		case strings.HasPrefix(id, "plugin:"):
			add(id, "插件", id)
		case strings.HasPrefix(id, "api:"):
			add(id, "扩展", id)
		case strings.HasPrefix(id, "practice:"):
			add("practice", "手势练习", id)
		case id != "":
			add(id, "扩展活动", id)
		}
	}
	// Older unit fixtures omit the native component list. Only in that case
	// synthesize candidates from local state; real snapshots stay authoritative
	// because islandSelect rejects components the native core did not publish.
	if !nativeComponents {
		if a.hasTrack() {
			add("music", "音乐", "music")
		}
		if timer, ok := a.currentGoTimer60(); ok {
			component := "timer"
			if timer.ID != "" {
				component = "timer:" + timer.ID
			}
			add("focus", "专注", component)
		}
		if a.leafBool("TodoIslandEnabled", true) && a.pendingTodoCount() > 0 {
			add("todos", "待办", "todos")
		}
	}
	if len(out) == 0 {
		add("idle", "空闲", "")
	}
	return out
}

func (a *App) islandSelectedActivity(choices []islandActivityChoice) string {
	active := stateString(a.State, "", "activeComponent")
	if a.islandActivityPick != "" && a.islandActivityPickBase == active {
		for _, item := range choices {
			if item.id == a.islandActivityPick {
				return item.id
			}
		}
	}
	for _, item := range choices {
		if item.component == active && active != "" {
			return item.id
		}
	}
	want := ""
	switch {
	case strings.HasPrefix(active, "timer"):
		want = "focus"
	case active == "todos":
		want = "todos"
	case active == "resident":
		want = "strip"
	case active == "quota":
		want = "quota"
	case active == "calendar":
		want = "calendar"
	case active == "music":
		want = "music"
	case active == "shelf:main":
		want = "shelf"
	case active == "clipboard:main":
		want = "clipboard"
	case active == "inbox:main":
		want = "inbox"
	case strings.HasPrefix(active, "ai_session"):
		want = "ai_session"
	case strings.HasPrefix(active, "plugincard:"):
		want = "plugincard"
	case strings.HasPrefix(active, "practice:"):
		want = "practice"
	case strings.HasPrefix(active, "plugin:"):
		want = active
	case strings.HasPrefix(active, "api:"):
		want = active
	}
	for _, item := range choices {
		if item.id == want && want != "" {
			return item.id
		}
	}
	if len(choices) > 0 {
		return choices[0].id
	}
	return "idle"
}

func (a *App) islandMusicControls(c *ui.Context, t *tokens60, x, y, w float32) {
	status, pill := a.musicStatus60()
	title := a.trackTitle()
	if !a.hasTrack() {
		title = "当前没有播放歌曲"
	}
	label60(c, status+" · "+pill, x, y, 12, t.secondary, 500, w-160).Clip()
	heading60(c, title, x, y+18, 16, t.text, w-160).Clip()
	artist := a.trackArtist()
	if line := stateString(a.lyricFrame(), "", "currentLine"); line != "" {
		artist = line
	}
	label60(c, artist, x, y+42, 12, t.secondary, 400, w-200).Clip()

	dur, _ := stateFloat(a.State, "duration")
	pos := a.interpolatedPosition()
	frac := 0.0
	if dur > 0 {
		frac = clamp01(pos / dur)
	}
	canSeek := a.hasTrack() && a.Connected && a.State["canSeek"] == true && dur > 0
	a.overviewSeekbar60(c, t, x, y+64, max(120, w-220), 18, frac, canSeek, func(f float64) {
		a.command("media", map[string]any{"action": "seek", "seconds": f * dur})
	})

	playing := a.hasTrack() && a.playing()
	toggle := "继续播放"
	if playing {
		toggle = "暂停播放"
	}
	bx := x + w - 196
	for _, ctrl := range []struct {
		label, action string
		primary       bool
	}{
		{"上一首", "previous", false},
		{toggle, "toggle", true},
		{"下一首", "next", false},
	} {
		ctrl := ctrl
		kind := 1
		if ctrl.primary {
			kind = 0
		}
		Button60(c, t, ctrl.label, bx, y+96, 60, 32, ctrl.label, "", kind, a.Connected && a.hasTrack(), func() {
			a.command("media", map[string]any{"action": ctrl.action})
		})
		bx += 66
	}
	Button60(c, t, "歌词与播放器", x, y+96, 112, 32, "歌词与播放器", "", 2, true, func() {
		a.openSettings(132)
	})
}

func (a *App) islandFocusControls(c *ui.Context, t *tokens60, x, y, w float32) {
	timer, ok := a.currentGoTimer60()
	if !ok {
		label60(c, "还没有进行中的专注。", x, y+8, 14, t.text, 500, w)
		Button60(c, t, "开始专注", x, y+40, 112, 34, "开始专注", "", 0, a.Connected, func() {
			a.command("timerCreate", a.quickFocusValue())
		})
		Button60(c, t, "打开专注与待办", x+124, y+40, 140, 34, "打开专注与待办", "", 1, true, func() {
			a.navigate(PageFocus60)
		})
		return
	}
	heading60(c, timer.clock(), x, y, 22, t.text, 180)
	label60(c, timer.subtitle(), x, y+30, 12, t.secondary, 400, w).Clip()
	action := timer.primaryAction()
	label := map[string]string{"pause": "暂停", "resume": "继续", "next": "下一阶段", "restart": "重新开始"}[action]
	if label == "" {
		label = "继续"
	}
	Button60(c, t, "岛上"+label, x, y+64, 100, 34, label, "", 0, a.Connected, func() {
		a.timerAction(timer.ID, action)
	})
	Button60(c, t, "结束专注", x+112, y+64, 88, 34, "结束", "", 1, a.Connected, func() {
		a.timerAction(timer.ID, "delete")
	})
	Button60(c, t, "打开专注与待办", x+212, y+64, 140, 34, "打开专注与待办", "", 2, true, func() {
		a.navigate(PageFocus60)
	})
}

func (a *App) islandTodoControls(c *ui.Context, t *tokens60, x, y, w float32) {
	date, _ := a.todoNow()
	shown := 0
	for _, todo := range a.todayTodos60() {
		if todoDone(todo, date) {
			continue
		}
		todo := todo
		ry := y + float32(shown)*36
		label60(c, todo.Title, x, ry+6, 13, t.text, 500, w-120).Clip()
		Button60(c, t, "完成"+todo.ID, x+w-96, ry, 96, 30, "完成", "", 1, a.Connected, func() {
			a.command("todoComplete", map[string]any{"id": todo.ID, "completed": true})
		})
		shown++
		if shown == 3 {
			break
		}
	}
	if shown == 0 {
		label60(c, "今天没有未完成待办。", x, y+8, 14, t.text, 500, w)
	}
	Button60(c, t, "新建待办", x, y+112, 100, 32, "新建待办", "add", 0, true, func() {
		a.openTodoDialog("")
	})
	Button60(c, t, "打开完整清单", x+112, y+112, 120, 32, "打开完整清单", "", 1, true, func() {
		a.navigate(PageFocus60)
	})
}

func (a *App) islandQuotaControls(c *ui.Context, t *tokens60, x, y, w float32) {
	state, settings := a.quotaState60()
	if settings["enabled"] == true {
		readings := quotaReadings60(state)
		label60(c, "AI 额度监控运行中", x, y+8, 14, t.text, 500, w)
		label60(c, fmt.Sprintf("已接入 %d 个来源 · 低余额时会提醒", len(readings)), x, y+32, 12, t.secondary, 400, w).Clip()
		Button60(c, t, "打开 AI 额度", x, y+64, 128, 34, "打开 AI 额度", "", 0, true, func() {
			a.navigate(PageQuota60)
		})
		return
	}
	label60(c, "AI 额度扩展未启用", x, y+8, 14, t.text, 500, w)
	label60(c, "启用并接入来源后，额度环和低余额提醒会出现在岛上。", x, y+32, 12, t.secondary, 400, w).Clip()
	Button60(c, t, "去扩展管理", x, y+64, 128, 34, "去启用", "", 0, true, func() {
		a.openSettings(tabExtensions)
	})
}

func (a *App) islandCalendarControls(c *ui.Context, t *tokens60, x, y, w float32) {
	state, settings := a.calendarState60()
	if settings["enabled"] == true {
		upcoming := calendarList60(state, "upcomingEvents")
		title := "日历日程同步中"
		if len(upcoming) > 0 {
			if summary := stateString(upcoming[0], "", "summary"); summary != "" {
				title = summary
			}
		}
		label60(c, title, x, y+8, 14, t.text, 500, w).Clip()
		label60(c, fmt.Sprintf("即将到来 %d 项 · 临近日程会在岛上倒计时", len(upcoming)), x, y+32, 12, t.secondary, 400, w).Clip()
		Button60(c, t, "打开日历同步", x, y+64, 128, 34, "打开日历同步", "", 0, true, func() {
			a.navigate(PageCalendar60)
		})
		return
	}
	label60(c, "日历同步未启用", x, y+8, 14, t.text, 500, w)
	label60(c, "订阅或导入日历后，临近日程会出现在岛上。", x, y+32, 12, t.secondary, 400, w).Clip()
	Button60(c, t, "去扩展管理", x, y+64, 128, 34, "去启用", "", 0, true, func() {
		a.openSettings(tabExtensions)
	})
}

func (a *App) islandOtherActivityControls(c *ui.Context, t *tokens60, x, y, w float32, id string, choices []islandActivityChoice) {
	title := "扩展活动"
	for _, item := range choices {
		if item.id == id {
			title = item.label
			break
		}
	}
	label60(c, "岛正在显示："+title, x, y+8, 14, t.text, 500, w).Clip()
	label60(c, "这类活动由原生岛或扩展提供，展开后可查看实时内容。", x, y+32, 12, t.secondary, 400, w).Clip()
	Button60(c, t, "在岛上展开当前活动", x, y+64, 152, 34, "在岛上展开", "", 0, a.Connected, func() {
		a.command("expand", nil)
	})
}

func (a *App) islandStripSummary(c *ui.Context, t *tokens60, x, y, w float32) {
	cfg := a.persistentConfigSnapshot()
	mode := persistentStr(cfg, "mode", "active_only")
	status := "小条已关闭"
	if mode != "active_only" {
		status = "小条显示中 · " + strings.Join(enabledStripLabels(cfg), "、")
	}
	label60(c, status, x, y+8, 14, t.text, 500, w).Clip()
	label60(c, "空闲时屏幕上还显示什么，在下方小条卡片里改。", x, y+36, 12, t.secondary, 400, w).Clip()
}

func (a *App) islandIdleControls(c *ui.Context, t *tokens60, x, y, w float32) {
	label60(c, "岛在等待下一件事", x, y+8, 15, t.text, 500, w)
	Button60(c, t, "开始专注", x, y+44, 112, 34, "开始专注", "", 0, a.Connected, func() {
		a.command("timerCreate", a.quickFocusValue())
	})
	Button60(c, t, "记一条待办", x+124, y+44, 120, 34, "记一条待办", "", 1, true, func() {
		a.openTodoDialog("")
	})
	Button60(c, t, "歌词与播放器", x+256, y+44, 120, 34, "歌词与播放器", "", 2, true, func() {
		a.openSettings(132)
	})
}

func (a *App) islandCapabilityList(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	cursor := couiCategory60(c, t, "岛能做什么", x, y, w)
	rows := a.islandCapabilities()
	const rowH float32 = 64
	cardH := float32(len(rows))*rowH + 8
	card60(c, t, x, cursor, w, cardH, themes.RadiusCard60)
	for i, row := range rows {
		row := row
		ry := cursor + 4 + float32(i)*rowH
		if i > 0 {
			rule60(c, t, x+20, ry, w-40)
		}
		label60(c, row.name, x+20, ry+10, 14, t.text, 500, w-220).Clip()
		label60(c, row.detail, x+20, ry+32, 12, t.secondary, 400, w-220).Clip()
		rightLabel60(c, row.status, x+w-210, ry+12, 110, 12, t.secondary, false)
		if row.toggle != nil {
			toggle60(c.Key("cap-"+row.id), t, x+w-64, ry+20, row.on, row.toggle).Label(row.name)
		} else if row.action != nil {
			Button60(c, t, row.actionLabel, x+w-108, ry+16, 88, 32, row.actionLabel, "", 1, true, row.action)
		}
	}
	return cursor + cardH
}

type islandCapability struct {
	id, name, detail, status, actionLabel string
	on                                    bool
	toggle                                func()
	action                                func()
}

func (a *App) islandCapabilities() []islandCapability {
	todoOn := a.leafBool("TodoIslandEnabled", true)
	notifyOn := a.leafBool("NotificationsEnabled", true)
	codeOn := a.leafBool("VerificationCodeEnabled", true)
	deviceOn := a.leafBool("DeviceRemindersEnabled", true)
	stripOn := persistentStr(a.persistentConfigSnapshot(), "mode", "active_only") != "active_only"
	hintsOn := a.leafBool("SystemStateHintsEnabled", true)
	shelfOn := a.leafBool("FileShelfEnabled", true) || a.leafBool("ClipboardHistoryEnabled", false)
	quotaState, quotaSettings := a.quotaState60()
	quotaOn := quotaSettings["enabled"] == true
	_, calSettings := a.calendarState60()
	calOn := calSettings["enabled"] == true
	mailOn := a.extensionEnabled(PageMail60)
	hydrationOn := a.extensionEnabled(PageHydration60)
	sedentaryOn := a.extensionEnabled(PageSedentary60)
	healthOn := hydrationOn || sedentaryOn
	widgetsOn := a.extensionEnabled(PageWidgets)
	msgCount := 0
	for _, key := range []string{wechatHintsKey, "FeishuMessageHintsEnabled", "DingTalkMessageHintsEnabled", "WeComMessageHintsEnabled"} {
		def := key != wechatHintsKey
		if a.leafBool(key, def) {
			msgCount++
		}
	}
	plugins := 0
	for _, plugin := range a.plugins() {
		if plugin["enabled"] == true {
			plugins++
		}
	}
	musicStatus := "等待播放器"
	if a.hasTrack() && a.playing() {
		musicStatus = "正在播放"
	} else if a.hasTrack() {
		musicStatus = "已暂停"
	}
	focusStatus := "未开始"
	if timer, ok := a.currentGoTimer60(); ok {
		focusStatus = "专注中 " + timer.clock()
		if !timer.Running {
			focusStatus = "已暂停 " + timer.clock()
		}
	}
	todoStatus := "上岛已关"
	if todoOn {
		todoStatus = fmt.Sprintf("上岛已开 · %d 项未完成", a.pendingTodoCount())
	}
	notifyStatus := "已关"
	if notifyOn {
		notifyStatus = "已开"
		if codeOn {
			notifyStatus = "已开 · 验证码已开"
		}
	}
	stripStatus := "已关"
	if stripOn {
		stripStatus = "已开 · " + strings.Join(enabledStripLabels(a.persistentConfigSnapshot()), "、")
	}
	place := []string{"顶部", "左侧", "右侧", "任务栏"}[a.islandPlacementIndex()]
	hintPlace := "岛内"
	if a.islandString("SystemStateHintPlacement", "Island") == "Bottom" {
		hintPlace = "屏幕下方"
	}
	quotaStatus := "未启用 · 去扩展管理"
	if quotaOn {
		connected := 0
		if quotaState != nil {
			connected = len(quotaReadings60(quotaState))
		}
		quotaStatus = fmt.Sprintf("已接入 %d 个来源", connected)
	}
	calStatus := "未启用 · 去扩展管理"
	if calOn {
		calStatus = "已启用"
	}
	mailStatus := "未启用 · 去扩展管理"
	if mailOn && len(a.mail.accounts) > 0 {
		mailStatus = fmt.Sprintf("已连 %d 个邮箱", len(a.mail.accounts))
	} else if mailOn {
		mailStatus = "已启用 · 未连接"
	}
	healthStatus := "未启用 · 去扩展管理"
	if healthOn {
		healthStatus = "已启用"
	}
	widgetStatus := fmt.Sprintf("已添加 %d 个", a.widgetCount())
	if !widgetsOn {
		widgetStatus = "未启用 · 去扩展管理"
	}

	return []islandCapability{
		{id: "music", name: "音乐与歌词", detail: "封面、歌词和播控出现在岛上", status: musicStatus, actionLabel: "歌词", action: func() { a.openSettings(1) }},
		{id: "focus", name: "专注计时", detail: "番茄钟、倒计时、秒表、流程显示在岛上", status: focusStatus, actionLabel: "编辑", action: func() { a.navigate(PageFocus60) }},
		{id: "todos", name: "待办", detail: "有未完成事项时可在岛上打开清单", status: todoStatus, on: todoOn, toggle: func() { a.writeIslandNow("TodoIslandEnabled", !todoOn) }},
		{id: "devices", name: "设备连接", detail: "耳机、鼠标、手柄连上时弹出电量", status: onOff(deviceOn), on: deviceOn, toggle: func() { a.writeIslandNow("DeviceRemindersEnabled", !deviceOn) }},
		{id: "notify", name: "通知与验证码", detail: "Windows 通知和验证码出现在岛上", status: notifyStatus, on: notifyOn, toggle: func() { a.writeIslandNow("NotificationsEnabled", !notifyOn) }},
		{id: "code", name: "验证码上岛", detail: "识别通知中的验证码，展开后可复制", status: onOff(codeOn), on: codeOn, toggle: func() { a.writeIslandNow("VerificationCodeEnabled", !codeOn) }},
		{id: "messages", name: "消息提示", detail: "飞书、钉钉、企微等新消息提醒", status: fmt.Sprintf("已开 %d 项", msgCount), actionLabel: "筛选", action: func() { a.openSettings(2) }},
		{id: "strip", name: "屏幕小条", detail: "空闲时在屏幕上保留一排信息", status: stripStatus, on: stripOn, toggle: func() { a.setStripVisible(!stripOn) }},
		{id: "dock", name: "侧边与任务栏", detail: "拖到屏边或嵌入任务栏", status: "当前：" + place},
		{id: "hints", name: "系统状态提示", detail: "大小写、麦克风、触控板", status: hintPlace, on: hintsOn, toggle: func() { a.writeIslandNow("SystemStateHintsEnabled", !hintsOn) }},
		{id: "shelf", name: "文件与剪贴板", detail: "拖到岛上的暂存架、剪贴板历史", status: onOff(shelfOn), actionLabel: "设置", action: func() { a.openSettings(tabShelfClipboardInbox) }},
		{id: "quota", name: "AI 额度", detail: "额度环和低余额提醒", status: quotaStatus, actionLabel: quotaAction(quotaOn), action: func() {
			if quotaOn {
				a.navigate(PageQuota60)
			} else {
				a.openSettings(tabExtensions)
			}
		}},
		{id: "calendar", name: "日历日程", detail: "临近日程在岛上倒计时", status: calStatus, actionLabel: quotaAction(calOn), action: func() {
			if calOn {
				a.navigate(PageCalendar60)
			} else {
				a.openSettings(tabExtensions)
			}
		}},
		{id: "mail", name: "邮箱验证码", detail: "新邮件验证码上岛", status: mailStatus, actionLabel: quotaAction(mailOn), action: func() {
			if mailOn {
				a.navigate(PageMail60)
			} else {
				a.openSettings(tabExtensions)
			}
		}},
		{id: "health", name: "喝水与久坐", detail: "到点在岛上提醒", status: healthStatus, actionLabel: quotaAction(healthOn), action: func() {
			if hydrationOn {
				a.navigate(PageHydration60)
			} else if sedentaryOn {
				a.navigate(PageSedentary60)
			} else {
				a.openSettings(tabExtensions)
			}
		}},
		{id: "plugins", name: "插件卡片", detail: "插件把内容放到岛、概览或桌面", status: fmt.Sprintf("已启用 %d 个", plugins), actionLabel: "打开", action: func() { a.navigate(PagePlugins) }},
		{id: "widgets", name: "桌面组件", detail: "把同类信息放到桌面，而不是岛上", status: widgetStatus, actionLabel: quotaAction(widgetsOn), action: func() {
			if widgetsOn {
				a.navigate(PageWidgets)
			} else {
				a.openSettings(tabExtensions)
			}
		}},
	}
}

func (a *App) islandAppearanceNow(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	cursor := couiCategory60(c, t, "形态与外观", x, y, w)
	const h float32 = 292
	card60(c, t, x, cursor, w, h, themes.RadiusCard60)
	label60(c, "顶部形态", x+20, cursor+16, 14, t.text, 500, 120)
	// The native core retired Mini and normalizes IslandSizeMode to Classic.
	// Keep this row read-only instead of offering a choice that cannot apply.
	rightLabel60(c, "标准悬浮岛", x+w-180, cursor+16, 160, 13, t.secondary, true)
	gap := clampF64(a.islandFloat("IslandTopGap", a.islandDraft.topGap), 0, 24)
	label60(c, "顶部悬空距", x+20, cursor+56, 14, t.text, 500, 140)
	rightLabel60(c, fmt.Sprintf("%.0f px", gap), x+w-80, cursor+56, 60, 13, t.secondary, false)
	slider60(c, t, "island-top-gap-now", x+20, cursor+80, w-40, 24, gap, 0, 24, func(value float64) {
		a.writeIslandNow("IslandTopGap", mathRound(value))
	})
	radius := clampRadius60(a.islandFloat("MotionRadius", a.islandDraft.cornerRadius))
	label60(c, "展开卡片圆角", x+20, cursor+112, 14, t.text, 500, 140)
	rightLabel60(c, fmt.Sprintf("%.0f px", radius), x+w-80, cursor+112, 60, 13, t.secondary, false)
	slider60(c, t, "island-corner-now", x+20, cursor+136, w-40, 24, radius, 8, 48, func(value float64) {
		a.writeIslandNow("MotionRadius", mathRound(value))
	})
	material := materialSelectedValue60(a.settings(), "IslandMaterial", islandMaterialDefaults60["IslandMaterial"])
	matIdx := 0
	for i, opt := range materialOptions {
		if opt[1] == material {
			matIdx = i
		}
	}
	label60(c, "材质", x+20, cursor+172, 14, t.text, 500, 80)
	segmented60(c, t, []string{"玄墨水晶", "耀光玻璃", "亚克力"}, x+108, cursor+166, min(float32(360), w-128), 32, matIdx, func(i int) {
		value := materialOptions[i][1]
		a.writeIslandNow("IslandMaterial", value)
		a.writeIslandNow("ClassicCapsuleMaterial", value)
	})
	opacity := clampF64(a.islandFloat("IslandOpacity", 100), 25, 100)
	label60(c, "整体透明度", x+20, cursor+214, 14, t.text, 500, 140)
	rightLabel60(c, fmt.Sprintf("%.0f%%", opacity), x+w-80, cursor+214, 60, 13, t.secondary, false)
	slider60(c, t, "island-opacity-now", x+20, cursor+238, w-40, 24, opacity, 25, 100, func(value float64) {
		a.writeIslandNow("IslandOpacity", mathRound(value))
	})
	Button60(c, t, "更多外观", x+20, cursor+h+8, 96, 30, "更多外观", "", 2, true, func() { a.openSettings(128) })
	Button60(c, t, "布局编辑器", x+124, cursor+h+8, 108, 30, "布局编辑器", "", 2, true, func() { a.openSettings(TabLayoutEditor) })
	return cursor + h + 46
}

func (a *App) islandGestureCard(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	if !a.islandGuideOpen {
		const h float32 = 48
		card60(c, t, x, y, w, h, themes.RadiusCard60)
		label60(c, "手势：展开 · 滚轮 · 拖边 · 右键隐藏", x+20, y+15, 13, t.text, 500, w-220).Clip()
		Button60(c, t, "展开手势", x+w-196, y+8, 84, 32, "展开手势", "", 1, true, func() { a.islandGuideOpen = true })
		Button60(c, t, "在岛上试", x+w-104, y+8, 84, 32, "在岛上试", "", 0, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		return y + h
	}
	const h float32 = 168
	card60(c, t, x, y, w, h, themes.RadiusCard60)
	heading60(c, "在岛上可以这样用", x+20, y+14, 15, t.text, w-220)
	Button60(c, t, "收起手势", x+w-196, y+12, 84, 32, "收起手势", "", 1, true, func() { a.islandGuideOpen = false })
	Button60(c, t, "在岛上试", x+w-104, y+12, 84, 32, "在岛上试", "", 0, true, func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	steps := []string{
		"点击或悬停，展开当前活动",
		"滚轮切换音乐、专注、待办等活动",
		"拖到左/右屏边，变成侧边歌词岛",
		"收起时右键隐藏；到托盘或蓝条找回。岛上没有右键菜单",
	}
	for i, step := range steps {
		label60(c, fmt.Sprintf("%d  %s", i+1, step), x+20, y+52+float32(i)*26, 13, t.secondary, 400, w-40).Clip()
	}
	return y + h
}

func (a *App) islandResetRow(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	label := "恢复岛的默认外观"
	if a.islandResetArmed {
		label = "确认恢复默认外观"
	}
	Button60(c, t, label, x, y, 180, 34, label, "", 1, true, func() {
		if !a.islandResetArmed {
			a.islandResetArmed = true
			return
		}
		a.islandResetArmed = false
		a.writeIslandNow("IslandTopGap", 3.0)
		a.writeIslandNow("MotionRadius", 30.0)
		a.writeIslandNow("IslandDualSatellite", true)
		a.writeIslandNow("HideIslandWhenFullscreen", true)
		a.writeIslandNow("IslandMaterial", "SmokedCrystal")
		a.writeIslandNow("ClassicCapsuleMaterial", "SmokedCrystal")
		a.writeIslandNow("IslandOpacity", 100.0)
	})
	return y + 42
}

func (a *App) islandHeaderConsole(c *ui.Context, t *tokens60, right float32) {
	visible := a.State["islandVisible"] != false
	label := "隐藏岛"
	if !visible {
		label = "显示岛"
	}
	Button60(c, t, "顶栏显示岛", right-196, 14, 88, 32, label, "", 0, a.Connected, func() {
		a.command("toggleVisibility", nil)
	})
	Button60(c, t, "练习手势", right-100, 14, 92, 32, "练习手势", "", 1, true, func() {
		a.startGestureTutorial()
		a.Refresh()
	})
}

func (a *App) islandSettingsBanner(c *ui.Context, p *Palette, x, y, w float32, topic string) float32 {
	if !a.Shell60 {
		return y
	}
	s := &p.Scheme
	settingCard(c, x, y, w, 56, s.Container)
	Label(c, "这项会改变岛上的"+topic+"。", x+16, y+18, 13, s.OnSurface, false, w-140)
	Button(c, p, "返回灵动岛", x+w-116, y+12, 100, 32, "返回灵动岛", "", true, true, func() {
		a.closeSettings()
		a.navigate(PageIsland60)
	})
	return y + 68
}

func (a *App) islandDailySummary(c *ui.Context, p *Palette, x, y, w float32, title, detail string) float32 {
	return leafAction(c, p, x, y, w, title, detail, "去灵动岛", func() {
		a.closeSettings()
		a.navigate(PageIsland60)
	})
}

func (a *App) islandModuleOn(key string) bool {
	switch key {
	case "devices":
		return a.leafBool("DeviceRemindersEnabled", true)
	case "verification":
		return a.leafBool("VerificationCodeEnabled", true)
	case "quota":
		_, settings := a.quotaState60()
		return settings["enabled"] == true
	}
	return a.islandDraft.modules[key]
}

func (a *App) writeIslandModule(key string, on bool) {
	switch key {
	case "devices":
		a.writeIslandNow("DeviceRemindersEnabled", on)
	case "verification":
		a.writeIslandNow("VerificationCodeEnabled", on)
	case "quota":
		a.writeIslandQuota(on)
	}
}

func (a *App) writeIslandQuota(on bool) {
	a.ensureIslandDraft60()
	oldDraft := cloneIslandDraft60(a.islandDraft)
	draft := a.islandDraft
	draft.modules = map[string]bool{}
	for key, value := range a.islandDraft.modules {
		draft.modules[key] = value
	}
	draft.modules["quota"] = on
	payload, send, failure := a.quotaApply60(draft)
	if failure != "" {
		a.pushToast(failure)
		return
	}
	if !send {
		return
	}
	quota, _ := a.State["aiQuota"].(map[string]any)
	settings, _ := quota["settings"].(map[string]any)
	if settings == nil {
		a.pushToast("AI 额度（缺少当前设置快照，未提交）")
		return
	}
	oldEnabled, hadEnabled := settings["enabled"]
	seq := a.nextIslandWriteSeq("aiQuotaConfigure")
	settings["enabled"] = on
	a.islandDraft.modules["quota"] = on
	a.saveIslandEditorNow()
	rollback := func() {
		if a.islandWriteSeq["aiQuotaConfigure"] != seq {
			return
		}
		quota, _ := a.State["aiQuota"].(map[string]any)
		settings, _ := quota["settings"].(map[string]any)
		if settings != nil {
			if current, has := settings["enabled"]; has && current == on {
				if hadEnabled {
					settings["enabled"] = oldEnabled
				} else {
					delete(settings, "enabled")
				}
			} else if hadEnabled != has || (has && current != oldEnabled) {
				return
			}
		}
		a.islandDraft.modules["quota"] = oldDraft.modules["quota"]
		a.islandDraft.native.quotaEnabled = oldDraft.native.quotaEnabled
		a.islandDraft.native.quotaKnown = oldDraft.native.quotaKnown
		a.saveIslandEditorNow()
		a.Refresh()
	}
	if a.onCommand != nil {
		a.onCommand("aiQuotaConfigure", payload)
		return
	}
	if a.onRequest != nil {
		reply, err := a.onRequest("aiQuotaConfigure", payload)
		a.applyCommandReply("aiQuotaConfigure", reply, err)
		if err != nil || reply["success"] != true {
			rollback()
		}
		return
	}
	if a.Win == nil && a.onAsyncRequest == nil {
		return
	}
	a.startAsync(func() {
		reply, err := a.requestIslandAsync("aiQuotaConfigure", payload)
		a.applyAsync(func() {
			a.applyCommandReply("aiQuotaConfigure", reply, err)
			if err != nil || reply["success"] != true {
				rollback()
			}
		})
	}, func(any) {
		a.applyAsync(func() {
			rollback()
			a.pushToast("执行命令时发生内部异常，请重试。")
		})
	})
}

func (a *App) saveIslandEditorNow() {
	if a.Data == "" {
		return
	}
	d := a.islandDraft
	_ = prefs.SaveIslandEditor(filepath.Join(a.Data, "island-editor.json"), prefs.IslandEditor{
		TopGap:               d.topGap,
		ExpandedCornerRadius: d.cornerRadius,
		DualSatellite:        d.dualSatellite,
		ModuleOrder:          d.order,
		ModuleVisibility:     d.modules,
	})
}

func (a *App) ensureIslandSettings60() map[string]any {
	if a.State == nil {
		a.State = map[string]any{}
	}
	settings, _ := a.State["settings"].(map[string]any)
	if settings == nil {
		settings = map[string]any{}
		a.State["settings"] = settings
	}
	return settings
}

func (a *App) nextIslandWriteSeq(key string) uint64 {
	if a.islandWriteSeq == nil {
		a.islandWriteSeq = map[string]uint64{}
	}
	a.islandWriteSeq[key]++
	return a.islandWriteSeq[key]
}

func cloneIslandDraft60(d islandDraft60) islandDraft60 {
	d.modules = maps.Clone(d.modules)
	d.order = slices.Clone(d.order)
	d.native.order = slices.Clone(d.native.order)
	return d
}

type islandSettingPrevious60 struct {
	key          string
	had          bool
	value        any
	motionHad    bool
	motionValue  any
	motionWasMap bool
	radiusHad    bool
	radius       any
}

func captureIslandSetting60(settings map[string]any, key string) islandSettingPrevious60 {
	prev := islandSettingPrevious60{key: key}
	prev.value, prev.had = settings[key]
	if key == "MotionRadius" {
		prev.motionValue, prev.motionHad = settings["Motion"]
		if motion, ok := prev.motionValue.(map[string]any); ok {
			prev.motionWasMap = true
			prev.radius, prev.radiusHad = motion["Radius"]
		}
	}
	return prev
}

// sanitizeIslandWrite60 mirrors the native update contract. Clamping here keeps
// optimistic local state identical to what the native core can accept.
func sanitizeIslandWrite60(key string, value any) any {
	switch key {
	case "IslandSizeMode":
		return "Classic"
	case "IslandTopGap":
		if n, ok := numeric60(value); ok {
			return mathRound(clampF64(n, 0, 24))
		}
	case "MotionRadius":
		if n, ok := numeric60(value); ok {
			return clampRadius60(mathRound(n))
		}
	case "IslandOpacity":
		if n, ok := numeric60(value); ok {
			return mathRound(clampF64(n, 25, 100))
		}
	case "IslandModuleOrder":
		if order, ok := value.([]string); ok {
			return sanitizeModuleOrder60(order)
		}
	case "IslandMaterial", "ClassicCapsuleMaterial":
		if material, ok := value.(string); ok {
			return normalizeIslandMaterialValue60(material)
		}
	}
	return value
}

func (a *App) rollbackIslandNow(key string, optimistic any, prev islandSettingPrevious60, oldDraft islandDraft60, seq uint64) bool {
	if a.islandWriteSeq[key] != seq {
		return false
	}
	settings := a.ensureIslandSettings60()
	matchesOptimistic := false
	if key == "MotionRadius" {
		motion, ok := settings["Motion"].(map[string]any)
		if ok && reflect.DeepEqual(motion["Radius"], optimistic) {
			matchesOptimistic = true
		} else if prev.motionHad {
			if prev.motionWasMap {
				if !ok {
					return false
				}
				radius, has := motion["Radius"]
				if has != prev.radiusHad || (has && !reflect.DeepEqual(radius, prev.radius)) {
					return false
				}
			} else if current, has := settings["Motion"]; !has || !reflect.DeepEqual(current, prev.motionValue) {
				return false
			}
		} else if _, has := settings["Motion"]; has {
			return false
		}
	} else {
		current, has := settings[key]
		if has && reflect.DeepEqual(current, optimistic) {
			matchesOptimistic = true
		} else if has != prev.had || (has && !reflect.DeepEqual(current, prev.value)) {
			return false
		}
	}
	if matchesOptimistic {
		if prev.had {
			settings[key] = prev.value
		} else {
			delete(settings, key)
		}
		if key == "MotionRadius" {
			if !prev.motionHad {
				delete(settings, "Motion")
			} else if prev.motionWasMap {
				if motion, ok := settings["Motion"].(map[string]any); ok {
					if prev.radiusHad {
						motion["Radius"] = prev.radius
					} else {
						delete(motion, "Radius")
					}
				}
			} else {
				settings["Motion"] = prev.motionValue
			}
		}
	}
	d := a.islandDraft
	switch key {
	case "IslandSizeMode":
		d.sizeMode = oldDraft.sizeMode
		d.native.sizeMode, d.native.sizeKnown = oldDraft.native.sizeMode, oldDraft.native.sizeKnown
	case "IslandTopGap":
		d.topGap = oldDraft.topGap
		d.native.topGap, d.native.gapKnown = oldDraft.native.topGap, oldDraft.native.gapKnown
	case "MotionRadius":
		d.cornerRadius = oldDraft.cornerRadius
		d.native.cornerRadius, d.native.radiusKnown = oldDraft.native.cornerRadius, oldDraft.native.radiusKnown
	case "IslandDualSatellite":
		d.dualSatellite = oldDraft.dualSatellite
		d.native.dualSatellite, d.native.dualKnown = oldDraft.native.dualSatellite, oldDraft.native.dualKnown
	case "HideIslandWhenFullscreen":
		d.hideFullscreen = oldDraft.hideFullscreen
		d.native.hideFullscreen, d.native.hideKnown = oldDraft.native.hideFullscreen, oldDraft.native.hideKnown
	case "DeviceRemindersEnabled":
		d.modules["devices"] = oldDraft.modules["devices"]
		d.native.devices, d.native.devicesKnown = oldDraft.native.devices, oldDraft.native.devicesKnown
	case "VerificationCodeEnabled":
		d.modules["verification"] = oldDraft.modules["verification"]
		d.native.verification, d.native.verificationKnown = oldDraft.native.verification, oldDraft.native.verificationKnown
	case "IslandModuleOrder":
		d.order = slices.Clone(oldDraft.order)
		d.native.order = slices.Clone(oldDraft.native.order)
	}
	a.islandDraft = d
	a.saveIslandEditorNow()
	return true
}

func (a *App) writeIslandNow(key string, value any) {
	value = sanitizeIslandWrite60(key, value)
	a.ensureIslandDraft60()
	oldDraft := cloneIslandDraft60(a.islandDraft)
	settings := a.ensureIslandSettings60()
	prev := captureIslandSetting60(settings, key)
	seq := a.nextIslandWriteSeq(key)
	if key == "MotionRadius" {
		motion, _ := settings["Motion"].(map[string]any)
		if motion == nil {
			motion = map[string]any{}
			settings["Motion"] = motion
		}
		motion["Radius"] = value
	}
	settings[key] = value
	switch key {
	case "IslandSizeMode":
		a.islandDraft.sizeMode = "classic"
	case "IslandTopGap":
		if n, ok := numeric60(value); ok {
			a.islandDraft.topGap = n
		}
	case "MotionRadius":
		if n, ok := numeric60(value); ok {
			a.islandDraft.cornerRadius = n
		}
	case "IslandDualSatellite":
		a.islandDraft.dualSatellite = value == true
	case "HideIslandWhenFullscreen":
		a.islandDraft.hideFullscreen = value == true
	case "DeviceRemindersEnabled":
		a.islandDraft.modules["devices"] = value == true
	case "VerificationCodeEnabled":
		a.islandDraft.modules["verification"] = value == true
	case "IslandModuleOrder":
		if order, ok := value.([]string); ok {
			a.islandDraft.order = slices.Clone(order)
		}
	}
	a.saveIslandEditorNow()
	payload := map[string]any{"key": key, "value": value}
	if a.onCommand != nil {
		a.onCommand("update", payload)
		return
	}
	if a.onRequest != nil {
		reply, err := a.onRequest("update", payload)
		a.applyCommandReply("update", reply, err)
		if err != nil || reply["success"] != true {
			if a.rollbackIslandNow(key, value, prev, oldDraft, seq) {
				a.Refresh()
			}
		}
		return
	}
	if a.Win == nil && a.onAsyncRequest == nil {
		return
	}
	a.startAsync(func() {
		reply, err := a.requestIslandAsync("update", payload)
		a.applyAsync(func() {
			a.applyCommandReply("update", reply, err)
			if err != nil || reply["success"] != true {
				a.rollbackIslandNow(key, value, prev, oldDraft, seq)
			}
		})
	}, func(any) {
		a.applyAsync(func() {
			a.rollbackIslandNow(key, value, prev, oldDraft, seq)
			a.pushToast("执行命令时发生内部异常，请重试。")
		})
	})
}

func (a *App) setIslandPlacement(index int) {
	setEdge := func(edge string) {
		settings := a.ensureIslandSettings60()
		side, _ := settings["sideDock"].(map[string]any)
		if side == nil {
			side = map[string]any{}
			settings["sideDock"] = side
		}
		side["edge"] = edge
		a.pushNestedField("sideDock", "edge", edge)
	}
	switch index {
	case 1:
		setEdge("Left")
		a.writeIslandNow("dockMode", "Side")
	case 2:
		setEdge("Right")
		a.writeIslandNow("dockMode", "Side")
	case 3:
		a.writeIslandNow("dockMode", "Taskbar")
	default:
		a.writeIslandNow("dockMode", "Top")
	}
}

func (a *App) islandPlacementIndex() int {
	mode := a.islandString("dockMode", "Top")
	if mode == "" && a.islandBool("TaskbarModeEnabled", false) {
		mode = "Taskbar"
	}
	switch mode {
	case "Taskbar":
		return 3
	case "Side":
		if a.nestedString("sideDock", "edge", "Left") == "Right" {
			return 2
		}
		return 1
	}
	return 0
}

func (a *App) setStripVisible(on bool) {
	cfg := a.persistentConfigSnapshot()
	if on {
		cfg["mode"] = "always_on"
	} else {
		cfg["mode"] = "active_only"
	}
	a.commitPersistentConfig(cfg)
	a.writeIslandNow("IslandKeepVisibleEnabled", on)
}

func (a *App) islandNowSummary() string {
	form := "顶部胶囊"
	switch a.islandPlacementIndex() {
	case 1:
		form = "左侧竖岛"
	case 2:
		form = "右侧竖岛"
	case 3:
		form = "任务栏"
	}
	visible := "显示中"
	if a.State["islandVisible"] == false {
		visible = "已隐藏"
	} else if a.State["fullscreenSuppressed"] == true {
		visible = "全屏中已收起"
	}
	_, screen := displaySelection(displayChoices(a.State), a.islandString("Display", ""))
	activity := "空闲"
	choices := a.islandActivityChoices()
	selected := a.islandSelectedActivity(choices)
	for _, item := range choices {
		if item.id == selected {
			activity = item.label
			break
		}
	}
	return form + " · " + activity + " · " + screen + " · " + visible
}

func (a *App) pendingTodoCount() int {
	date, _ := a.todoNow()
	n := 0
	for _, todo := range a.todoItems() {
		if !todoDone(todo, date) {
			n++
		}
	}
	return n
}

func enabledStripLabels(cfg map[string]any) []string {
	widgets, _ := cfg["widgets"].([]any)
	out := []string{}
	for _, id := range persistentEnabled60(widgets) {
		out = append(out, persistentWidgetLabel(id))
		if len(out) == 3 {
			break
		}
	}
	if len(out) == 0 {
		return []string{"尚未选择内容"}
	}
	return out
}

func onOff(on bool) string {
	if on {
		return "已开"
	}
	return "已关"
}

func quotaAction(on bool) string {
	if on {
		return "打开"
	}
	return "去启用"
}

func mathRound(value float64) float64 {
	if value >= 0 {
		return float64(int(value + 0.5))
	}
	return float64(int(value - 0.5))
}

func (a *App) applyCenterStartPage(settings map[string]any) {
	if !a.Shell60 || settings == nil {
		return
	}
	page, _ := settings["ControlCenterStartPage"].(string)
	switch page {
	case "overview":
		a.Page = PageOverview60
	case "timers", "todos", "focus":
		a.Page = PageFocus60
	case "settings":
		a.openSettings(TabRoot)
	case "island", "":
		a.Page = PageIsland60
	}
}
