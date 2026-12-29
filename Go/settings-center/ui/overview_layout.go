package ui

import (
	"dotisle/settings/i18n"
	mygostyle "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const overviewInset float32 = 24

type overviewType struct {
	size, line float32
	weight     int
}

var (
	overviewTitle   = overviewType{16, 24, 600}
	overviewLead    = overviewType{24, 32, 600}
	overviewBody    = overviewType{16, 24, 400}
	overviewCaption = overviewType{13, 20, 400}
	overviewNumber  = overviewType{60, 72, 500}
)

// Fixed line boxes preserve the same baseline rhythm across all deck pages.
func overviewText(text string, x, y, w float32, style overviewType, color uint32, lines int, align ...mygostyle.Alignment) *ui.Element {
	// TODO(mygo 1.0): .Height(style.line * float32(lines)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	e := ui.Box().Style(mygostyle.Position(mygostyle.Absolute), mygostyle.Left(x), mygostyle.Top(y), mygostyle.Width(w), mygostyle.Height(style.line*float32(lines)))
	e.Children(func() {
		// TODO(mygo 1.0): .FontSize(style.size) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontSize(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .FixedLineHeight(style.line) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FixedLineHeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .FontWeight(style.weight) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.FontWeight(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		t := ui.Text(text).Style(mygostyle.Font(textFamily(text)), mygostyle.FontSize(style.size), mygostyle.FixedLineHeight(style.line), mygostyle.FontWeight(mygostyle.Weight(
			style.weight)), mygostyle.TextColor(Col(color)), mygostyle.FontFeatures("tnum"))
		if len(align) > 0 {
			t.Style(mygostyle.Width(mygostyle.Fill), mygostyle.TextAlign(align[0]))
		}
		if lines == 1 {
			t.Style(mygostyle.SingleLine(true))
		} else {
			t.Style(mygostyle.MaxLines(lines))
		}
	})
	return &e
}

func (a *App) overviewEmpty(r overviewRect, notification bool) {
	s := &a.Palette.Scheme
	title, message, detail := tr(i18n.KeyWidgetTodoTitle), tr(i18n.KeyUiOverviewLayout11ab8ef2), tr(i18n.KeyUiOverviewLayout451224a5)
	if notification {
		title, message, detail = tr(i18n.KeyUiDashboardExpanded95ee10e5), tr(i18n.KeyUiOverviewLayoutCf4b2045), tr(i18n.KeyUiOverviewLayoutF861df10)
	}
	a.cardHeader(r, title)
	y := r.y + 64 + (r.h-88-132)/2
	overviewText(message, r.x+24, y, r.w-48, overviewType{22, 32, 600}, s.OnSurface, 1, mygostyle.Center)
	overviewText(detail, r.x+24, y+44, r.w-48, overviewCaption, s.OnSurfaceVariant, 1, mygostyle.Center)
	if notification {
		widgetTextAction(&a.Palette, tr(i18n.KeyUiDashboardExpanded65c3e022), tr(i18n.KeyUiOverviewLayoutF52b4038), r.x+(r.w-100)/2, y+88, 100, func() { a.navigate(PageNotifications) })
	} else {
		Button(&a.Palette, tr(i18n.KeyUiDashboardExpandedA84ce5c6), r.x+(r.w-144)/2, y+88, 144, 40, tr(i18n.KeyWidgetMenuNewTodo), "add", false, true, func() { a.openTodoDialog("") })
	}
}

type overviewGuides struct{ left, top, bottom, visualW, bodyX, bodyW float32 }

// A shared inset, leading visual column and body column replace per-card offsets.
func expandedGuides(r overviewRect) overviewGuides {
	visual := min(float32(224), (r.w-80)*.3)
	left := r.x + overviewInset
	body := left + visual + 32
	return overviewGuides{left, r.y + 64, r.y + r.h - overviewInset, visual, body, r.x + r.w - overviewInset - body}
}

func (a *App) overviewCount(g overviewGuides, count int, unit string) {
	s := &a.Palette.Scheme
	y := (g.top + g.bottom - 104) / 2
	overviewText(itoa(count), g.left, y, g.visualW, overviewNumber, s.OnSurface, 1)
	overviewText(unit, g.left, y+80, g.visualW, overviewBody, s.OnSurfaceVariant, 1)
}
