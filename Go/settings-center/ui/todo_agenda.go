package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"strconv"
	"strings"
)

func todoAccent(t goTodo, index int) uint32 {
	if color, err := strconv.ParseUint(strings.TrimPrefix(t.Color, "#"), 16, 24); err == nil && len(strings.TrimPrefix(t.Color, "#")) == 6 {
		return uint32(color)
	}
	return []uint32{0x57BFFF, 0x9A8BEB, 0xFF9EAD, 0xEAB36A}[index%4]
}
func todoTimeLabel(t goTodo, today string) string {
	date := t.Date
	if date == today {
		date = tr(i18n.KeyCommonDayToday)
	}
	if t.Daily {
		date = tr(i18n.KeyUiFocusTodos605e4715ff)
	}
	return strings.TrimSpace(date + "  " + t.Time)
}

// The reference's agenda row: a quiet rounded surface, colored hairline, title
// and time. The trailing circle retains completion without an invented Join action.
func (a *App) todoAgendaRow(t goTodo, index int, x, y, w, h float32, featured, full bool) {
	p, s := &a.Palette, &a.Palette.Scheme
	today, _ := a.todoNow()
	done := todoDone(t, today)
	rowBg := AlphaCol(0x111827, 0.03)
	if p.Dark {
		rowBg = AlphaCol(0xFFFFFF, 0.055)
	}
	if featured && !done {
		if p.Dark {
			rowBg = AlphaCol(0xFFFFFF, 0.075)
		} else {
			rowBg = AlphaCol(0xFFFFFF, 0.92)
		}
	}
	if p.HighContrast {
		bg := mix(s.Container, s.OnSurface, .035)
		if featured && !done {
			bg = s.Container
		}
		rowBg = Col(bg)
	}
	if full {
		appleWidgetSurface(p, overviewRect{"", x, y, w, h})
	}
	row := ui.Box().Key("agenda-"+t.ID).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(20))
	if !full {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		row.Style(style.Background(rowBg))
		if featured && !done && !p.HighContrast {
			if p.Dark {
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				row.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, .09)))
			} else {
				// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				row.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0x111827, .06))).Style(style.Shadow(style.BoxShadow{X: 0, Y: 2, Blur: 6, Spread: -1, Color: AlphaCol(0x111827, .04)}))
			}
		} else if !p.HighContrast && p.Dark {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			row.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(0xFFFFFF, .05)))
		}
	}
	row.Children(func() {
		accent := todoAccent(t, index)
		if done {
			accent = s.Outline
		}
		// TODO(mygo 1.0): .Background(Col(accent)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(12), style.Top((h-22)/2), style.Width(4), style.Height(22), style.Radius(2), style.Background(Col(accent))).IgnoreInput(true)
		trailing := float32(42)
		if full {
			trailing = 98
		}
		edit := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(26), style.Top(0), style.Width(w-26-trailing), style.Height(h), style.Cursor(style.CursorPointer)).Label("edit-todo-" + t.ID)
		edit.OnClick(func() {
			a.openTodoDialog(t.ID)
		})
		edit.Children(func() {
			fg := s.OnSurface
			if done {
				fg = s.OnSurfaceVariant
			}
			if h >= 64 {
				overviewText(t.Title, 6, (h-52)/2, w-58-trailing, overviewType{16, 24, 500}, fg, 1)
				overviewText(todoTimeLabel(t, today), 6, (h-52)/2+32, w-58-trailing, overviewCaption, s.OnSurfaceVariant, 1)
			} else {
				Label(t.Title, 6, (h-46)/2, 14, fg, !done, w-58-trailing)
				Label(todoTimeLabel(t, today), 6, (h-46)/2+25, 11, s.OnSurfaceVariant, false, w-58-trailing)
			}
		})
		label := tr(i18n.KeyUiTodoAgendaA7a3ffb2) + t.ID
		if done {
			label = tr(i18n.KeyUiTodoAgendaE2638975) + t.ID
		}
		check := ui.ButtonBase().Style(style.Position(style.Absolute), style.Left(w-trailing), style.Top((h-36)/2), style.Width(36), style.Height(36), style.Radius(18), style.Cursor(style.CursorPointer)).Label(label)
		check.OnClick(func() {
			a.command("todoComplete", map[string]any{"id": t.ID, "completed": !done})
		})
		check.Children(func() {
			// TODO(mygo 1.0): .Border(AlphaCol(s.OnSurface, .24)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			mark := ui.Box().Style(style.Position(style.Absolute), style.Left(8), style.Top(8), style.Width(20), style.Height(20), style.Radius(10), style.BorderWidth(1.3), style.BorderColor(AlphaCol(s.OnSurface, .24)))
			if done {
				doneBg, doneFg := uint32(0x16181D), uint32(0xFFFFFF)
				if p.Dark {
					doneBg, doneFg = 0xF3F4F6, 0x111316
				}
				if p.HighContrast {
					doneBg, doneFg = s.Primary, s.OnPrimary
				}
				// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
				// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
				mark.Style(style.Background(Col(doneBg))).Style(style.BorderWidth(0), style.BorderColor(style.Transparent))
				Icon("check", 11, 11, 14, doneFg)
			}
		})
		if full {
			IconButton(p, tr(i18n.KeyUiTodoAgenda4e37a81d)+t.ID, w-50, (h-36)/2, 36, 36, "delete", false, true, func() { a.command("todoDelete", map[string]any{"id": t.ID}) })
		}
	})
}

func (a *App) todoAgendaEmpty(r overviewRect) {
	p, s := &a.Palette, &a.Palette.Scheme
	badgeBg := AlphaCol(s.Primary, 0.10)
	badgeRim := AlphaCol(s.Primary, 0.22)
	if p.Dark {
		badgeBg = AlphaCol(s.Primary, 0.16)
		badgeRim = AlphaCol(s.Primary, 0.30)
	}
	// TODO(mygo 1.0): .Left(r.x + 20) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Top(r.y + 56) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Background(badgeBg) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Border(badgeRim) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.BorderWidth(func() … {…}), s.BorderColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(r.x+20), style.Top(r.y+56), style.Width(46), style.Height(46), style.Radius(14), style.Background(badgeBg), style.BorderWidth(1), style.BorderColor(badgeRim)).IgnoreInput(true)
	Icon("checklist", r.x+32, r.y+68, 22, s.Primary)
	Label("0", r.x+78, r.y+52, 40, s.OnSurface, true, r.w-100)
	Label(tr(i18n.KeyUiTodoAgenda7a2ad265), r.x+78, r.y+98, 11, s.OnSurfaceVariant, false, r.w-100)
	Label(tr(i18n.KeyUiDashboardExpanded54aff328), r.x+22, r.y+126, 16, s.OnSurface, true, r.w-44)
	Label(tr(i18n.KeyUiTodoAgenda86e3fd38), r.x+22, r.y+156, 11.5, s.OnSurfaceVariant, false, r.w-44)
}

func todoSummary(pending, total int) string {
	return fmt.Sprintf(tr(i18n.KeyUiPagesTodosF181f882), pending, total)
}
