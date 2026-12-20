// The notification center page, ported 1:1 from notification_center.rs render()
// (Original theme). Filter state mirrors model.notice_filter (u8, UI-local).
package ui

import (
	"time"

	"dotisle/settings/themes"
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
	Unread   bool   `json:"unread"`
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
		unread, _ := value["unread"].(bool)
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
			Unread:   unread,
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

// notificationsPaused reads setting("PauseNotifications").
func (a *App) notificationsPaused() bool {
	if b, ok := a.pref("PauseNotifications").(bool); ok {
		return b
	}
	return false
}

// notificationsPage renders the COUI 17 notification center.
func (a *App) notificationsPage(c *ui.Context, x, y, w float32) float32 {
	p := &a.Palette
	t := theme60(p)
	paused := a.notificationsPaused()
	events := a.historyEvents()
	errorText, _ := a.State["historyError"].(string)

	// Local geometry pass.
	ly := float32(0)
	access := stateString(a.State, "", "notificationState", "access")
	denied := access == "denied"
	banner := access != "granted" && access != "allowed"
	bannerH := float32(72)
	if denied {
		bannerH = 114
	}
	kind := [5]string{"", "notice", "todo", "timer", "device"}[min8(noticeFilter, 4)]
	count := 0
	for _, e := range events {
		if kind == "" || e.Kind == kind {
			count++
		}
	}
	bottom := float32(56 + 56)
	if banner {
		bottom += bannerH + 16
	}
	if count > 0 {
		bottom += float32(count) * 116
	} else {
		bottom += 224
	}
	if errorText != "" {
		bottom += 44
	}

	page := ui.Box(c).Margin(y, 0, 0, x).Width(w).Height(bottom)
	page.Children(func() {
		// pause(): 暂停/恢复通知 → update PauseNotifications (Action::NativeEdit).
		pauseLabel := "暂停通知"
		pauseIcon := "pause"
		pauseVariant := 1
		if paused {
			pauseLabel = "恢复通知"
			pauseIcon = "play_arrow"
			pauseVariant = 0
		}
		Button60(c, &t, "notice-pause", 0, 0, 132, 40, pauseLabel, pauseIcon, pauseVariant, true, func() {
			a.pushNative("PauseNotifications", !paused)
		}).Label(pauseLabel)
		// Action::SettingsTab(242): the 通知与提醒 group in settings_hub.
		Button60(c, &t, "notice-settings", 144, 0, 132, 40, "通知设置", "settings", 1, true, func() {
			a.openSettings(242)
		}).Label("通知设置")
		confirmClear := time.Since(noticeClearArmAt) < 4*time.Second
		clearLabel := "清理记录"
		clearVariant := 1
		if confirmClear {
			clearLabel = "确认清理？"
			clearVariant = 0
		}
		Button60(c, &t, "notice-clear", w-144, 0, 144, 40, clearLabel, "delete", clearVariant, len(events) > 0, func() {
			if time.Since(noticeClearArmAt) < 4*time.Second {
				noticeClearArmAt = time.Time{}
				a.command("historyClear", nil)
			} else {
				noticeClearArmAt = time.Now()
				a.pushToast("再次点击“确认清理？”以清空全部通知记录")
			}
		}).Label("清理记录")
		ly = 56
		segmented60(c, &t, []string{"全部", "应用通知", "待办", "计时", "设备"}, 0, ly, w, 40, int(noticeFilter), func(index int) {
			noticeFilter = uint8(index)
		})
		ly += 56
		if banner {
			detail := stateString(a.State, "连接后显示 Windows 通知访问状态", "notificationState", "message")
			card60(c, &t, 0, ly, w, bannerH, themes.RadiusCard60)
			if denied {
				label60(c, "需要开启 Windows 通知访问权限", 20, ly+14, 15, t.text, 600, w-40)
				label60(c, detail+" · 在系统设置中授权后可点击“重新检查”立即生效。", 20, ly+38, 12, t.secondary, 400, w-40)
				Button60(c, &t, "notice-open-sys", 20, ly+64, 176, 36, "打开系统通知设置", "settings", 0, true, func() {
					if err := a.openExternalTarget("ms-settings:privacy-notifications"); err != nil {
						a.pushToast("无法打开 Windows 通知设置")
					}
				}).Label("打开系统通知设置")
				Button60(c, &t, "notice-recheck", 208, ly+64, 112, 36, "重新检查", "", 1, a.Connected || a.onCommand != nil, func() {
					a.command("notificationRecheck", nil)
					a.pushToast("正在重新检查 Windows 通知权限…")
				}).Label("重新检查通知权限")
			} else {
				label60(c, detail, 20, ly+25, 13, t.secondary, 400, w-40)
			}
			ly += bannerH + 16
		}
		shown := 0
		for _, e := range events {
			if kind != "" && e.Kind != kind {
				continue
			}
			// Retain only visible rows, with identities independent of the viewport.
			if y+ly+104 >= a.scrollY() && y+ly <= a.scrollY()+float32(clipH) {
				ui.Box(c.Key("history-" + e.ID)).Absolute().Left(0).Top(ly).Width(w).Height(104).Children(func() {
					a.historyRow(c, &t, e, 0, 0, w)
				})
			}
			ly += 116
			shown++
		}
		if shown == 0 {
			card60(c, &t, 0, ly, w, 208, themes.RadiusCard60)
			ui.Box(c).Absolute().Left(24).Top(ly + 26).Width(48).Height(48).Radius(24).
				Background(Col(t.inset)).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
				if svg := Symbol("volume_up"); svg != nil {
					ui.Icon(c, svg).FontSize(24).TextColor(Col(t.blue))
				}
			})
			label60(c, "暂时没有这类通知", 24, ly+92, 16, t.text, 600, w-48)
			label60(c, "新收到的通知会自动出现在这里。", 24, ly+122, 13, t.secondary, 400, w-48)
			ly += 224
		}
		if errorText != "" {
			label60(c, errorText, 4, ly, 13, t.red, 400, w-8)
		}
	})
	return y + bottom
}

// historyRow renders a single COUI 17 notification history card.
func (a *App) historyRow(c *ui.Context, t *tokens60, e goHistoryEvent, x, y, w float32) {
	card60(c, t, x, y, w, 104, themes.RadiusCard60)
	title := e.Title
	if title == "" {
		title = "通知"
	}
	textX, textW := x+22, w-196
	if e.Kind == "notice" {
		a.notificationRowIcon(c, e, x+22, y+34, 34, t.secondary)
		textX, textW = textX+46, textW-46
	}
	if e.Unread {
		ui.Box(c).Absolute().Left(x + 9).Top(y + 18).Width(7).Height(7).Radius(3.5).Background(Col(t.blue)).IgnoreInput(true)
	}
	label60(c, title, textX, y+13, 15, t.text, 600, textW)
	label60(c, e.Body, textX, y+41, 12, t.secondary, 400, textW)
	app := e.AppName
	if app == "" {
		app = "点屿"
		if e.Kind == "notice" {
			app = "未知来源"
		}
	}
	label60(c, app+" · "+e.Date+" "+e.Clock, textX, y+68, 11, t.muted, 400, textW)
	if e.Kind == "notice" {
		Button60(c, t, "history-open-"+e.ID, x+w-148, y+33, 128, 38, "打开来源", "arrow_forward", 1, e.AppID != "", func() {
			// Action::NativeCommand("historyOpen", event.id).
			a.command("historyOpen", e.ID)
		}).Label("打开来源")
	} else if e.TodoID != "" {
		Button60(c, t, "history-todo-"+e.ID, x+w-148, y+33, 128, 38, "查看待办", "", 1, true, func() {
			// Action::EditTodo(Some(id)): the shared Todo dialog, prefilled.
			a.openTodoDialog(e.TodoID)
		}).Label("查看待办")
	}
}

func min8(v, cap uint8) uint8 {
	if v > cap {
		return cap
	}
	return v
}
