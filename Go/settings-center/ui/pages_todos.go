// The todos page and its new/edit dialog, ported 1:1 from views.rs fn todos
// (959-1078) and the DialogKind::Todo branch of views.rs dialog (1207-1489),
// Original theme only. Layout constants, sizes and copy come from the Rust source.
package ui

import (
	"cmp"
	"dotisle/settings/i18n"
	"fmt"
	"slices"
	"time"

	"dotisle/settings/island"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// goTodo mirrors dotisle_domain::todos::Todo (camelCase wire format).
type goTodo struct {
	ID            string `json:"id"`
	Title         string `json:"title"`
	Content       string `json:"content"`
	Date          string `json:"date"`
	Time          string `json:"time"`
	Daily         bool   `json:"daily"`
	Color         string `json:"color"`
	Completed     bool   `json:"completed"`
	CompletedDate string `json:"completedDate"`
}

// todoItems parses the island snapshot's todos list.
func (a *App) todoItems() []goTodo {
	if a.State == nil {
		return nil
	}
	raw, ok := a.State["todos"].([]any)
	if !ok {
		return nil
	}
	items := make([]goTodo, 0, len(raw))
	for _, v := range raw {
		value, ok := v.(map[string]any)
		if !ok {
			continue
		}
		items = append(items, goTodo{
			ID:            stateString(value, "", "id"),
			Title:         stateString(value, "", "title"),
			Content:       stateString(value, "", "content"),
			Date:          stateString(value, "", "date"),
			Time:          stateString(value, "", "time"),
			Daily:         stateBool(value, "daily"),
			Color:         stateString(value, "", "color"),
			Completed:     stateBool(value, "completed"),
			CompletedDate: stateString(value, "", "completedDate"),
		})
	}
	return items
}

// todoNow reads the island clock: state keys today (date) and now (time),
// falling back to the local clock like todos::Now::local.
func (a *App) todoNow() (string, string) {
	date, _ := a.State["today"].(string)
	clock, _ := a.State["now"].(string)
	if date == "" || clock == "" {
		t := time.Now()
		if date == "" {
			date = t.Format("2006-01-02")
		}
		if clock == "" {
			clock = t.Format("15:04")
		}
	}
	return date, clock
}

// todoDone mirrors dotisle-todos engine: done = completed && (!daily || completed_date == today).
func todoDone(t goTodo, date string) bool {
	return t.Completed && (!t.Daily || t.CompletedDate == date)
}

// todoDialogDraft holds the Todo form until the fields move into App centrally.
var todoDialogDraft struct {
	id          string
	title       string
	date        string
	clock       string
	content     string
	daily       bool
	err         string
	initialized bool
}

// openTodoDialog prefills the draft (Action::EditTodo, model.rs 1310-1343).
func (a *App) openTodoDialog(id string) {
	date, clock := a.todoNow()
	todoDialogDraft.id = id
	todoDialogDraft.title = ""
	todoDialogDraft.date = date
	todoDialogDraft.clock = clock
	todoDialogDraft.content = ""
	todoDialogDraft.daily = false
	todoDialogDraft.err = ""
	todoDialogDraft.initialized = true
	if id != "" {
		for _, t := range a.todoItems() {
			if t.ID == id {
				todoDialogDraft.title = t.Title
				todoDialogDraft.date = t.Date
				todoDialogDraft.clock = t.Time
				todoDialogDraft.content = t.Content
				todoDialogDraft.daily = t.Daily
			}
		}
	}
	a.todoDialog = true
}

// todosPage mirrors views.rs fn todos at Original geometry. x/y/w arrive from
// root.go pageBody; everything below is positioned relative to them.
func (a *App) todosPage(x, y, w float32) float32 {
	p := &a.Palette
	s := &p.Scheme
	todos := a.todoItems()
	date, _ := a.todoNow()
	slices.SortStableFunc(todos, func(a, b goTodo) int {
		da, db := todoDone(a, date), todoDone(b, date)
		if da != db {
			if !da {
				return -1 // not-done first, like the Rust key (done, date, time)
			}
			return 1
		}
		if c := cmp.Compare(a.Date, b.Date); c != 0 {
			return c
		}
		return cmp.Compare(a.Time, b.Time)
	})
	pending, dueToday := 0, 0
	for _, t := range todos {
		if !todoDone(t, date) {
			pending++
			if t.Date == date || t.Daily {
				dueToday++
			}
		}
	}
	doneCount := len(todos) - pending
	var bottom float32
	if len(todos) == 0 {
		bottom = 452
	} else {
		bottom = 112 + float32(len(todos))*90
	}
	// TODO(mygo 1.0): .Height(bottom) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	page := ui.Box().Style(style.Margin(y, 0, 0, x), style.Width(w), style.Height(bottom))
	page.Children(func() {
		// 顶部极简光学统计概览三卡（待完成 / 今日待办 / 已完成）
		cardW := (w - 24) / 3
		stats := [3]struct {
			num, label string
			accent     uint32
		}{
			{fmt.Sprintf("%d", pending), tr(i18n.KeyUiPagesTodos688a292c), s.Primary},
			{fmt.Sprintf("%d", dueToday), tr(i18n.KeyUiPagesTodosD732db40), s.OnSurface},
			{fmt.Sprintf("%d", doneCount), tr(i18n.KeyCommonStatusCompleted), s.OnSurfaceVariant},
		}
		for i, st := range stats {
			sx := float32(i) * (cardW + 12)
			appleWidgetSurface(p, overviewRect{"", sx, 0, cardW, 74})
			Label(st.num, sx+20, 12, 26, st.accent, true, cardW-40)
			Label(st.label, sx+20, 44, 12, s.OnSurfaceVariant, false, cardW-40)
		}
		Label(fmt.Sprintf(tr(i18n.KeyUiPagesTodosF181f882), pending, len(todos)), 0, 86, 12.5, s.OnSurfaceVariant, false, w)
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if len(todos) == 0 {
			appleWidgetSurface(p, overviewRect{"", 0, 114, w, 336})
			// TODO(mygo 1.0): .Background(AlphaCol(s.Primary, .12)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(style.Position(style.Absolute), style.Left(w/2-42), style.Top(178), style.Width(84), style.Height(84), style.Radius(42), style.Background(AlphaCol(s.Primary, .12))).IgnoreInput(true)
			if svg := Symbol("eco"); svg != nil {
				// TODO(mygo 1.0): .TextColor(Col(s.Primary)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Icon(svg).Style(style.FontSize(42), style.TextColor(Col(s.Primary)), style.Position(style.Absolute), style.Left(w/2-21), style.Top(199))
			}
			CenteredText(tr(i18n.KeyUiPagesTodos5660b718), 0, 286, w, 40, 17, s.OnSurface, true)
			CenteredText(tr(i18n.KeyUiPagesTodosD5e2e450), 0, 334, w, 28, 13, s.OnSurfaceVariant, false)
			return
		}
		top := float32(114)
		for index, item := range todos {
			if y+top+78 >= a.scrollY() && y+top <= a.scrollY()+float32(clipH) {
				a.todoAgendaRow(item, index, 0, top, w, 78, index == 0, true)
			}
			top += 90
		}
	})
	return y + bottom
}

// winSize returns the current window size for dialog centering.
func winSize() (float32, float32) {
	c := ui.Current()
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	w, h := _sz.Width, _sz.Height
	return w, h
}

// todoDialogView is views.rs dialog for DialogKind::Todo: a 560×552 surface card
// centered over a 0.38 black backdrop (DialogBase, escape/outside click closes).
func (a *App) todoDialogView(w, h float32) {
	if !a.todoDialog {
		todoDialogDraft.initialized = false
		return
	}
	if !todoDialogDraft.initialized {
		a.openTodoDialog("") // header 新建待办 opens without prefilling
	}
	p := &a.Palette
	s := &p.Scheme
	const dw, dh = float32(560), float32(552)
	open := a.todoDialog
	dismissTodo := func() {
		a.todoDialog = false
		a.requestRebuild()
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismissTodo, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, 0.5)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(dw)).Style(style.Height(dh))
		overlayStyle(&panel, p)
		panel.Children(func() {
			title := tr(i18n.KeyUiPagesTodos7b9a51f1)
			if todoDialogDraft.id != "" {
				title = tr(i18n.KeyUiPagesHomeCards0a8982f4)
			}
			Label(title, 28, 24, 20, s.OnSurface, true, dw-110)
			IconButton(p, tr(i18n.KeyUiBackupPanel4d0b4688), dw-68, 20, 44, 44, "close", false, true, dismissTodo)
			labels := [4]string{tr(i18n.KeyUiPagesTodos1f3eef01), tr(i18n.KeyUiOverviewEditor1e846a2f), tr(i18n.KeyUiPagesTodos5dc136a5), tr(i18n.KeyUiPagesTodosE0361480)}
			values := [4]*string{&todoDialogDraft.title, &todoDialogDraft.date,
				&todoDialogDraft.clock, &todoDialogDraft.content}
			maxs := [4]int{120, 10, 5, 2048}
			var titleInput *ui.TextInputElement
			for i := 0; i < 4; i++ {
				fy := 88 + float32(i)*84
				field := ui.Box().Style(style.Position(style.Absolute), style.Left(28), style.Top(fy), style.Width(dw-56), style.Height(68), style.Radius(12), style.Background(Col(s.High)))
				valPtr := values[i]
				valSig := ui.NewSignal(*valPtr)
				ui.Effect(func() { *valPtr = valSig.Get() })
				ti := ui.TextInputBase(valSig).MaxLength(maxs[i])
				input := ti.Style(style.Position(style.Absolute), style.Left(42), style.Top(fy+26), style.Width(dw-56-28), style.Height(36), style.Font(UIFont), style.FontSize(14), style.TextColor(Col(s.OnSurface)))

				if i == 0 {
					titleInput = ti
				}
				surfaceStyle(&field, p, s.Container, FieldRadius)
				// draw::outline(rect, 12, primary, 2) for the active field, built on
				// every frame (transparent while unfocused) so that the panel keeps
				// the same children: a box inserted on focus shifted the identity of
				// the 保存/取消 buttons and swallowed the press that hit them
				// (kit.go FieldOutline).
				FieldOutline(28, fy, dw-56, 68, 12, input.Focused(), s.Primary)
				Label(labels[i], 42, fy+8, 12, s.OnSurfaceVariant, true, dw-88)
			}
			// Enter in the title offers the same save action as the button.
			titleInput.OnSubmit(func() {
				a.sendTodoSave()
			})
			Chip(p, tr(i18n.KeyUiPagesTodos724c873c), 28, 432, 128, 40, tr(i18n.KeyUiPagesTodos724c873c), todoDialogDraft.daily, func() {
				todoDialogDraft.daily = !todoDialogDraft.daily
			})
			if todoDialogDraft.err != "" {
				Label(todoDialogDraft.err, 28, dh-104, 12, s.Error, true, dw-56)
			}
			Button(p, tr(i18n.KeyUiPagesTodos2be00ec7), dw-248, dh-70, 96, 44, tr(i18n.KeyUiBackupPanel4d0b4688), "", true, true, dismissTodo)
			Button(p, tr(i18n.KeyUiPagesTodos631b9d0d), dw-140, dh-70, 112, 44, tr(i18n.KeyUiCalendarSyncFadf24db), "", false, true, func() {
				a.sendTodoSave()
			})
		})
	})
	a.todoDialog = open
}

// sendTodoSave sends todoSave with the DialogKind::Todo payload of model.rs and
// mirrors apply_native_reply: success closes, failure shows the message.
func (a *App) sendTodoSave() {
	color := "#F3D79B"
	if todoDialogDraft.id != "" {
		for _, t := range a.todoItems() {
			if t.ID == todoDialogDraft.id {
				color = t.Color
			}
		}
	}
	payload := map[string]any{
		"id":      todoDialogDraft.id,
		"title":   todoDialogDraft.title,
		"date":    todoDialogDraft.date,
		"time":    todoDialogDraft.clock,
		"content": todoDialogDraft.content,
		"daily":   todoDialogDraft.daily,
		"color":   color,
	}
	a.startAsync(func() {
		reply, err := island.Request("todoSave", payload)
		a.applyAsync(func() {
			switch {
			case err != nil:
				todoDialogDraft.err = err.Error()
			default:
				if ok, _ := reply["success"].(bool); ok || reply["success"] == nil {
					a.todoDialog = false // success: the dialog closes
				} else if msg, _ := reply["message"].(string); msg != "" {
					todoDialogDraft.err = msg
				} else {
					todoDialogDraft.err = tr(i18n.KeyUiPagesDialogs09e424b5)
				}
			}
			a.Refresh()
		})
	})
}
