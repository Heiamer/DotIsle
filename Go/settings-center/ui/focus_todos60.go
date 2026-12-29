// D — DotIsle 1.0 focus and todos page. The left card is the live focus
// session, the right card is the real todo store with today/plan/completed
// filters. Both use the same routes as the legacy pages and the island engine.
package ui

import (
	"dotisle/settings/i18n"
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
	labels := []string{fmt.Sprintf(tr(i18n.KeyUiFocusTodos609d5c1541), len(a.todayTodos60())), tr(i18n.KeyUiFocusTodos60C17bb5de), tr(i18n.KeyCommonStatusCompleted)}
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
	rightLabel60(tr(i18n.KeyUiDesktopAppleFebc09d1), x+w-116, y+15, 100, 12, t.muted, false)

	const inputH float32 = 38
	inputY := y + 60
	todoInput60(t, x+16, inputY, w-32-76, inputH, tr(i18n.KeyUiFocusTodos60A49b42f0), tr(i18n.KeyUiFocusTodos60F4819a60), &a.todoDraft60, func() { a.sendFocusTodo60(date) })
	Button60(t, "todo-submit", x+w-16-68, inputY, 68, inputH, tr(i18n.KeyUiFocusTodos6094191ce2), "", ButtonKindPrimary, true, func() {
		if strings.TrimSpace(a.todoDraft60) != "" {
			a.sendFocusTodo60(date)
		}
	})

	listY, footH := inputY+inputH+10, float32(40)
	listW, listH := w-16, y+h-footH-listY
	ui.Box().Style(s.Position(s.Absolute), s.Left(x+8), s.Top(listY), s.Width(listW), s.Height(listH), s.Overflow(s.Clip)).Children(func() {
		ui.ScrollView().Scrollbars(true).Style(s.Width(s.Fill), s.Height(s.Fill)).TrackScroll(ensureScroll(&a.Scroll[11])).Children(func() {
			const rowH float32 = 44
			cursor := float32(0)
			for _, group := range a.todoGroups60() {
				if len(group.items) == 0 {
					continue
				}
				label60(group.title, 10, cursor+6, 12, t.muted, 500, 160)
				cursor += 30
				for _, todo := range group.items {
					a.todoListRow60(t, todo, 0, cursor, listW, rowH, date, group.title == tr(i18n.KeyWidgetFocusInProgress) || group.title == tr(i18n.KeyUiFocusTodos602ef44898))
					cursor += rowH
				}
				cursor += 8
			}
			if cursor == 0 {
				icon60("list_todo", listW/2-14, listH/2-60, 28, t.muted).IgnoreInput(true)
				centered60(tr(i18n.KeyUiFocusTodos6031aa41f0), 0, listH/2-20, listW, 24, 15, t.text, 500)
				centered60(tr(i18n.KeyUiFocusTodos600bdebcb5), 0, listH/2+6, listW, 20, 13, t.muted, 400)
			}
			ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(cursor), s.Width(1), s.Height(1)).IgnoreInput(true)
		})
	})
	rule60(t, x, y+h-footH, w)
	label60(tr(i18n.KeyUiFocusTodos6001719277), x+16, y+h-footH+12, 12, t.muted, 400, w-32)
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
		return []todoGroup60{{tr(i18n.KeyUiFocusTodos602ef44898), pending}, {tr(i18n.KeyCommonStatusCompleted), done}}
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
		return []todoGroup60{{tr(i18n.KeyUiFocusTodos60C17bb5de), pending}}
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
		return []todoGroup60{{tr(i18n.KeyCommonStatusCompleted), done}}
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
			groups = append(groups, todoGroup60{tr(i18n.KeyWidgetFocusInProgress), active})
		}
		if len(pending) > 0 {
			groups = append(groups, todoGroup60{tr(i18n.KeyUiFocusTodos60F9ddfd64), pending})
		}
		if len(done) > 0 {
			groups = append(groups, todoGroup60{tr(i18n.KeyCommonStatusCompleted), done})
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
	row := ui.ButtonBase().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer), ui.Animate(&ui.Transition{Animation: ui.Snappy})).Label(tr(i18n.KeyUiFocusTodos60C982d624) + todo.Title)
	hoveredSig := ui.NewSignal(false)
	row.OnHover(func(in bool) { hoveredSig.Set(in) })
	if active {
		row.Style(s.Background(AlphaCol(t.spec.BgRowActive.RGB, t.spec.BgRowActive.Alpha)))
	} else {
		row.Style(s.Hover(s.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))))
	}
	row.OnClick(func() {
		if !done {
			a.focusTaskID60 = todo.ID
			a.todoFilter60 = 0
			a.focusView60 = 0
			a.requestRebuild()
		}
	})
	row.Children(func() {
		a.todoCheck60(t, todo, 10, (h-16)/2, done, active)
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
				tag = tr(i18n.KeyUiFocusTodos605e4715ff)
			} else if todo.Date == "" || todo.Date == date {
				if todo.Time != "" {
					tag = tr(i18n.KeyUiFocusTodos60Af2b85af) + todo.Time
					if due, err := time.ParseInLocation("2006-01-02 15:04", date+" "+todo.Time, time.Local); err == nil {
						diff := due.Sub(now)
						if diff < 0 {
							tagUrgency = 2
						} else if diff <= 2*time.Hour {
							tagUrgency = 1
						}
					}
				} else {
					tag = tr(i18n.KeyCommonDayToday)
				}
			} else if todo.Date < date {
				tag = tr(i18n.KeyUiFocusTodos60Bf6fc7bf)
				tagUrgency = 2
			} else if todo.Date == tomorrowStr {
				tag = tr(i18n.KeyCommonDayTomorrow)
			} else if len(todo.Date) == 10 {
				tag = todo.Date[5:]
			} else {
				tag = todo.Date
			}
		}
		// 使用 ui.Dynamic 响应式订阅 hoveredSig.Get()，悬停进出时即时显隐图钉与跳转箭头并让位右侧标签。
		ui.Dynamic(func() {
			hovered := hoveredSig.Get()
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
	})
}

func (a *App) todoRowWhen60(todo goTodo, date string, done, active bool) string {
	if done {
		if todo.Time != "" {
			return strings.TrimSpace(todo.Time + tr(i18n.KeyUiFocusTodos60E982a747))
		}
		return tr(i18n.KeyCommonStatusCompleted)
	}
	if active {
		if timer, ok := a.currentGoTimer60(); ok && timer.TodoID == todo.ID {
			state := tr(i18n.KeyUiFocusTodos60D365ae80)
			if !timer.Running {
				state = tr(i18n.KeyUiFocusTodos60F027cad1)
			}
			return state + timer.clock()
		}
	}
	if todo.Date != "" && todo.Date > date {
		if todo.Date == a.now60().AddDate(0, 0, 1).Format("2006-01-02") {
			return tr(i18n.KeyCommonDayTomorrow)
		}
		if len(todo.Date) == 10 {
			return todo.Date[5:]
		}
		return todo.Date
	}
	if todo.Time != "" {
		return todo.Time + tr(i18n.KeyUiFocusTodos6071b71c60)
	}
	return tr(i18n.KeyCommonDayToday)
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
