// 通知中心 6.0 页面与历史事件读取辅助。
package ui

import (
	"fmt"
	"time"

	"dotisle/settings/themes"
)

var noticeFilter uint8
var noticeClearArmAt time.Time

func min8(v, cap uint8) uint8 {
	if v > cap {
		return cap
	}
	return v
}

// goHistoryEvent 对应原生侧通知历史事件结构。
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

// historyOpenPayload 构造原生 historyOpen 结构化 IPC 参数。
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

// notificationsPaused 读取设置 PauseNotifications。
func (a *App) notificationsPaused() bool {
	if b, ok := a.pref("PauseNotifications").(bool); ok {
		return b
	}
	return false
}

// openWindowsNotificationSettings 触发核心安全跳转至 Windows 通知设置。
func (a *App) openWindowsNotificationSettings() {
	a.command("inboxAction", map[string]any{"action": "openSettings"})
	a.pushToast("已打开 Windows 系统通知设置")
}

// notificationsPage60 在统一 6.0 壳层中并列承载「通知记录」与「收件箱」。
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
