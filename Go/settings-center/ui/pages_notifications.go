// The notification center page, ported 1:1 from notification_center.rs render()
// (Original theme). Filter state mirrors model.notice_filter (u8, UI-local).
package ui

import (
	"fmt"
	"time"

	"dotisle/settings/themes"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// noticeFilter mirrors Model::notice_filter: 0 全部, 1 应用通知, 2 待办, 3 计时, 4 设备.
// UI-local until it can move into App centrally.
var noticeFilter uint8
var noticeClearArmAt time.Time

// goHistoryEvent mirrors lyric-native history::Event (camelCase wire format).
type goHistoryEvent struct {
	ID       string `json:"id"`
	Kind     string `json:"kind"`
	AppID    string `json:"appId"`
	SourceID string `json:"sourceId"`
	AppName  string `json:"appName"`
	Title    string `json:"title"`
	Body     string `json:"body"`
	Date     string `json:"date"`
	Clock    string `json:"clock"`
	TodoID   string `json:"todoId"`
}

func (a *App) historyEvents() []goHistoryEvent {
	if a.State == nil {
		return nil
	}
	raw, ok := a.State["notificationHistory"].([]any)
	if !ok {
		return nil
	}
	events := make([]goHistoryEvent, 0, len(raw))
	for _, v := range raw {
		value, ok := v.(map[string]any)
		if !ok {
			continue
		}
		events = append(events, goHistoryEvent{
			ID:       stateString(value, "", "id"),
			Kind:     stateString(value, "", "kind"),
			AppID:    stateString(value, "", "appId"),
			SourceID: notificationSourceID(value),
			AppName:  stateString(value, "", "appName"),
			Title:    stateString(value, "", "title"),
			Body:     stateString(value, "", "body"),
			Date:     stateString(value, "", "date"),
			Clock:    stateString(value, "", "clock"),
			TodoID:   stateString(value, "", "todoId"),
		})
	}
	return events
}

func notificationSourceID(event map[string]any) string {
	if source, present := event["sourceId"].(string); present {
		return source
	}
	return stateString(event, "", "appId")
}

// historyOpenPayload builds the structured v1 IPC object expected by C++
// Model::dispatch("historyOpen") instead of sending a bare string ID.
func historyOpenPayload(id, sourceID string) map[string]any {
	payload := map[string]any{}
	if id != "" {
		payload["id"] = id
	}
	if sourceID != "" {
		payload["sourceId"] = sourceID
	}
	return payload
}

// notificationsPaused reads setting("PauseNotifications").
func (a *App) notificationsPaused() bool {
	if b, ok := a.pref("PauseNotifications").(bool); ok {
		return b
	}
	return false
}

// openWindowsNotificationSettings 触发核心已有的 ms-settings:notifications 安全跳转。
func (a *App) openWindowsNotificationSettings() {
	a.command("inboxAction", map[string]any{"action": "openSettings"})
	a.pushToast("已打开 Windows 系统通知设置")
}

// notificationsPage60 holds the received records and the inbox side by side as tabs.
func (a *App) notificationsPage60(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	inbox := a.inboxSnapshotMap()
	const tabH float32 = 38
	left := x
	for i, text := range []string{"通知记录", fmt.Sprintf("收件箱 %d", mapIntField(inbox, "unreadCount"))} {
		tabW := textWidth60(text, 13) + 28
		tabItem60(&t, fmt.Sprintf("notif-tab-%d", i), []string{"通知记录", "通知收件箱"}[i], text, left, y, tabW, tabH, a.notifTab60 == i, func() {
			a.notifTab60 = i
			ensureScroll(&a.Scroll[PageNotifications]).ScrollTo(0, 0)
			a.requestRebuild()
		})
		left += tabW + 4
	}
	rule60(&t, x, y+tabH-1, w)
	canAct := a.Connected || a.onCommand != nil
	if a.notifTab60 == 1 {
		on := a.leafBool("NotificationInboxEnabled", true)
		rightLabel60(boolText(on, "收件箱同步中", "收件箱已停用"), x+w-154, y+10, 104, 12, boolColor(on, t.green, t.muted), false)
		toggle60(&t, x+w-36, y+5, on, func() {
			a.pushNative("NotificationInboxEnabled", !on)
		}).Disabled(!canAct).Label("启用通知收件箱")
	}
	y += tabH + themes.SpaceLG60
	if a.notifTab60 == 1 {
		return a.shelfInboxTab60(&t, x, y, w, canAct, inbox, shelfListItems60(inbox))
	}
	return a.notificationHistory60(&t, x, y, w)
}

// notificationsPage mirrors notification_center.rs render().
func (a *App) notificationsPage(x, y, w float32) float32 {
	p := &a.Palette
	s := &p.Scheme
	paused := a.notificationsPaused()
	events := a.historyEvents()
	errorText, _ := a.State["historyError"].(string)

	// Local geometry pass (Rust mutates y through the same steps).
	ly := float32(0)
	banner := false
	if access := stateString(a.State, "", "notificationState", "access"); access != "granted" && access != "allowed" {
		banner = true
	}
	kind := [5]string{"", "notice", "todo", "timer", "device"}[min8(noticeFilter, 4)]
	count := 0
	for _, e := range events {
		if kind == "" || e.Kind == kind {
			count++
		}
	}
	bottom := float32(56 + 28 + 56)
	if banner {
		bottom += 90
	}
	if count > 0 {
		bottom += float32(count) * 120
	} else {
		bottom += 232
	}
	if errorText != "" {
		bottom += 44
	}

	page := ui.Box().Style(style.Margin(y, 0, 0, x), style.Width(w), style.Height(bottom))
	page.Children(func() {
		// pause(): 暂停/恢复通知 → update PauseNotifications (Action::NativeEdit).
		pauseLabel := "暂停通知"
		pauseIcon := "pause"
		if paused {
			pauseLabel = "恢复通知"
			pauseIcon = "play_arrow"
		}
		Button(p, pauseLabel, 0, 0, 116, 34, pauseLabel, pauseIcon, true, true, func() {
			a.pushNative("PauseNotifications", !paused)
		})
		// Action::SettingsTab(242): the 通知与提醒 group in settings_hub.
		Button(p, "通知设置", 126, 0, 116, 34, "通知设置", "settings", true, true, func() {
			a.openSettings(242)
		})
		if a.hubModuleEnabled("shelf") {
			Button(p, "通知收件箱", 252, 0, 116, 34, "通知收件箱", "widgets", true, true, func() {
				a.shelfTab60 = 2
				a.navigate(PageShelf60)
			})
		}
		confirmClear := time.Since(noticeClearArmAt) < 4*time.Second
		clearLabel := "清理记录"
		if confirmClear {
			clearLabel = "确认清理？"
		}
		Button(p, "清理记录", w-116, 0, 116, 34, clearLabel, "delete", !confirmClear, len(events) > 0, func() {
			if time.Since(noticeClearArmAt) < 4*time.Second {
				noticeClearArmAt = time.Time{}
				a.command("historyClear", nil)
			} else {
				noticeClearArmAt = time.Now()
				a.pushToast("再次点击“确认清理？”以清空全部通知记录")
			}
		})
		filters := []string{"全部", "应用通知", "待办", "计时", "设备"}
		pick := func(index int) {
			noticeFilter = uint8(index)
			a.requestRebuild()
		}
		Label("管理通知暂停、全类型历史与 IM 聚合规则；按未读或验证码集中回看请前往「通知收件箱」。", 2, 42, 12, s.OnSurfaceVariant, false, w-4)
		Segmented(p, 0, 72, w, filters, int(noticeFilter), pick)
		ly = 128
		if banner {
			detail := stateString(a.State, "连接后显示 Windows 通知访问状态", "notificationState", "message")
			Panel(p, 0, ly, w, 72, s.High)
			Label(detail, 22, ly+23, 13, s.OnSurfaceVariant, false, max(float32(120), w-232))
			Button(p, "前往系统通知设置", w-196, ly+18, 176, 36, "前往系统通知设置", "settings", true, a.Connected || a.onCommand != nil, func() {
				a.openWindowsNotificationSettings()
			})
			ly += 90
		}
		shown := 0
		// TODO(mygo 1.0): this loop runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		for _, e := range events {
			if kind != "" && e.Kind != kind {
				continue
			}
			// Retain only visible rows, with identities independent of the viewport.
			if y+ly+104 >= a.scrollY() && y+ly <= a.scrollY()+float32(clipH) {
				ui.Box().Key("history-"+e.ID).Style(style.Position(style.Absolute), style.Left(0), style.Top(ly), style.Width(w), style.Height(104)).Children(func() {
					a.historyRow(p, e, 0, 0, w)
				})
			}
			ly += 120
			shown++
		}
		if shown == 0 {
			t := theme60(p)
			EmptyState60(&t, "bell", "暂时没有这类通知", "新收到的通知会自动出现在这里。", 0, ly, w, 212, "", nil)
			ly += 232
		}
		if errorText != "" {
			Label(errorText, 4, ly, 13, s.Error, false, w-8)
		}
	})
	return y + bottom
}

// historyRow is notification_center.rs row() with panel=true.
func (a *App) historyRow(p *Palette, e goHistoryEvent, x, y, w float32) {
	s := &p.Scheme
	Panel(p, x, y, w, 104, s.Container)
	title := e.Title
	if title == "" {
		title = "通知"
	}
	textX, textW := x+24, w-204
	if e.Kind == "notice" {
		a.notificationRowIcon(e, x+24, y+33, 32, s.OnSurfaceVariant)
		textX, textW = textX+46, textW-46
	}
	Label(title, textX, y+9, 16, s.OnSurface, true, textW)
	Label(e.Body, textX, y+38, 12, s.OnSurfaceVariant, false, textW)
	app := e.AppName
	if app == "" {
		app = "点屿"
		if e.Kind == "notice" {
			app = "未知来源"
		}
	}
	Label(app+" · "+e.Date+" "+e.Clock, textX, y+65, 11, s.OnSurfaceVariant, false, textW)
	if e.Kind == "notice" {
		Button(p, "打开来源", x+w-156, y+25, 132, 40, "打开来源", "arrow_forward", true, e.AppID != "", func() {
			a.command("historyOpen", historyOpenPayload(e.ID, e.SourceID))
		})
	} else if e.TodoID != "" {
		Button(p, "查看待办", x+w-156, y+25, 132, 40, "查看待办", "", true, true, func() {
			// Action::EditTodo(Some(id)): the shared Todo dialog, prefilled.
			a.openTodoDialog(e.TodoID)
		})
	}
}

func min8(v, cap uint8) uint8 {
	if v > cap {
		return cap
	}
	return v
}
