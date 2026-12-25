// D — DotIsle 1.0 focus and todos page. The left card is the live focus
// session, the right card is the real todo store with today/plan/completed
// filters. Both use the same routes as the legacy pages and the island engine.
package ui

import (
	"fmt"
	"math"
	"strings"
	"time"

	"dotisle/settings/island"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func (a *App) currentGoTimer60() (goTimer, bool) {
	timers := a.timerItems()
	if len(timers) == 0 {
		return goTimer{}, false
	}
	return timers[0], true
}

func (a *App) focusTodosHeader60(t *tokens60, right float32) {
	addW := float32(114)
	weekW := float32(98)
	weekLabel := "本周复盘 ›"
	if a.focusView60 == 1 {
		weekLabel = "返回今日 ›"
	}
	Button60(t, "本周概览", right-addW-12-weekW, 18, weekW, 34, weekLabel, "", 1, true, func() {
		if a.focusView60 == 1 {
			a.focusView60 = 0
			a.todoFilter60 = 0
		} else {
			a.focusView60 = 1
		}
	})
	Button60(t, "新建待办", right-addW, 18, addW, 34, "新建待办", "add", 0, true, func() {
		a.openTodoDialog("")
	})
}

func (a *App) focusTodos60Page(x, y, w float32) float32 {
	a.usage60.observe(a.State, a.now60())
	t := theme60(&a.Palette)
	const gap float32 = 16
	cursor := y

	// 分区 1：专注计时与待办清单（COUI 17 分类标题 + 双列 24dp 大圆角卡）
	cursor = couiCategory60(&t, "专注计时与待办清单", x, cursor, w)
	leftW := (w - gap) * 380 / 950
	rightW := w - leftW - gap
	const cardH = 670
	a.focusSessionCard60(&t, x, cursor, leftW, cardH)
	a.todoListCard60(&t, x+leftW+gap, cursor, rightW, cardH)
	cursor += cardH + gap

	// 分区 2：用机时长与日程日历（从原概览页完整拆入，与专注和待办形成闭环）
	cursor = couiCategory60(&t, "用机时长与日程日历", x, cursor, w)
	const lowerH float32 = 256
	if w >= 720 {
		usageW := (w - gap) * 560 / 950
		calW := w - gap - usageW
		a.usageCard60(&t, x, cursor, usageW, lowerH)
		a.calendarCard60(&t, x+usageW+gap, cursor, calW, lowerH)
		return cursor + lowerH
	}
	a.usageCard60(&t, x, cursor, w, lowerH)
	cursor += lowerH + gap
	a.calendarCard60(&t, x, cursor, w, lowerH)
	return cursor + lowerH
}

// ---------------------------------------------------------------------------
// Focus session

func (a *App) focusSessionCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 14)
	heading60("专注中", x+20, y+16, 15, t.text, 140)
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
	// TODO(mygo 1.0): .Left(statusX - 12) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(Col(statusColor)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(statusX-12), s.Top(y+23), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(statusColor))).IgnoreInput(true)
	rightLabel60(statusText, statusX, y+17, statusW, 12, t.secondary, false)

	// 4 模式选择器：番茄钟 / 倒计时 / 秒表 / 流程
	segmented60(t, []string{"番茄钟", "倒计时", "秒表", "流程"}, x+20, y+48, w-40, 32, focusUI.mode, func(i int) {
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

	task, hasTask := a.focusTask60()
	if hasTimer {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			task, hasTask = linked, true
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
	a.focusRing60(t, ringX, ringY, size, fraction)
	centeredWeight60(clock, ringX, ringY+size/2-49, size, 70, 52, t.text, 600)
	centered60(subtitle, ringX, ringY+size/2+16, size, 22, 13, t.secondary, 400)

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
		chipSelectRow60(t, "focus-pomo-min", []string{"15分", "25分", "45分"}, sel, x+20, barY, w-112, 28, 6, func(i int) {
			focusUI.minutes = presets[i]
			focusUI.seconds = presets[i] * 60
		})
		Button60(t, "番茄参数", x+w-84, barY, 64, 28, "参数", "", 1, true, a.openTimerPrefs)
	case 1:
		presets := []int{5, 15, 30, 60}
		sel := -1
		for i, m := range presets {
			if focusUI.minutes == m && (focusUI.seconds == 0 || focusUI.seconds == m*60) {
				sel = i
			}
		}
		chipSelectRow60(t, "focus-cd-min", []string{"5分", "15分", "30分", "60分"}, sel, x+20, barY, w-112, 28, 6, func(i int) {
			focusUI.minutes = presets[i]
			focusUI.seconds = presets[i] * 60
		})
		Button60(t, "倒计时自定义", x+w-84, barY, 64, 28, "自定义", "", 1, true, a.openTimerPrefs)
	case 2:
		lapInfo := "点击开始正向计时，随时分段计次"
		canLap := hasTimer && timer.Mode == "stopwatch" && timer.Running
		if hasTimer && timer.Mode == "stopwatch" {
			lapInfo = fmt.Sprintf("当前已计次 %d 段", len(timer.Laps))
		}
		label60(lapInfo, x+22, barY+6, 12, t.secondary, 400, w-116)
		Button60(t, "秒表计次", x+w-84, barY, 64, 28, "计次", "", 1, canLap, func() {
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
		label60(chain, x+22, barY+6, 12, t.secondary, 400, w-160)
		Button60(t, "流程模板", x+w-136, barY, 56, 28, "模板", "", 1, true, func() {
			focusDialog.kind = fdTemplates
		})
		Button60(t, "流程编辑", x+w-74, barY, 54, 28, "编辑", "", 1, true, func() {
			if hasTimer && timer.Mode == "workflow" {
				a.openWorkflow60(&timer)
			} else {
				a.openWorkflow60(nil)
			}
		})
	}

	infoY := y + h - 168
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(infoY), s.Width(w-40), s.Height(54), s.Radius(10), s.Background(Col(t.inset))).IgnoreInput(true)
	label60("当前任务", x+34, infoY+8, 12, t.muted, 400, w-68)
	if hasTask {
		label60(task.Title, x+34, infoY+27, 13, t.text, 500, w-68)
	} else {
		label60("在右侧点击选择待办，关联本次专注", x+34, infoY+27, 13, t.secondary, 400, w-68)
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
	Button60(t, primary, x+20, btnY, mainW, 40, primary, "", 0, true, func() {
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
	Button60(t, "结束", x+w-20-88, btnY, 88, 40, "结束", "", 1, hasTimer, func() {
		if !hasTimer {
			return
		}
		a.timerAction(timer.ID, "delete")
	})
	a.focusStatsCard60(t, x+20, y+h-56, w-40, 36)
}

func (a *App) focusStatsCard60(t *tokens60, x, y, w, h float32) {
	date, _ := a.todoNow()
	done := 0
	for _, todo := range a.todayTodos60() {
		if todoDone(todo, date) {
			done++
		}
	}
	items := [][2]string{{"今日完成", fmt.Sprintf("%d 项", done)}, {"深度专注", compactDuration60(a.focusToday60())}}
	width := (w - 10) / 2
	// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	for i, item := range items {
		left := x + float32(i)*(width+10)
		// TODO(mygo 1.0): .Left(left) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(left), s.Top(y), s.Width(width), s.Height(h), s.Radius(10), s.Background(Col(t.inset))).IgnoreInput(true)
		label60(item[0], left+12, y+10, 12, t.secondary, 400, width-24)
		rightLabel60(item[1], left+12, y+10, width-24, 12, t.text, true)
	}
}

func (a *App) focusRing60(t *tokens60, x, y, size float32, fraction float64) {
	// Minute ticks sit outside the progress rail, centered on the same ring.
	ui.Box().Style(s.Position(s.Absolute), s.Left(x-8), s.Top(y-8), s.Width(size+16), s.Height(size+16)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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
	ring60(x, y, size, 5, fraction, t.blue, t.control)
}

// ---------------------------------------------------------------------------
// Todo list

type todoGroup60 struct {
	title string
	items []goTodo
}

func (a *App) todoListCard60(t *tokens60, x, y, w, maxH float32) float32 {
	date, _ := a.todoNow()
	totalToday := len(a.todayTodos60())
	groups := a.todoGroups60()

	var hasItems bool
	for _, g := range groups {
		hasItems = hasItems || len(g.items) > 0
	}
	h := maxH

	card60(t, x, y, w, h, 14)
	heading60("待办清单", x+20, y+18, 15, t.text, 110)
	labels := []string{fmt.Sprintf("今日 %d", totalToday), "计划", "已完成"}
	segW := float32(204)
	segmented60(t, labels, x+w-20-segW, y+14, segW, 32, a.todoFilter60, func(i int) {
		a.todoFilter60 = i
		a.focusView60 = 0
	})

	inputY := y + 58
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	field := ui.Box().Style(s.Position(s.Absolute), s.Left(x+20), s.Top(inputY), s.Width(w-40), s.Height(40), s.Radius(10), s.Background(Col(t.inset)))
	field.Children(func() {
		icon60("plus", 14, 12, 16, t.blue)
		draftSig := ui.NewSignal(a.todoDraft60)
		ui.Effect(func() { a.todoDraft60 = draftSig.Get() })
		input := ui.TextInputBase(draftSig).
			Placeholder("添加新待办…").
			OnSubmit(func() {
				a.sendFocusTodo60(date)
			})
		input.Style(s.Position(s.Absolute), s.Left(36), s.Top(11), s.Width(w-64), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label("添加新待办")
	})

	listTop := inputY + 52
	listBottom := y + h - 46
	listH := listBottom - listTop
	scrollArea := ui.Box().Style(s.Position(s.Absolute), s.Left(x+12), s.Top(listTop), s.Width(w-24), s.Height(listH), s.Overflow(s.Clip))
	scrollArea.Children(func() {
		scroller := ui.ScrollView().Scrollbars(false).Style(s.Width(s.Fill), s.Height(s.Fill)).TrackScroll(ensureScroll(&a.Scroll[11]))
		scroller.Children(func() {
			cursor := float32(0)
			if !hasItems {
				label60("这里还是空的", 10, 12, 14, t.text, 600, w-44)
				label60("写下一件想完成的事。", 10, 38, 12, t.secondary, 400, w-44)
				cursor = 72
			} else {
				for _, group := range groups {
					if len(group.items) == 0 {
						continue
					}
					activeGroup := group.title == "进行中" || group.title == "本周进行中"
					label60(group.title, 10, cursor+4, 12, t.secondary, 500, 160)
					cursor += 28
					for i, todo := range group.items {
						a.todoListRow60(t, todo, 0, cursor, w-24, 48, date, activeGroup)
						if i < len(group.items)-1 {
							rule60(t, 36, cursor+47, w-70)
						}
						cursor += 48
					}
					cursor += 8
				}
			}
			ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(cursor), s.Width(1), s.Height(1)).IgnoreInput(true)
		})
	})

	footerY := y + h - 32
	label60("悬停待办，点图钉可置顶到灵动岛", x+20, footerY, 12, t.muted, 400, w-150)
	Button60(t, "归档已完成", x+w-112, footerY-6, 92, 28, "归档已完成", "", 2, true, func() {
		a.todoFilter60 = 2
	})
	return h
}

func (a *App) todoGroups60() []todoGroup60 {
	date, _ := a.todoNow()
	all := a.todoItems()
	if a.focusView60 == 1 {
		// Current Monday-to-Sunday week, including daily items.
		now := a.now60()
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
		activeID := ""
		if focus, ok := a.focusTask60(); ok && !todoDone(focus, date) {
			activeID = focus.ID
		}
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

func sortTodosByTime60(items []goTodo) {
	for i := 1; i < len(items); i++ {
		for j := i; j > 0; j-- {
			a, b := items[j-1], items[j]
			if a.Date > b.Date || (a.Date == b.Date && a.Time > b.Time) {
				items[j-1], items[j] = b, a
				continue
			}
			break
		}
	}
}

func (a *App) todoListRow60(t *tokens60, todo goTodo, x, y, w, h float32, date string, active bool) {
	done := todoDone(todo, date)
	row := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(10), s.Cursor(s.CursorPointer)).Label("待办：" + todo.Title)
	hoveredSig := ui.NewSignal(false)
	row.OnHover(func(in bool) { hoveredSig.Set(in) })
	if active {
		row.Style(s.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha)))
	} else {
		row.Style(s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
	}
	// TODO(mygo 1.0): this handler changes a.focusTaskID60, a.todoFilter60, a.focusView60, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
	row.OnClick(func() {
		if !done {
			a.focusTaskID60 = todo.ID
			a.todoFilter60 = 0
			a.focusView60 = 0
		}
	})
	row.Children(func() {
		checkLeft := float32(12)
		check := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(checkLeft), s.Top((h-16)/2), s.Width(16), s.Height(16), s.Radius(8), s.Cursor(s.CursorPointer)).Label("完成：" + todo.Title)
		check.OnClick(func() {
			a.command("todoComplete", map[string]any{"id": todo.ID, "completed": !done})
		})
		check.Children(func() {
			// TODO(mygo 1.0): this switch runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			switch {
			case done:
				// TODO(mygo 1.0): .Background(Col(t.blue)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(16), s.Height(16), s.Radius(8), s.Background(Col(t.blue))).IgnoreInput(true)
				icon60("check", 2, 2, 12, t.onBlue)
			case active:
				// TODO(mygo 1.0): .Border(Col(t.focus)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(16), s.Height(16), s.Radius(8), s.BorderWidth(1.8), s.BorderColor(Col(t.focus))).IgnoreInput(true)
				// TODO(mygo 1.0): .Background(Col(t.focus)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(5), s.Top(5), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(t.focus))).IgnoreInput(true)
			default:
				// TODO(mygo 1.0): .Border(AlphaCol(t.muted, .55)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(16), s.Height(16), s.Radius(8), s.BorderWidth(1.5), s.BorderColor(AlphaCol(t.muted, .55))).IgnoreInput(true)
			}
		})
		ink := t.text
		weight := 400
		if done {
			ink = t.muted
		} else if active {
			weight = 500
		}
		titleX := float32(36)
		label60(todo.Title, titleX, (h-18)/2, 13, ink, weight, w-210)

		right := a.todoRowWhen60(todo, date, done, active)
		now := a.now60()
		tomorrowStr := now.AddDate(0, 0, 1).Format("2006-01-02")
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
		hovered := hoveredSig.Peek()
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
			rightLabel60(right, rightEnd-rightW, (h-16)/2, rightW, 12, rightInk, rightBold)
		}

		// §6.3 日期标签统一中性风格（bg.inset + secondary）；仅逾期用 sem.critical，2小时内用 sem.warning
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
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
			// TODO(mygo 1.0): .Left(chipX) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(tagBg) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(chipX), s.Top((h-22)/2), s.Width(chipW), s.Height(22), s.Radius(6), s.Background(tagBg)).IgnoreInput(true)
			centered60(tag, chipX, (h-22)/2, chipW, 22, 12, tagColor, 500).IgnoreInput(true)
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
		ui.Box().Style(s.Position(s.Absolute), s.Left(w-40), s.Top((h-14)/2), s.Width(14), s.Height(14)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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
		ui.Box().Style(s.Position(s.Absolute), s.Left(w-22), s.Top((h-14)/2), s.Width(13), s.Height(14)).IgnoreInput(true).Draw(func(pc *ui.Painter, r ui.Rect) {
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
	if done {
		if todo.Time != "" {
			return strings.TrimSpace(todo.Time + " 完成")
		}
		return "已完成"
	}
	if active {
		if timer, ok := a.currentGoTimer60(); ok && timer.TodoID == todo.ID {
			state := "计时中 "
			if !timer.Running {
				state = "已暂停 "
			}
			return state + timer.clock()
		}
	}
	if todo.Date != "" && todo.Date > date {
		if todo.Date == a.now60().AddDate(0, 0, 1).Format("2006-01-02") {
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
