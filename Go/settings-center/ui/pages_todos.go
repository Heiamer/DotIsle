// 待办数据解析与新建、编辑弹窗。
package ui

import (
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

// winSize returns the current window size for dialog centering.
func winSize() (float32, float32) {
	c := ui.Current()
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	w, h := _sz.Width, _sz.Height
	return w, h
}

// todoDialogView 渲染现代 6.0 待办新建/编辑弹窗（双列日期时间 + 清晰重复开关 + 统一底栏）。
func (a *App) todoDialogView(w, h float32) {
	if !a.todoDialog {
		todoDialogDraft.initialized = false
		return
	}
	if !todoDialogDraft.initialized {
		a.openTodoDialog("") // header 新建待办 opens without prefilling
	}
	p := &a.Palette
	t := theme60(p)
	dw := min(float32(520), max(float32(320), w-32))
	dh := min(float32(468), max(float32(340), h-32))
	open := a.todoDialog
	dismissTodo := func() {
		a.todoDialog = false
		a.requestRebuild()
	}
	dialogBaseCompat(&open, dismissTodo, func(backdrop, panel ui.Element) {
		backdrop.Style(style.Background(AlphaCol(0, 0.40)))
		panel.Style(style.Width(dw)).Style(style.Height(dh))
		modalSurface60(&panel, &t)
		panel.Children(func() {
			title := "记下一件事"
			if todoDialogDraft.id != "" {
				title = "编辑待办"
			}
			iconTile60(&t, "checklist", 22, 16, 34, t.blue)
			heading60(title, 66, 15, 17, t.text, dw-126)
			label60("支持定时提醒与每日重复，到期自动上岛提示", 66, 37, 12, t.secondary, 400, dw-126)
			shellIconButton60(&t, "todo-dialog-close", "取消", "close", dw-50, 16, 32, dismissTodo)
			rule60(&t, 0, 64, dw)

			renderField := func(x, y, fw float32, label string, valPtr *string, maxLen int, isTitle bool) {
				ui.Box().Style(
					style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(fw), style.Height(62),
					style.Radius(10), style.Background(Col(t.inset)), style.BorderWidth(1), hairline60(&t),
				).IgnoreInput(true)
				label60(label, x+12, y+8, 11.5, t.secondary, 500, fw-24).IgnoreInput(true)
				valSig := ui.NewSignal(*valPtr)
				ui.Effect(func() { *valPtr = valSig.Get() })
				ti := ui.TextInputBase(valSig).MaxLength(maxLen)
				input := ti.Style(
					style.Position(style.Absolute), style.Left(x+12), style.Top(y+26), style.Width(fw-24), style.Height(30),
					style.Font(UIFont), style.FontSize(14), style.TextColor(Col(t.text)),
					style.Background(style.Transparent), style.BorderWidth(0),
				).Label(label)
				FieldOutline(x, y, fw, 62, 10, input.Focused(), t.blue)
				if isTitle {
					ti.OnSubmit(func() { a.sendTodoSave() })
				}
			}

			inner := dw - 48
			renderField(24, 80, inner, "要记住的事", &todoDialogDraft.title, 120, true)
			half := (inner - 12) / 2
			renderField(24, 154, half, "日期 · YYYY-MM-DD", &todoDialogDraft.date, 10, false)
			renderField(24+half+12, 154, half, "时间 · HH:MM", &todoDialogDraft.clock, 5, false)
			renderField(24, 228, inner, "备注", &todoDialogDraft.content, 2048, false)

			// 每天重复开关行
			ui.Box().Style(
				style.Position(style.Absolute), style.Left(24), style.Top(304), style.Width(inner), style.Height(52),
				style.Radius(10), style.Background(Col(t.inset)),
			).IgnoreInput(true)
			label60("每天重复", 38, 313, 13.5, t.text, 500, inner-90)
			label60("开启后每天在设定时间自动提醒", 38, 332, 11.5, t.secondary, 400, inner-90)
			toggle60(&t, dw-24-50, 318, todoDialogDraft.daily, func() {
				todoDialogDraft.daily = !todoDialogDraft.daily
			}).Label("每天重复")

			if todoDialogDraft.err != "" {
				label60(todoDialogDraft.err, 24, dh-84, 12, t.red, 500, inner)
			}
			rule60(&t, 0, dh-60, dw)
			Button60(&t, "取消待办", dw-222, dh-46, 86, 34, "取消", "", ButtonKindSecondary, true, dismissTodo).Label("取消待办")
			Button60(&t, "保存待办", dw-126, dh-46, 102, 34, "保存", "", ButtonKindPrimary, true, func() {
				a.sendTodoSave()
			}).Label("保存待办")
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
					todoDialogDraft.err = "操作失败"
				}
			}
			a.Refresh()
		})
	})
}
