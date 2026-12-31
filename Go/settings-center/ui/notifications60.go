package ui

import (
	"fmt"
	"slices"
	"time"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// notificationProblem60 is why notifications do not arrive, or empty. The
// database fallback (wpn_db) does receive them, so it is not a problem.
func (a *App) notificationProblem60() string {
	switch stateString(a.State, "", "notificationState", "access") {
	case "denied", "unavailable":
		return stateString(a.State, "点屿没有读取系统通知的权限。", "notificationState", "message")
	}
	return ""
}

func dayTitle60(date, today string) string {
	if date == today {
		return "今天"
	}
	day, err := time.Parse("2006-01-02", date)
	if err != nil {
		return date
	}
	if now, err := time.Parse("2006-01-02", today); err == nil && now.AddDate(0, 0, -1).Equal(day) {
		return "昨天"
	}
	return fmt.Sprintf("%d月%d日", int(day.Month()), day.Day())
}

func (a *App) notificationHistory60(t *tokens60, x, y, w float32) float32 {
	const gap, rowH = themes.CardGap60, float32(62)
	if problem := a.notificationProblem60(); problem != "" {
		y = StatusBanner60(t, themes.ToneWarning, "", "收不到系统通知", problem, x, y, w, "打开系统设置", a.openWindowsNotificationSettings) + gap
	}
	kinds := []string{"", "notice", "todo", "timer", "device"}
	segmented60(t, []string{"全部", "应用通知", "待办", "计时", "设备"}, x, y, min(float32(440), w-130), 34, int(min8(noticeFilter, 4)), func(i int) { noticeFilter = uint8(i) })
	events := a.historyEvents()
	sure := time.Since(noticeClearArmAt) < 4*time.Second
	Button60(t, "清理记录", x+w-112, y+1, 112, 32, boolText(sure, "确认清空", "清空记录"), "delete", boolKind(sure), len(events) > 0, func() {
		if !sure {
			noticeClearArmAt = time.Now()
			return
		}
		noticeClearArmAt = time.Time{}
		a.command("historyClear", nil)
	}).Label("清理记录")
	y += 34 + gap
	if problem := stateString(a.State, "", "historyError"); problem != "" {
		y = StatusBanner60(t, themes.ToneCritical, "", problem, "", x, y, w, "", nil) + gap
	}

	kind := kinds[min8(noticeFilter, 4)]
	events = slices.DeleteFunc(events, func(e goHistoryEvent) bool { return kind != "" && e.Kind != kind })
	if len(events) == 0 {
		EmptyState60(t, "bell", "没有通知记录", "新收到的通知会出现在这里。", x, y, w, 212, "", nil)
		return y + 212
	}
	today, _ := a.todoNow()
	from, to := a.scrollY(), a.scrollY()+float32(clipH)
	for len(events) > 0 {
		date := events[0].Date
		n := slices.IndexFunc(events, func(e goHistoryEvent) bool { return e.Date != date })
		if n < 0 {
			n = len(events)
		}
		y = SectionHeader60(t, dayTitle60(date, today), "", x, y, w)
		card60(t, x, y, w, rowH*float32(n), themes.RadiusCard60)
		for i, event := range events[:n] {
			top := y + float32(i)*rowH
			if top+rowH < from || top > to {
				continue // Long histories only build the rows in sight.
			}
			ui.Box().Key("history-"+event.ID).Style(s.Position(s.Absolute), s.Left(x), s.Top(top), s.Width(w), s.Height(rowH)).Children(func() {
				a.notificationRow60(t, event, w, rowH, i > 0)
			})
		}
		y += rowH*float32(n) + gap
		events = events[n:]
	}
	return y
}

func (a *App) notificationRow60(t *tokens60, e goHistoryEvent, w, h float32, divider bool) {
	const pad = themes.CardPad60
	if divider {
		rule60(t, pad+40, 0, w-2*pad-40)
	}
	if e.Kind == "notice" && a.notificationSourceBitmap(e, 28) != nil {
		a.notificationRowIcon(e, pad, (h-28)/2, 28, t.secondary)
	} else {
		icon := map[string]string{"notice": "bell", "todo": "checklist", "timer": "timer", "device": "bluetooth"}[e.Kind]
		if icon == "" {
			icon = "bell"
		}
		iconTile60(t, icon, pad, (h-28)/2, 28, t.blue)
	}
	app := e.AppName
	if app == "" {
		app = boolText(e.Kind == "notice", "未知来源", "点屿")
	}
	right := w - pad
	action := func(key, text string, run func()) {
		width := buttonW60(text, "")
		right -= width
		Button60(t, key+e.ID, right, (h-30)/2, width, 30, text, "", ButtonKindSecondary, true, run).Label(text + " " + e.Title)
		right -= 12
	}
	if e.Kind == "notice" && e.AppID != "" {
		action("history-open-", "打开", func() { a.command("historyOpen", historyOpenPayload(e.ID, e.SourceID)) })
	} else if e.TodoID != "" {
		action("history-todo-", "查看待办", func() { a.openTodoDialog(e.TodoID) })
	}
	rightLabel60(app+" · "+e.Clock, right-160, (h-18)/2, 160, 12, t.muted, false)
	textW := right - 172 - (pad + 40)
	title, body := e.Title, e.Body
	if title == "" {
		title, body = boolText(body == "", "通知", body), ""
	}
	if body == "" {
		label60(title, pad+40, (h-20)/2, 13.5, t.text, 500, textW).Tooltip(title)
		return
	}
	label60(title, pad+40, 12, 13.5, t.text, 500, textW).Tooltip(title)
	label60(body, pad+40, 34, 12, t.secondary, 400, textW).Tooltip(body)
}
