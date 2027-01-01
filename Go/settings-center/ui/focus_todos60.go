// D — DotIsle 1.0 focus and todos page. The left card is the live focus
// session, the right card is the real todo store with today/plan/completed
// filters. Both use the same routes as the legacy pages and the island engine.
package ui

import (
	"fmt"
	"strings"
	"time"

	"dotisle/settings/island"
	"dotisle/settings/themes"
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

// ---------------------------------------------------------------------------
// Focus session

// ---------------------------------------------------------------------------
// Todo list

type todoGroup60 struct {
	title string
	items []goTodo
}

func (a *App) todoListCard60(t *tokens60, x, y, w, h float32) {
	date, _ := a.todoNow()
	card60(t, x, y, w, h, 0)
	labels := []string{fmt.Sprintf("今日 %d", len(a.todayTodos60())), "计划", "已完成"}
	left := x + 10
	for i, label := range labels {
		tabW := textWidth60(label, 13) + 28
		tabItem60(t, fmt.Sprintf("todo-filter-%d", i), label, label, left, y+6, tabW, 40, a.todoFilter60 == i && a.focusView60 == 0, func() {
			a.todoFilter60 = i
			a.focusView60 = 0
		})
		left += tabW + 4
	}
	rule60(t, x, y+45, w)
	rightLabel60("待办清单", x+w-116, y+15, 100, 12, t.muted, false)

	const inputH float32 = 38
	inputY := y + 60
	todoInputKeyed60(t, x+16, inputY, w-32-76, inputH, "focus-todo-add", "添加新待办", "添加新待办…", &a.todoDraft60, &a.todoDraftSig60, &a.todoInputFocused60, func() { a.sendFocusTodo60(date) })
	Button60(t, "todo-submit", x+w-16-68, inputY, 68, inputH, "添加", "", ButtonKindPrimary, true, func() {
		if strings.TrimSpace(a.todoDraft60) != "" {
			a.sendFocusTodo60(date)
		}
	})

	listY, footH := inputY+inputH+10, float32(40)
	listW, listH := w-16, y+h-footH-listY
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+8), s.Top(listY), s.Width(listW), s.Height(listH), s.Overflow(s.Clip)).Children(func() {
		todoScrollSt := ensureScroll(&a.Scroll[11])
		todoScroller := ui.ScrollView().Scrollbars(false).Style(s.Width(s.Fill), s.Height(s.Fill)).TrackScroll(todoScrollSt)
		if a.Win != nil {
			attachSmoothWheel(&todoScroller, todoScrollSt, 2.2)
		}
		todoScroller.Children(func() {
			const rowH float32 = 44
			cursor := float32(0)
			for _, group := range a.todoGroups60() {
				if len(group.items) == 0 {
					continue
				}
				label60(group.title, 10, cursor+6, 12, t.muted, 500, 160)
				cursor += 30
				for _, todo := range group.items {
					a.todoListRow60(t, todo, 0, cursor, listW, rowH, date, group.title == "进行中" || group.title == "本周进行中")
					cursor += rowH
				}
				cursor += 8
			}
			if cursor == 0 {
				icon60("list_todo", listW/2-14, listH/2-60, 28, t.muted).IgnoreInput(true)
				centered60("这里还是空的", 0, listH/2-20, listW, 24, 15, t.text, 500)
				centered60("写下一件想完成的事。", 0, listH/2+6, listW, 20, 13, t.muted, 400)
			}
			ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(cursor), s.Width(1), s.Height(1)).IgnoreInput(true)
		})
	})
	rule60(t, x, y+h-footH, w)
	label60("点击待办，关联到右侧的计时器", x+16, y+h-footH+12, 12, t.muted, 400, w-32)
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
	if a.todoEditID60 == todo.ID {
		ui.Box().Key("todo-row-edit-"+todo.ID).Style(
			s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
			s.Radius(themes.RadiusControl60), s.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha)),
		).Children(func() {
			inputW := max(float32(100), w-124)
			todoInputKeyed60(t, 8, (h-30)/2, inputW, 30, "focus-todo-edit-"+todo.ID, "编辑待办标题", "输入待办标题…", &a.todoEditDraft60, &a.todoEditDraftSig60, &a.todoInputFocused60, func() {
				a.saveEditedFocusTodo60(todo)
			})
			Button60(t, "todo-edit-save-"+todo.ID, w-108, (h-28)/2, 48, 28, "保存", "", ButtonKindPrimary, true, func() {
				a.saveEditedFocusTodo60(todo)
			}).Label("保存待办 " + todo.Title)
			Button60(t, "todo-edit-cancel-"+todo.ID, w-54, (h-28)/2, 48, 28, "取消", "", ButtonKindSecondary, true, func() {
				a.cancelEditFocusTodo60()
			}).Label("取消编辑 " + todo.Title)
		})
		return
	}

	const actionZoneW float32 = 62
	rowBox := ui.Box().Key("todo-row-"+todo.ID).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(themes.RadiusControl60), ui.Animate(&ui.Transition{Animation: ui.Snappy}),
	)
	if active {
		rowBox.Style(s.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha)))
	} else {
		rowBox.Style(s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
	}
	rowBox.Children(func() {
		rowBtn := ui.ButtonBase().Key("todo-row-main-"+todo.ID).Style(
			s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(max(float32(60), w-actionZoneW)), s.Height(h),
			s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		).Label("待办：" + todo.Title)
		rowBtn.OnClick(func() {
			if !done {
				a.focusTaskID60 = todo.ID
				a.todoFilter60 = 0
				a.focusView60 = 0
				a.requestRebuild()
			}
		})
		rowBtn.Children(func() {
			a.todoCheck60(t, todo, 10, (h-16)/2, done, active)
			ink := t.text
			weight := 400
			if done {
				ink = t.muted
			} else if active {
				weight = 500
			}
			titleX := float32(36)
			label60(todo.Title, titleX, (h-18)/2, 13, ink, weight, max(float32(60), w-226))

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
			rightEnd := max(float32(60), w-actionZoneW-8)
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
				ui.Box().Style(s.Position(s.Absolute), s.Left(chipX), s.Top((h-22)/2), s.Width(chipW), s.Height(22), s.Radius(11), s.Background(tagBg)).IgnoreInput(true)
				centered60(tag, chipX, (h-22)/2, chipW, 22, 12, tagColor, 500).IgnoreInput(true)
			}
		})

		// 右侧独立可交互操作按钮：编辑与删除，不与整行关联点击冲突
		editBtn := ui.ButtonBase().Key("todo-edit-"+todo.ID).Style(
			s.Position(s.Absolute), s.Left(w-56), s.Top((h-24)/2), s.Width(24), s.Height(24),
			s.Radius(6), s.Cursor(s.CursorPointer), s.Hover(s.Background(hoverFill60(t))),
		).Label("编辑待办 " + todo.Title).Tooltip("编辑待办")
		editBtn.OnClick(func() {
			a.startEditFocusTodo60(todo)
		})
		editBtn.Children(func() {
			icon60("edit", 5, 5, 14, t.secondary).IgnoreInput(true)
		})

		delBtn := ui.ButtonBase().Key("todo-delete-"+todo.ID).Style(
			s.Position(s.Absolute), s.Left(w-28), s.Top((h-24)/2), s.Width(24), s.Height(24),
			s.Radius(6), s.Cursor(s.CursorPointer), s.Hover(s.Background(AlphaCol(t.red, 0.14))),
		).Label("删除待办 " + todo.Title).Tooltip("删除待办")
		delBtn.OnClick(func() {
			a.deleteFocusTodo60(todo)
		})
		delBtn.Children(func() {
			icon60("delete", 5, 5, 14, t.red).IgnoreInput(true)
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

func (a *App) startEditFocusTodo60(todo goTodo) {
	a.todoEditID60 = todo.ID
	a.todoEditDraft60 = todo.Title
	if a.todoEditDraftSig60 != nil {
		a.todoEditDraftSig60.Set(todo.Title)
	}
	a.requestRebuild()
}

func (a *App) cancelEditFocusTodo60() {
	a.todoEditID60 = ""
	a.todoEditDraft60 = ""
	a.todoInputFocused60 = false
	if a.todoEditDraftSig60 != nil {
		a.todoEditDraftSig60.Set("")
	}
	a.requestRebuild()
}

func (a *App) saveEditedFocusTodo60(todo goTodo) {
	title := strings.TrimSpace(a.todoEditDraft60)
	if title == "" {
		a.cancelEditFocusTodo60()
		return
	}
	color := todo.Color
	if color == "" {
		color = "#0088FF"
	}
	payload := map[string]any{
		"id":      todo.ID,
		"title":   title,
		"date":    todo.Date,
		"time":    todo.Time,
		"content": todo.Content,
		"daily":   todo.Daily,
		"color":   color,
	}
	a.todoEditID60 = ""
	a.todoEditDraft60 = ""
	if a.onCommand != nil {
		a.onCommand("todoSave", payload)
		a.requestRebuild()
		return
	}
	a.startAsync(func() {
		reply, err := island.Request("todoSave", payload)
		a.applyAsync(func() {
			a.applyCommandReply("todoSave", reply, err)
			a.Refresh()
		})
	})
}

func (a *App) deleteFocusTodo60(todo goTodo) {
	if a.focusTaskID60 == todo.ID {
		a.focusTaskID60 = ""
	}
	if a.todoEditID60 == todo.ID {
		a.todoEditID60 = ""
		a.todoEditDraft60 = ""
	}
	a.command("todoDelete", map[string]any{"id": todo.ID})
}

func (a *App) sendFocusTodo60(date string) {
	title := strings.TrimSpace(a.todoDraft60)
	if title == "" {
		return
	}
	payload := map[string]any{"id": "", "title": title, "date": date, "time": "", "content": "", "daily": false, "color": "#0088FF"}
	a.todoDraft60 = ""
	if a.todoDraftSig60 != nil {
		a.todoDraftSig60.Set("")
	}
	a.startAsync(func() {
		reply, err := island.Request("todoSave", payload)
		a.applyAsync(func() {
			a.applyCommandReply("todoSave", reply, err)
			a.Refresh()
		})
	})
}
