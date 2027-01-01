package ui

import (
	"fmt"
	"time"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// todoInput60 is the one-line field that adds a todo on Enter.
func todoInput60(t *tokens60, x, y, w, h float32, label, hint string, draft *string, submit func()) {
	todoInputKeyed60(t, x, y, w, h, "", label, hint, draft, nil, nil, submit)
}

func todoInputKeyed60(t *tokens60, x, y, w, h float32, key, label, hint string, draft *string, sigPtr **ui.Signal[string], focused *bool, submit func()) {
	field := ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(themes.RadiusControl60),
		s.Background(Col(t.surface)), s.BorderWidth(1), hairline60(t))
	if key != "" {
		field.Key(key + "-box")
	}
	field.Children(func() {
		icon60("add", 10, (h-17)/2, 15, t.muted).IgnoreInput(true)
		var text *ui.Signal[string]
		if sigPtr != nil {
			if *sigPtr == nil {
				*sigPtr = ui.NewSignal(*draft)
			} else if (*sigPtr).Peek() != *draft {
				(*sigPtr).Set(*draft)
			}
			text = *sigPtr
		} else {
			text = ui.NewSignal(*draft)
		}
		ui.Effect(func() { *draft = text.Get() })
		input := ui.TextInputBase(text).Placeholder(hint).
			OnTextKey(func(k ui.TextKey) bool {
				if k.Mods != 0 || k.Key != ui.KeyEnter {
					return false
				}
				*draft = k.Text()
				if sigPtr != nil && *sigPtr != nil {
					(*sigPtr).Set(*draft)
				}
				submit()
				return true
			}).
			Style(s.Position(s.Absolute), s.Left(32), s.Top((h-20)/2), s.Width(w-44), s.Height(18), s.FixedLineHeight(18), s.Font(UIFont), s.FontSize(13), s.TextColor(Col(t.text)), s.Background(s.Transparent), s.BorderWidth(0), s.BorderColor(s.Transparent)).
			Label(label)
		if key != "" {
			input.Key(key)
		}
		if focused != nil {
			input.OnFocus(func(isFocused bool) { *focused = isFocused })
		}
	})
}

func (a *App) calendarCard60(t *tokens60, x, y, w, h float32) {
	card60(t, x, y, w, h, 0)
	now := a.now60()
	month := time.Date(now.Year(), now.Month(), 1, 0, 0, 0, 0, now.Location()).AddDate(0, a.calendarMonthOffset60, 0)
	heading60(fmt.Sprintf("%d 年 %d 月", month.Year(), int(month.Month())), x+16, y+13, 14, t.text, 130)
	shift := func(by int) func() {
		return func() {
			a.calendarMonthOffset60 += by
			a.requestRebuild()
		}
	}
	shellIconButton60(t, "ov-month-prev", "上个月", "chevron_left", x+w-72, y+8, 30, shift(-1))
	shellIconButton60(t, "ov-month-next", "下个月", "chevron_right", x+w-40, y+8, 30, shift(1))
	if a.calendarMonthOffset60 != 0 {
		Button60(t, "回到今天", x+w-124, y+8, 48, 30, "今天", "", ButtonKindText, true, func() { a.calendarMonthOffset60 = 0 }).Label("回到今天")
	}

	cellW := (w - 24) / 7
	for i, name := range [...]string{"一", "二", "三", "四", "五", "六", "日"} {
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
