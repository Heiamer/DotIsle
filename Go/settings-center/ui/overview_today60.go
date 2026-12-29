package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"time"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// focusCard60 is the compact timer: ring, preset lengths, one action.
func (a *App) focusCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "timer", tr(i18n.KeyWidgetFocusTitle), x, y, w)
	task, hasTask := a.focusTask60()
	timer, hasTimer := a.currentGoTimer60()
	if hasTimer {
		if linked, ok := a.todoByID60(timer.TodoID); ok {
			task, hasTask = linked, true
		} else if timer.Name != "" {
			task.Title, hasTask = timer.Name, true
		}
	}
	clock, subtitle, fraction := fmt.Sprintf("%02d:00", deckMinutes), tr(i18n.KeyUiOverviewToday60062e5e67), 0.0
	if hasTimer {
		clock, subtitle, fraction = timer.clock(), timer.subtitle(), timer.progress()
	}

	const actionH, presetH float32 = 34, 30
	bodyH := h - 46 - 14 - actionH - 10 - presetH - 12
	size := min(float32(104), bodyH-16)
	ringY := top + (bodyH-size)/2 + 4
	ring60(x+18, ringY, size, 6, fraction, t.focus, t.inset)
	centeredWeight60(clock, x+18, ringY, size, size, 17, t.text, 600)

	tx, tw := x+18+size+16, w-size-50
	mid := ringY + size/2
	title, ink := tr(i18n.KeyUiOverviewToday607f0774e1), t.secondary
	if hasTask {
		title, ink = task.Title, t.text
	}
	label60(title, tx, mid-22, 13, ink, 500, tw).Tooltip(title)
	label60(subtitle, tx, mid+2, 12, t.muted, 400, tw)

	presets := []int{15, 25, 45}
	selected := -1
	for i, minutes := range presets {
		if deckMinutes == minutes {
			selected = i
		}
	}
	actionY := y + h - 14 - actionH
	segmented60(t, []string{tr(i18n.KeyUiOverviewToday605f389b78), tr(i18n.KeyUiOverviewToday60B6a156b6), tr(i18n.KeyUiExtensions20847a053d)}, x+14, actionY-10-presetH, w-28, presetH, selected, func(i int) {
		deckMinutes = presets[i]
		focusUI.minutes = presets[i]
		focusUI.seconds = presets[i] * 60
	})
	label, action := tr(i18n.KeyCommonActionStartFocus), "start"
	if hasTimer {
		action = timer.primaryAction()
		if text := map[string]string{"pause": tr(i18n.KeyWidgetMenuPauseFocus), "resume": tr(i18n.KeyWidgetMenuResumeFocus), "next": tr(i18n.KeyUiDashboard8915da48), "restart": tr(i18n.KeyUiFocusSession60F17fc9b7)}[action]; text != "" {
			label = text
		}
	}
	Button60(t, label, x+14, actionY, w-28, actionH, label, "", ButtonKindPrimary, true, func() {
		if !hasTimer {
			payload := map[string]any{"mode": "pomodoro", "duration": deckMinutes * 60, "focus": deckMinutes * 60, "rest": 300, "rounds": 1}
			if hasTask {
				payload["name"], payload["todoId"] = task.Title, task.ID
			}
			a.sendTimerCreate(payload)
			return
		}
		if action != "start" {
			a.timerAction(timer.ID, action)
		}
	})
}

func (a *App) todosCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "list_todo", tr(i18n.KeyWidgetTodoTodayTitle), x, y, w)
	date, _ := a.todoNow()
	items, done := a.todayTodos60(), 0
	for _, todo := range items {
		if todoDone(todo, date) {
			done++
		}
	}
	label60(fmt.Sprintf("%d / %d", done, len(items)), x+106, y+15, 12, t.muted, 400, 50)
	Button60(t, tr(i18n.KeyUiOverviewToday6001105ea4), x+w-60, y+8, 52, 30, tr(i18n.KeyUiDesktopApple778fc8f9), "", ButtonKindText, true, func() {
		a.todoFilter60 = 0
		a.navigate(PageFocus60)
	})

	const rowH, inputH float32 = 38, 34
	inputY := y + h - 12 - inputH
	rows := max(1, int((inputY-top-8)/rowH))
	if len(items) == 0 {
		centered60(tr(i18n.KeyUiOverviewToday6065ea8ed1), x, top, w, inputY-top, 13, t.muted, 400)
	}
	for i, todo := range items {
		if i >= rows {
			break
		}
		a.todoRow60(t, todo, x+6, top+4+float32(i)*rowH, w-12, rowH, date)
	}
	todoInput60(t, x+12, inputY, w-24, inputH, tr(i18n.KeyUiOverviewToday60Eb2a598c), tr(i18n.KeyUiOverviewToday605658e29d), &a.overviewTodoDraft, a.sendQuickTodo60)
}

// todoInput60 is the one-line field that adds a todo on Enter.
func todoInput60(t *tokens60, x, y, w, h float32, label, hint string, draft *string, submit func()) {
	field := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(themes.RadiusControl60),
		s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t))
	field.Children(func() {
		icon60("add", 10, (h-17)/2, 15, t.muted).IgnoreInput(true)
		text := ui.NewSignal(*draft)
		ui.Effect(func() { *draft = text.Get() })
		ui.TextInputBase(text).Placeholder(hint).
			OnTextKey(func(k ui.TextKey) bool {
				if k.Mods != 0 || k.Key != ui.KeyEnter {
					return false
				}
				*draft = k.Text()
				submit()
				return true
			}).
			Style(s.Position(s.Absolute), s.Left(32), s.Top((h-20)/2), s.Width(w-44), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label(label)
	})
}

func (a *App) calendarCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	now := a.now60()
	month := time.Date(now.Year(), now.Month(), 1, 0, 0, 0, 0, now.Location()).AddDate(0, a.calendarMonthOffset60, 0)
	heading60(fmt.Sprintf(tr(i18n.KeyUiOverviewToday604fdecc39), month.Year(), int(month.Month())), x+16, y+13, 14, t.text, 130)
	shift := func(by int) func() {
		return func() {
			a.calendarMonthOffset60 += by
			a.requestRebuild()
		}
	}
	shellIconButton60(t, "ov-month-prev", tr(i18n.KeyUiOverviewToday6069bb1687), "chevron_left", x+w-72, y+8, 30, shift(-1))
	shellIconButton60(t, "ov-month-next", tr(i18n.KeyUiOverviewToday608c9b38e2), "chevron_right", x+w-40, y+8, 30, shift(1))
	if a.calendarMonthOffset60 != 0 {
		Button60(t, tr(i18n.KeyUiOverviewToday60Ffee45ca), x+w-124, y+8, 48, 30, tr(i18n.KeyCommonDayToday), "", ButtonKindText, true, func() { a.calendarMonthOffset60 = 0 }).Label(tr(i18n.KeyUiOverviewToday60Ffee45ca))
	}

	cellW := (w - 24) / 7
	for i, name := range [...]string{tr(i18n.KeyCommonWeekdayShortMon), tr(i18n.KeyCommonWeekdayShortTue), tr(i18n.KeyCommonWeekdayShortWed), tr(i18n.KeyCommonWeekdayShortThu), tr(i18n.KeyCommonWeekdayShortFri), tr(i18n.KeyCommonWeekdayShortSat), tr(i18n.KeyCommonWeekdayShortSun)} {
		centered60(name, x+12+float32(i)*cellW, y+42, cellW, 20, 12, t.muted, 400)
	}
	offset := (int(month.Weekday()) + 6) % 7
	days := month.AddDate(0, 1, -1).Day()
	weeks := (offset + days + 6) / 7
	rowH := min(float32(36), (h-64-10)/float32(weeks))
	due := map[string]bool{}
	for _, todo := range a.todoItems() {
		if todo.Date != "" && !todo.Completed {
			due[todo.Date] = true
		}
	}
	badge := min(float32(26), rowH-2)
	for day := 1; day <= days; day++ {
		index := offset + day - 1
		cx, cy := x+12+float32(index%7)*cellW, y+64+float32(index/7)*rowH
		today := a.calendarMonthOffset60 == 0 && day == now.Day()
		ink, weight := t.secondary, 400
		if today {
			ui.Box().Style(s.Position(s.Absolute), s.Left(cx+(cellW-badge)/2), s.Top(cy+(rowH-badge)/2), s.Width(badge), s.Height(badge), s.Radius(badge/2), s.Background(Col(t.blue))).IgnoreInput(true)
			ink, weight = t.onBlue, 600
		} else if due[month.AddDate(0, 0, day-1).Format("2006-01-02")] {
			ui.Box().Style(s.Position(s.Absolute), s.Left(cx+cellW/2-2), s.Top(cy+rowH/2+9), s.Width(4), s.Height(4), s.Radius(2), s.Background(Col(t.focus))).IgnoreInput(true)
		}
		centered60(fmt.Sprintf("%d", day), cx, cy, cellW, rowH, 13, ink, weight)
	}
}
