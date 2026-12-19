// D — DotIsle 1.0 focus and todos page. The left card is the live focus
// session, the right card is the real todo store with today/plan/completed
// filters. Both use the same routes as the legacy pages and the island engine.
package ui

import (
	"fmt"
	"math"
	"sort"
	"strings"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo/ui"
)

func (a *App) currentGoTimer60() (goTimer, bool) {
	timers := a.timerItems()
	if len(timers) == 0 {
		return goTimer{}, false
	}
	return timers[0], true
}

func (a *App) focusTodosHeader60(c *ui.Context, t *tokens60, right float32) {
	// §6.3 删除分段控件，改为文字按钮“本周概览 ›”与主按钮“+ 新建待办”，右缘对齐 right (<=1068)
	addW := float32(112)
	weekW := float32(96)
	weekLabel := "本周概览 ›"
	if a.focusView60 == 1 {
		weekLabel = "返回今日 ›"
	}
	Button60(c, t, "本周概览", right-addW-12-weekW, 16, weekW, 32, weekLabel, "", 2, true, func() {
		if a.focusView60 == 1 {
			a.focusView60 = 0
			a.todoFilter60 = 0
		} else {
			a.focusView60 = 1
		}
	})
	Button60(c, t, "新建待办", right-addW, 16, addW, 32, "新建待办", "add", 0, true, func() {
		a.openTodoDialog("")
	})
}

func (a *App) focusTodos60Page(c *ui.Context, x, y, w float32) float32 {
	t := theme60(&a.Palette)
	ts := textScale(c)
	gap := float32(16)
	cardH := float32(670)
	if ts > 1.01 {
		cardH *= 1 + (ts-1)*0.35
	}
	if w/ts < 700 {
		a.focusSessionCard60(c, &t, x, y, w, cardH)
		a.todoListCard60(c, &t, x, y+cardH+gap, w, cardH)
		return y + cardH*2 + gap
	}
	leftW := (w - gap) * 380 / 950
	rightW := w - leftW - gap
	a.focusSessionCard60(c, &t, x, y, leftW, cardH)
	a.todoListCard60(c, &t, x+leftW+gap, y, rightW, cardH)
	return y + cardH
}

// ---------------------------------------------------------------------------
// Focus session

func (a *App) focusSessionCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	card60(c, t, x, y, w, h, 14)
	heading60(c, "专注中", x+20, y+16, 15, t.text, 140)
	focusUI.mode = max(0, min(3, focusUI.mode))
	if focusUI.minutes <= 0 {
		focusUI.minutes = deckMinutes
	}

	timer, hasTimer := a.currentGoTimer60()
	running := hasTimer && timer.Running
	statusColor := t.green
	statusText := "已同步到岛"
	if hasTimer && !running {
		statusColor = t.secondary
		statusText = "已暂停"
	} else if !hasTimer {
		statusColor = t.muted
		statusText = "等待开始"
	}
	statusW := textWidth60(statusText, 12) + 4
	statusX := x + w - 20 - statusW
	ui.Box(c).Absolute().Left(statusX - 12).Top(y + 23).Width(6).Height(6).Radius(3).Background(Col(statusColor)).IgnoreInput(true)
	rightLabel60(c, statusText, statusX, y+17, statusW, 12, t.secondary, false)

	// 4 模式选择器：番茄钟 / 倒计时 / 秒表 / 流程
	segmented60(c, t, []string{"番茄钟", "倒计时", "秒表", "流程"}, x+20, y+48, w-40, 32, focusUI.mode, func(i int) {
		focusUI.mode = i
		switch i {
		case 0:
			if focusUI.minutes <= 0 || focusUI.minutes > 240 {
				focusUI.minutes = 25
			}
			focusUI.seconds = focusUI.minutes * 60
		case 1:
			if focusUI.minutes <= 0 {
				focusUI.minutes = 15
			}
			focusUI.seconds = focusUI.minutes * 60
		}
	})

	model := a.focusTodoModel60()
	task, hasTask := model.focusTask, model.hasFocusTask
	if hasTimer {
		if model.hasLinkedTask {
			task, hasTask = model.linkedTask, true
		} else if timer.Name != "" {
			task.Title, hasTask = timer.Name, true
		}
	}

	clock := fmt.Sprintf("%02d:00", focusUI.minutes)
	subtitle := fmt.Sprintf("番茄专注 · %d 分钟", focusUI.minutes)
	fraction := 0.0
	switch focusUI.mode {
	case 1:
		mins := focusUI.minutes
		if focusUI.seconds > 0 {
			clock = formatTimerTime(int64(focusUI.seconds))
			mins = max(1, focusUI.seconds/60)
		} else {
			clock = fmt.Sprintf("%02d:00", mins)
		}
		subtitle = fmt.Sprintf("自由倒计时 · %d 分钟", mins)
	case 2:
		clock = "00:00"
		subtitle = "正向秒表 · 支持计次"
	case 3:
		totalMins := wfTotalMinutes(workflowUI.stages)
		clock = fmt.Sprintf("%02d:00", totalMins)
		if totalMins >= 60 {
			clock = formatTimerTime(int64(totalMins) * 60)
		}
		subtitle = fmt.Sprintf("工作流 · 共 %d 个阶段", len(workflowUI.stages))
	}
	if hasTimer {
		clock = timer.clock()
		fraction = timer.progress()
		subtitle = timer.subtitle()
	}

	size := min(float32(264), w-74)
	ringX := x + (w-size)/2
	ringY := y + 92
	a.focusRing60(c, t, ringX, ringY, size, fraction)
	centeredWeight60(c, clock, ringX, ringY+size/2-49, size, 70, 52, t.text, 600)
	centered60(c, subtitle, ringX, ringY+size/2+16, size, 22, 13, t.secondary, 400)

	// 模式专属快捷时长/阶段预览与自定义弹层入口
	barY := ringY + size + 24
	switch focusUI.mode {
	case 0:
		presets := []int{15, 25, 45}
		sel := -1
		for i, m := range presets {
			if focusUI.minutes == m && (focusUI.seconds == 0 || focusUI.seconds == m*60) {
				sel = i
			}
		}
		chipSelectRow60(c, t, "focus-pomo-min", []string{"15分", "25分", "45分"}, sel, x+20, barY, w-112, 28, 6, func(i int) {
			focusUI.minutes = presets[i]
			focusUI.seconds = presets[i] * 60
		})
		Button60(c, t, "番茄参数", x+w-84, barY, 64, 28, "参数", "", 1, true, a.openTimerPrefs)
	case 1:
		presets := []int{5, 15, 30, 60}
		sel := -1
		for i, m := range presets {
			if focusUI.minutes == m && (focusUI.seconds == 0 || focusUI.seconds == m*60) {
				sel = i
			}
		}
		chipSelectRow60(c, t, "focus-cd-min", []string{"5分", "15分", "30分", "60分"}, sel, x+20, barY, w-112, 28, 6, func(i int) {
			focusUI.minutes = presets[i]
			focusUI.seconds = presets[i] * 60
		})
		Button60(c, t, "倒计时自定义", x+w-84, barY, 64, 28, "自定义", "", 1, true, a.openTimerPrefs)
	case 2:
		lapInfo := "点击开始正向计时，随时分段计次"
		canLap := hasTimer && timer.Mode == "stopwatch" && timer.Running
		if hasTimer && timer.Mode == "stopwatch" {
			lapInfo = fmt.Sprintf("当前已计次 %d 段", len(timer.Laps))
		}
		label60(c, lapInfo, x+22, barY+6, 12, t.secondary, 400, w-116)
		Button60(c, t, "秒表计次", x+w-84, barY, 64, 28, "计次", "", 1, canLap, func() {
			if canLap {
				a.timerAction(timer.ID, "lap")
			}
		})
	case 3:
		parts := make([]string, 0, min(3, len(workflowUI.stages)))
		for i := 0; i < min(3, len(workflowUI.stages)); i++ {
			parts = append(parts, fmt.Sprintf("%s%dm", workflowUI.stages[i].Name, workflowUI.stages[i].Minutes))
		}
		chain := strings.Join(parts, " → ")
		if len(workflowUI.stages) > 3 {
			chain += "…"
		}
		label60(c, chain, x+22, barY+6, 12, t.secondary, 400, w-160)
		Button60(c, t, "流程模板", x+w-136, barY, 56, 28, "模板", "", 1, true, func() {
			focusDialog.kind = fdTemplates
		})
		Button60(c, t, "流程编辑", x+w-74, barY, 54, 28, "编辑", "", 1, true, func() {
			if hasTimer && timer.Mode == "workflow" {
				a.openWorkflow60(&timer)
			} else {
				a.openWorkflow60(nil)
			}
		})
	}

	infoY := y + h - 168
	ui.Box(c).Absolute().Left(x + 20).Top(infoY).Width(w - 40).Height(54).Radius(10).Background(Col(t.inset)).IgnoreInput(true)
	label60(c, "当前任务", x+34, infoY+8, 12, t.muted, 400, w-68)
	if hasTask {
		label60(c, task.Title, x+34, infoY+27, 13, t.text, 500, w-68)
	} else {
		label60(c, "在右侧点击选择待办，关联本次专注", x+34, infoY+27, 13, t.secondary, 400, w-68)
	}

	modeOf := func(m string) int {
		switch m {
		case "pomodoro":
			return 0
		case "countdown":
			return 1
		case "stopwatch":
			return 2
		case "workflow":
			return 3
		default:
			return 0
		}
	}
	replacingPaused := hasTimer && !timer.Running && modeOf(timer.Mode) != focusUI.mode
	btnY := y + h - 106
	primary := []string{"开始专注", "开始倒计时", "开始秒表", "开始流程"}[focusUI.mode]
	action := "start"
	if hasTimer && !replacingPaused {
		action = timer.primaryAction()
		switch action {
		case "pause":
			primary = "暂停"
		case "resume":
			primary = "继续"
		case "next":
			primary = "下一阶段"
		case "restart":
			primary = "重新开始"
		}
	}
	mainW := w - 40 - 88 - 12
	Button60(c, t, primary, x+20, btnY, mainW, 40, primary, "", 0, true, func() {
		if !hasTimer || replacingPaused {
			if replacingPaused {
				a.timerAction(timer.ID, "delete")
			}
			switch focusUI.mode {
			case 0:
				secs := focusUI.seconds
				if secs <= 0 {
					secs = focusUI.minutes * 60
				}
				payload := map[string]any{"mode": "pomodoro", "duration": secs, "focus": secs, "rest": max(60, focusUI.rest), "rounds": max(1, focusUI.rounds)}
				if hasTask {
					payload["name"] = task.Title
					payload["todoId"] = task.ID
				}
				a.sendTimerCreate(payload)
			case 1:
				secs := focusUI.seconds
				if secs <= 0 {
					secs = max(60, focusUI.minutes*60)
				}
				payload := map[string]any{"mode": "countdown", "duration": secs}
				if hasTask {
					payload["name"] = task.Title
					payload["todoId"] = task.ID
				}
				a.sendTimerCreate(payload)
			case 2:
				payload := map[string]any{"mode": "stopwatch"}
				if hasTask {
					payload["name"] = task.Title
				}
				a.sendTimerCreate(payload)
			case 3:
				a.startWorkflow()
			}
			return
		}
		a.timerAction(timer.ID, action)
	})
	Button60(c, t, "结束", x+w-20-88, btnY, 88, 40, "结束", "", 1, hasTimer, func() {
		if !hasTimer {
			return
		}
		a.timerAction(timer.ID, "delete")
	})
	a.focusStatsCard60(c, t, x+20, y+h-56, w-40, 36)
}

func (a *App) focusStatsCard60(c *ui.Context, t *tokens60, x, y, w, h float32) {
	model := a.focusTodoModel60()
	items := [][2]string{{"今日完成", fmt.Sprintf("%d 项", model.doneToday)}, {"深度专注", compactDuration60(a.focusToday60())}}
	width := (w - 10) / 2
	for i, item := range items {
		left := x + float32(i)*(width+10)
		ui.Box(c).Absolute().Left(left).Top(y).Width(width).Height(h).Radius(10).Background(Col(t.inset)).IgnoreInput(true)
		label60(c, item[0], left+12, y+10, 12, t.secondary, 400, width-24)
		rightLabel60(c, item[1], left+12, y+10, width-24, 12, t.text, true)
	}
}

func (a *App) focusRing60(c *ui.Context, t *tokens60, x, y, size float32, fraction float64) {
	// Minute ticks sit outside the progress rail, centered on the same ring.
	ui.Box(c).Absolute().Left(x - 8).Top(y - 8).Width(size + 16).Height(size + 16).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
		cx, cy := r.X+r.W/2, r.Y+r.H/2
		var ticks ui.Path
		for i := 0; i < 24; i++ {
			angle := float64(i) * math.Pi / 12
			dx, dy := float32(math.Cos(angle)), float32(math.Sin(angle))
			ticks.MoveTo(cx+dx*(size/2-2), cy+dy*(size/2-2))
			ticks.LineTo(cx+dx*(size/2+6), cy+dy*(size/2+6))
		}
		pc.StrokePath(&ticks, 1, Col(t.control))
	})
	ring60(c, x, y, size, 5, fraction, t.blue, t.control)
}

// ---------------------------------------------------------------------------
// Todo list

type todoGroup60 struct {
	title string
	items []goTodo
}

type focusTodoCacheKey60 struct {
	rev         uint64
	focusView   int
	todoFilter  int
	focusTaskID string
	timerTodoID string
	minuteKey   string
}

type todoRowModel60 struct {
	todo       goTodo
	done       bool
	active     bool
	rightText  string
	tag        string
	tagUrgency int // 0=中性, 1=2小时内到期(warning), 2=逾期(critical)
}

type todoGroupModel60 struct {
	title       string
	activeGroup bool
	items       []todoRowModel60
	headerY     float32
	firstRowY   float32
	endY        float32
}

type focusTodoCache60 struct {
	valid         bool
	key           focusTodoCacheKey60
	date          string
	totalToday    int
	doneToday     int
	focusTask     goTodo
	hasFocusTask  bool
	linkedTask    goTodo
	hasLinkedTask bool
	hasItems      bool
	groups        []todoGroupModel60
	totalH        float32
	builds        int
}

func (a *App) focusTodoModel60() *focusTodoCache60 {
	date, clock := a.todoNow()
	timerTodoID := ""
	if timer, ok := a.currentGoTimer60(); ok {
		timerTodoID = timer.TodoID
	}
	key := focusTodoCacheKey60{
		rev:         a.todosRev,
		focusView:   a.focusView60,
		todoFilter:  a.todoFilter60,
		focusTaskID: a.focusTaskID60,
		timerTodoID: timerTodoID,
		minuteKey:   date + " " + clock,
	}
	if a.focusCache60.valid && a.focusCache60.key == key {
		return &a.focusCache60
	}

	now := a.now60()
	tomorrowStr := now.AddDate(0, 0, 1).Format("2006-01-02")
	all := a.todoItems()
	totalToday, doneToday := 0, 0
	var linkedTask goTodo
	hasLinkedTask := false
	for _, todo := range all {
		if timerTodoID != "" && !hasLinkedTask && todo.ID == timerTodoID {
			linkedTask, hasLinkedTask = todo, true
		}
		if todo.Daily || todo.Date == date {
			totalToday++
			if todoDone(todo, date) {
				doneToday++
			}
		}
	}
	focusTask, hasFocusTask := a.resolveFocusTask60(all, date, linkedTask, hasLinkedTask)
	rawGroups := a.buildTodoGroups60(all, date, now, timerTodoID)
	groups := make([]todoGroupModel60, 0, len(rawGroups))
	cursor := float32(0)
	hasItems := false
	for _, g := range rawGroups {
		if len(g.items) == 0 {
			continue
		}
		hasItems = true
		activeGroup := g.title == "进行中" || g.title == "本周进行中"
		headerY := cursor
		cursor += 28
		firstRowY := cursor
		rows := make([]todoRowModel60, len(g.items))
		for i, todo := range g.items {
			rows[i] = buildTodoRowModel60(todo, date, now, tomorrowStr, activeGroup)
			cursor += 48
		}
		cursor += 8
		groups = append(groups, todoGroupModel60{
			title:       g.title,
			activeGroup: activeGroup,
			items:       rows,
			headerY:     headerY,
			firstRowY:   firstRowY,
			endY:        cursor,
		})
	}
	if !hasItems {
		cursor = 72
	}
	a.focusCache60 = focusTodoCache60{
		valid:         true,
		key:           key,
		date:          date,
		totalToday:    totalToday,
		doneToday:     doneToday,
		focusTask:     focusTask,
		hasFocusTask:  hasFocusTask,
		linkedTask:    linkedTask,
		hasLinkedTask: hasLinkedTask,
		hasItems:      hasItems,
		groups:        groups,
		totalH:        cursor,
		builds:        a.focusCache60.builds + 1,
	}
	return &a.focusCache60
}

func (a *App) resolveFocusTask60(all []goTodo, date string, linkedTask goTodo, hasLinkedTask bool) (goTodo, bool) {
	if hasLinkedTask {
		return linkedTask, true
	}
	if a.focusTaskID60 != "" {
		for _, todo := range all {
			if (todo.Daily || todo.Date == date) && todo.ID == a.focusTaskID60 {
				return todo, true
			}
		}
	}
	for _, todo := range all {
		if (todo.Daily || todo.Date == date) && !todoDone(todo, date) {
			return todo, true
		}
	}
	return goTodo{}, false
}

func buildTodoRowModel60(todo goTodo, date string, now time.Time, tomorrowStr string, active bool) todoRowModel60 {
	done := todoDone(todo, date)
	tag := ""
	tagUrgency := 0 // 0=中性, 1=2小时内到期(warning), 2=逾期(critical)
	if !done {
		if todo.Daily {
			tag = "每天"
		} else if todo.Date == "" || todo.Date == date {
			if todo.Time != "" {
				tag = "今天 " + todo.Time
				if due, err := time.ParseInLocation("2006-01-02 15:04", date+" "+todo.Time, time.Local); err == nil {
					diff := due.Sub(now)
					if diff < 0 {
						tagUrgency = 2
					} else if diff <= 2*time.Hour {
						tagUrgency = 1
					}
				}
			} else {
				tag = "今天"
			}
		} else if todo.Date < date {
			tag = "已逾期"
			tagUrgency = 2
		} else if todo.Date == tomorrowStr {
			tag = "明天"
		} else if len(todo.Date) == 10 {
			tag = todo.Date[5:]
		} else {
			tag = todo.Date
		}
	}
	return todoRowModel60{
		todo:       todo,
		done:       done,
		active:     active,
		rightText:  todoRowStaticWhen60(todo, date, tomorrowStr, done),
		tag:        tag,
		tagUrgency: tagUrgency,
	}
}

func todoRowStaticWhen60(todo goTodo, date, tomorrowStr string, done bool) string {
	if done {
		if todo.Time != "" {
			return strings.TrimSpace(todo.Time + " 完成")
		}
		return "已完成"
	}
	if todo.Date != "" && todo.Date > date {
		if todo.Date == tomorrowStr {
			return "明天"
		}
		if len(todo.Date) == 10 {
			return todo.Date[5:]
		}
		return todo.Date
	}
	if todo.Time != "" {
		return todo.Time + " 前"
	}
	return "今天"
}

func (a *App) todoListCard60(c *ui.Context, t *tokens60, x, y, w, maxH float32) float32 {
	model := a.focusTodoModel60()
	date := model.date
	totalToday := model.totalToday
	groups := model.groups
	hasItems := model.hasItems
	h := maxH

	card60(c, t, x, y, w, h, 14)
	heading60(c, "待办清单", x+20, y+18, 15, t.text, 110)
	labels := []string{fmt.Sprintf("今日 %d", totalToday), "计划", "已完成"}
	segW := float32(204)
	segmented60(c, t, labels, x+w-20-segW, y+14, segW, 32, a.todoFilter60, func(i int) {
		a.todoFilter60 = i
		a.focusView60 = 0
	})

	inputY := y + 58
	field := ui.Box(c).Absolute().Left(x + 20).Top(inputY).Width(w - 40).Height(40).Radius(10).Background(Col(t.inset))
	field.Children(func() {
		icon60(c, "plus", 14, 12, 16, t.blue)
		input := MinHitTarget(ui.TextInputBase(c, &a.todoDraft60).Absolute().Left(36).Top(0).Width(w-64).Height(40).FixedLineHeight(18).
			Font(UIFont).FontSize(13).TextColor(Col(t.text)).Background(ui.Transparent).Border(0, ui.Transparent).
			Placeholder("添加新待办…").Label("添加新待办"))
		if input.Submitted() {
			a.sendFocusTodo60(date)
		}
	})

	listTop := inputY + 52
	listBottom := y + h - 46
	listH := listBottom - listTop
	scrollArea := ui.Box(c).Absolute().Left(x + 12).Top(listTop).Width(w - 24).Height(listH)
	scrollArea.Clip()
	scrollArea.Children(func() {
		scroller := ui.Scroll(c).Scrollbars(false).Fill().TrackScroll(&a.Scroll[11])
		scroller.Children(func() {
			const rowH = float32(48)
			scrollY := a.Scroll[11].Y
			visTop := scrollY - rowH
			visBot := scrollY + listH + rowH
			if !hasItems {
				label60(c, "这里还是空的", 10, 12, 14, t.text, 600, w-44)
				label60(c, "写下一件想完成的事。", 10, 38, 12, t.secondary, 400, w-44)
			} else {
				for _, group := range groups {
					if group.endY < visTop || group.headerY > visBot {
						continue
					}
					if group.headerY+28 >= visTop && group.headerY <= visBot {
						label60(c, group.title, 10, group.headerY+4, 12, t.secondary, 500, 160)
					}
					for i, row := range group.items {
						rowY := group.firstRowY + float32(i)*rowH
						if rowY+rowH < visTop || rowY > visBot {
							continue
						}
						a.todoListRow60(c, t, row, 0, rowY, w-24, rowH)
						if i < len(group.items)-1 {
							rule60(c, t, 36, rowY+47, w-70)
						}
					}
				}
			}
			ui.Box(c).Absolute().Left(0).Top(model.totalH).Width(1).Height(1).IgnoreInput(true)
		})
	})

	footerY := y + h - 32
	label60(c, "悬停待办，点图钉可置顶到灵动岛", x+20, footerY, 12, t.muted, 400, w-150)
	Button60(c, t, "归档已完成", x+w-112, footerY-6, 92, 28, "归档已完成", "", 2, true, func() {
		a.todoFilter60 = 2
	})
	return h
}

func (a *App) todoGroups60() []todoGroup60 {
	date, _ := a.todoNow()
	timerTodoID := ""
	if timer, ok := a.currentGoTimer60(); ok {
		timerTodoID = timer.TodoID
	}
	return a.buildTodoGroups60(a.todoItems(), date, a.now60(), timerTodoID)
}

func (a *App) buildTodoGroups60(all []goTodo, date string, now time.Time, timerTodoID string) []todoGroup60 {
	if a.focusView60 == 1 {
		// Current Monday-to-Sunday week, including daily items.
		monday := now.AddDate(0, 0, -((int(now.Weekday()) + 6) % 7))
		start := monday.Format("2006-01-02")
		end := monday.AddDate(0, 0, 6).Format("2006-01-02")
		pending, done := []goTodo{}, []goTodo{}
		for _, todo := range all {
			inWeek := todo.Daily || (todo.Date >= start && todo.Date <= end)
			if !inWeek {
				continue
			}
			if todoDone(todo, date) {
				done = append(done, todo)
			} else {
				pending = append(pending, todo)
			}
		}
		sortTodosByTime60(pending)
		sortTodosByTime60(done)
		return []todoGroup60{{"本周进行中", pending}, {"已完成", done}}
	}
	switch a.todoFilter60 {
	case 1:
		pending := []goTodo{}
		for _, todo := range all {
			if todoDone(todo, date) {
				continue
			}
			if todo.Daily || todo.Date > date {
				pending = append(pending, todo)
			}
		}
		sortTodosByTime60(pending)
		if len(pending) == 0 {
			return nil
		}
		return []todoGroup60{{"计划", pending}}
	case 2:
		done := []goTodo{}
		for _, todo := range all {
			if todoDone(todo, date) {
				done = append(done, todo)
			}
		}
		sortTodosByTime60(done)
		if len(done) == 0 {
			return nil
		}
		return []todoGroup60{{"已完成", done}}
	default:
		activeID := a.resolveActiveTodoID60(all, date, timerTodoID)
		active, pending, done := []goTodo{}, []goTodo{}, []goTodo{}
		for _, todo := range all {
			switch {
			case todoDone(todo, date):
				if todo.Daily || todo.Date <= date {
					done = append(done, todo)
				}
			case todo.ID == activeID:
				active = append(active, todo)
			case todo.Daily || todo.Date == "" || todo.Date <= date:
				// 今日标签页严格展示今日及逾期事项，不混入明天起的计划事项
				pending = append(pending, todo)
			}
		}
		groups := []todoGroup60{}
		if len(active) > 0 {
			groups = append(groups, todoGroup60{"进行中", active})
		}
		if len(pending) > 0 {
			groups = append(groups, todoGroup60{"待完成", pending})
		}
		if len(done) > 0 {
			groups = append(groups, todoGroup60{"已完成", done})
		}
		return groups
	}
}

func (a *App) resolveActiveTodoID60(all []goTodo, date, timerTodoID string) string {
	if timerTodoID != "" {
		for _, todo := range all {
			if todo.ID == timerTodoID {
				if !todoDone(todo, date) {
					return todo.ID
				}
				return ""
			}
		}
	}
	if a.focusTaskID60 != "" {
		for _, todo := range all {
			if (todo.Daily || todo.Date == date) && todo.ID == a.focusTaskID60 {
				if !todoDone(todo, date) {
					return todo.ID
				}
				return ""
			}
		}
	}
	for _, todo := range all {
		if (todo.Daily || todo.Date == date) && !todoDone(todo, date) {
			return todo.ID
		}
	}
	return ""
}

func sortTodosByTime60(items []goTodo) {
	sort.SliceStable(items, func(i, j int) bool {
		if items[i].Date != items[j].Date {
			return items[i].Date < items[j].Date
		}
		return items[i].Time < items[j].Time
	})
}

func (a *App) todoListRow60(c *ui.Context, t *tokens60, item todoRowModel60, x, y, w, h float32) {
	todo := item.todo
	done := item.done
	active := item.active
	row := ui.ButtonBase(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(10).Label("待办：" + todo.Title).Cursor(ui.CursorPointer)
	if active {
		row.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha))
	} else if row.Hovered() {
		row.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))
	}
	if row.Clicked() {
		if !done {
			a.focusTaskID60 = todo.ID
			a.todoFilter60 = 0
			a.focusView60 = 0
		}
	}
	row.Children(func() {
		checkLeft := float32(12)
		hitX, hitY, hitW, hitH, padX, padY := MinHitBounds(checkLeft, (h-16)/2, 16, 16)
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
				case active:
					ui.Box(c).Absolute().Left(0).Top(0).Width(16).Height(16).Radius(8).Border(1.8, Col(t.focus)).IgnoreInput(true)
					ui.Box(c).Absolute().Left(5).Top(5).Width(6).Height(6).Radius(3).Background(Col(t.focus)).IgnoreInput(true)
				default:
					ui.Box(c).Absolute().Left(0).Top(0).Width(16).Height(16).Radius(8).Border(1.5, AlphaCol(t.muted, .55)).IgnoreInput(true)
				}
			})
		})
		ink := t.text
		weight := 400
		if done {
			ink = t.muted
		} else if active {
			weight = 500
		}
		titleX := float32(36)
		label60(c, todo.Title, titleX, (h-18)/2, 13, ink, weight, w-210)

		right := item.rightText
		if active && !done {
			if timer, ok := a.currentGoTimer60(); ok && timer.TodoID == todo.ID {
				state := "计时中 "
				if !timer.Running {
					state = "已暂停 "
				}
				right = state + timer.clock()
			}
		}
		tag := item.tag
		tagUrgency := item.tagUrgency
		hovered := row.Hovered()
		actionReserve := float32(12)
		if hovered {
			actionReserve = 48
		}
		rightEnd := w - actionReserve
		rightW := float32(0)
		if done || active {
			rightW = textWidth60(right, 12) + 8
			rightInk := t.muted
			rightBold := false
			if active && !done {
				rightInk, rightBold = t.focus, true
			}
			rightLabel60(c, right, rightEnd-rightW, (h-16)/2, rightW, 12, rightInk, rightBold)
		}

		// §6.3 日期标签统一中性风格（bg.inset + secondary）；仅逾期用 sem.critical，2小时内用 sem.warning
		if !done && tag != "" && !active {
			tagColor := t.secondary
			tagBg := Col(t.inset)
			switch tagUrgency {
			case 1:
				tagColor = t.orange
				tagBg = AlphaCol(t.orange, t.spec.SemTagBgAlpha())
			case 2:
				tagColor = t.red
				tagBg = AlphaCol(t.red, t.spec.SemTagBgAlpha())
			}
			chipW := textWidth60(tag, 12) + 16
			chipX := rightEnd - chipW
			if rightW > 0 {
				chipX = rightEnd - rightW - 10 - chipW
			}
			ui.Box(c).Absolute().Left(chipX).Top((h - 22) / 2).Width(chipW).Height(22).Radius(6).Background(tagBg).IgnoreInput(true)
			centered60(c, tag, chipX, (h-22)/2, chipW, 22, 12, tagColor, 500).IgnoreInput(true)
		}
		// 保持子节点数量稳定，仅悬停时展示图钉与跳转箭头
		pinAlpha := 0.0
		if hovered {
			pinAlpha = 0.85
		}
		pinColor := AlphaCol(t.secondary, pinAlpha)
		if active && hovered {
			pinColor = AlphaCol(t.focus, 1)
		}
		ui.Box(c).Absolute().Left(w - 40).Top((h - 14) / 2).Width(14).Height(14).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			if pinAlpha == 0 {
				return
			}
			var pin ui.Path
			pin.MoveTo(r.X+4, r.Y+2)
			pin.LineTo(r.X+10, r.Y+2)
			pin.LineTo(r.X+8.5, r.Y+7)
			pin.LineTo(r.X+11, r.Y+9)
			pin.LineTo(r.X+3, r.Y+9)
			pin.LineTo(r.X+5.5, r.Y+7)
			pin.Close()
			pin.MoveTo(r.X+7, r.Y+9)
			pin.LineTo(r.X+7, r.Y+13.5)
			pc.StrokePath(&pin, 1.2, pinColor)
		})
		ui.Box(c).Absolute().Left(w - 22).Top((h - 14) / 2).Width(13).Height(14).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
			if !hovered {
				return
			}
			var path ui.Path
			path.MoveTo(r.X+1, r.Y+13)
			path.LineTo(r.X+12, r.Y+1)
			path.MoveTo(r.X+4, r.Y+1)
			path.LineTo(r.X+12, r.Y+1)
			path.LineTo(r.X+12, r.Y+9)
			pc.StrokePath(&path, 1.2, Col(t.blue))
		})
	})
}

func (a *App) todoRowWhen60(todo goTodo, date string, done, active bool) string {
	if !done && active {
		if timer, ok := a.currentGoTimer60(); ok && timer.TodoID == todo.ID {
			state := "计时中 "
			if !timer.Running {
				state = "已暂停 "
			}
			return state + timer.clock()
		}
	}
	tomorrowStr := a.now60().AddDate(0, 0, 1).Format("2006-01-02")
	return todoRowStaticWhen60(todo, date, tomorrowStr, done)
}

func parseTodoColor60(text string) uint32 {
	if len(text) != 7 || text[0] != '#' {
		return 0
	}
	value := uint32(0)
	for i := 1; i < 7; i++ {
		c := text[i]
		value <<= 4
		switch {
		case c >= '0' && c <= '9':
			value |= uint32(c - '0')
		case c >= 'a' && c <= 'f':
			value |= uint32(c-'a') + 10
		case c >= 'A' && c <= 'F':
			value |= uint32(c-'A') + 10
		default:
			return 0
		}
	}
	return value
}

func (a *App) sendFocusTodo60(date string) {
	title := strings.TrimSpace(a.todoDraft60)
	if title == "" {
		return
	}
	payload := map[string]any{"id": "", "title": title, "date": date, "time": "", "content": "", "daily": false, "color": "#0088FF"}
	a.todoDraft60 = ""
	a.startAsync(func() {
		reply, err := island.Request("todoSave", payload)
		a.applyAsync(func() {
			a.applyCommandReply("todoSave", reply, err)
			a.Refresh()
		})
	})
}
