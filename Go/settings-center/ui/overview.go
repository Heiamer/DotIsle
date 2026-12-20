package ui

import (
	"path/filepath"
	"strings"
	"time"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo/ui"
)

type overviewState struct {
	config                                                     prefs.Overview
	loaded, edit, manage                                       bool
	widgetsDisabled                                            bool
	catalogScroll                                              ui.ScrollState
	catalogHeight                                              float32
	catalogMode                                                string
	informationScroll                                          ui.ScrollState
	pressed, dragging, target                                  string
	pressedAt                                                  time.Time
	startX, startY, pointerX, pointerY                         float32
	resizing                                                   string
	resizeStartX, resizeStartY, resizeInitialW, resizeInitialH float32
	resizeW, resizeH, resizeCanvas, resizeOrigin               float32
}

type overviewRect struct {
	key        string
	x, y, w, h float32
}

func (a *App) loadOverview() {
	disabled := !a.extensionEnabled(PageWidgets)
	if a.overview.loaded && a.overview.widgetsDisabled == disabled {
		return
	}
	a.overview.loaded = true
	a.overview.widgetsDisabled = disabled
	p, err := prefs.LoadOverview(filepath.Join(a.Data, "center-overview.json"))
	if disabled {
		p.Cards = overviewBuiltins(p.Cards)
		p.ScrollPages = overviewBuiltins(p.ScrollPages)
		if len(p.ScrollPages) == 0 {
			p.ScrollPages = []string{"music"}
		}
		p.Information = nil
		for key := range p.Sizes {
			if overviewWidgetKey(key) {
				delete(p.Sizes, key)
			}
		}
	}
	a.overview.config = p
	if err != nil {
		a.reportMappedError("布局", "概览配置读取", err)
	}
}
func (a *App) saveOverview() {
	if !a.extensionEnabled(PageWidgets) {
		return
	}
	if err := prefs.SaveOverview(filepath.Join(a.Data, "center-overview.json"), a.overview.config); err != nil {
		a.reportMappedError("布局", "概览配置保存", err)
	}
}

func overviewWidgetKey(key string) bool {
	switch key {
	case "widgets", "information", "wireless", "agenda", "cpu", "memory", "week":
		return true
	}
	return strings.HasPrefix(key, "widget:") || strings.HasPrefix(key, "plugin:")
}

func overviewBuiltins(keys []string) []string {
	var visible []string
	for _, key := range keys {
		if !overviewWidgetKey(key) {
			visible = append(visible, key)
		}
	}
	return visible
}
func overviewName(key string) string {
	if strings.HasPrefix(key, "plugin:") {
		return "插件 · " + strings.TrimPrefix(key, "plugin:")
	}
	if key == "widget:system" {
		return "电脑状态"
	}
	if key == "information" {
		return "信息组件"
	}
	names := map[string]string{"music": "音乐", "clock": "时钟与日历", "todos": "待办事项", "focus": "专注计时", "quick": "快捷设置", "aiQuota": "AI 额度", "stats": "使用概况", "notifications": "通知记录", "widgets": "桌面组件", "wireless": "无线设备电量", "agenda": "接下来", "cpu": "处理器", "memory": "内存", "week": "本周进度"}
	if name := names[key]; name != "" {
		return name
	}
	kind := strings.TrimPrefix(key, "widget:")
	for _, item := range widgetKindLabels {
		if item.kind == kind {
			return item.label
		}
	}
	return key
}
func overviewLayout(keys []string, x, y, w float32) []overviewRect {
	columns := overviewColumns(w)
	unit := (w - float32(columns-1)*16) / float32(columns)
	col := 0
	rowY := y
	out := []overviewRect{}
	for _, key := range keys {
		span := 4
		if key == "music" || key == "widget:calendar" {
			span = 3
		}
		if key == "clock" || key == "stats" || key == "notifications" || key == "widgets" || key == "widget:system" || key == "widget:screenTime" {
			span = 6
		}
		if columns == 8 {
			span = 4
		}
		if col+span > columns {
			col = 0
			rowY += overviewCardHeight + 16
		}
		out = append(out, overviewRect{key, x + float32(col)*(unit+16), rowY, float32(span)*unit + float32(span-1)*16, overviewCardHeight})
		col += span
	}
	return out
}

func overviewColumns(w float32) int {
	if w < 840 {
		return 8
	}
	return 12
}
func (a *App) moveOverview(from, to string) {
	cards := a.overview.config.Cards
	fi, ti := -1, -1
	for i, key := range cards {
		if key == from {
			fi = i
		}
		if key == to {
			ti = i
		}
	}
	if fi < 0 || ti < 0 || fi == ti {
		return
	}
	card := cards[fi]
	cards = append(cards[:fi], cards[fi+1:]...)
	cards = append(cards, "")
	copy(cards[ti+1:], cards[ti:])
	cards[ti] = card
	a.overview.config.Cards = cards
	a.saveOverview()
}
func (a *App) overviewClock(c *ui.Context, r overviewRect) {
	s := &a.Palette.Scheme
	a.cardHeader(c, r, "时钟与日历")
	now := time.Now()
	c.After(time.Second)
	Label(c, "24 小时", r.x+r.w-76, r.y+20, 10, s.OnSurfaceVariant, false, 56)
	Label(c, now.Format("15:04"), r.x+20, r.y+51, 50, s.OnSurface, true, r.w-40)
	weekday := []string{"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"}[now.Weekday()]
	Label(c, now.Format("2006年1月2日")+" · "+weekday, r.x+22, r.y+116, 12, s.OnSurfaceVariant, false, r.w-44)
	start := now.AddDate(0, 0, -(int(now.Weekday())+6)%7)
	cell := (r.w - 32) / 7
	for i, name := range []string{"一", "二", "三", "四", "五", "六", "日"} {
		date := start.AddDate(0, 0, i)
		xx := r.x + 16 + float32(i)*cell
		fg := s.OnSurface
		if date.Day() == now.Day() {
			ui.Box(c).Absolute().Left(xx + 3).Top(r.y + r.h - 81).Width(cell - 6).Height(60).Radius(14).Background(Col(mix(s.Container, s.Primary, .1))).IgnoreInput(true)
			fg = s.Primary
		}
		CenteredText(c, name, xx, r.y+r.h-74, cell, 18, 10, s.OnSurfaceVariant, false)
		CenteredText(c, itoa(date.Day()), xx, r.y+r.h-50, cell, 24, 15, fg, true)
	}
}

func (a *App) overviewExtra(c *ui.Context, r overviewRect) {
	if r.key == "notifications" && r.w >= 620 && len(a.historyEvents()) == 0 {
		a.overviewEmpty(c, r, true)
		return
	}
	if r.key == "notifications" && expandedOverview(r) {
		a.expandedNotifications(c, r)
		return
	}
	p, s := &a.Palette, &a.Palette.Scheme
	x, y, w := r.x, r.y, r.w
	a.cardHeader(c, r, overviewName(r.key))
	switch r.key {
	case "stats":
		labels := []string{"待办事项", "进行中计时", "桌面组件", "通知记录"}
		history, _ := a.State["notificationHistory"].([]any)
		values := []int{a.pendingTodos(), a.runningTimers(), a.widgetCount(), len(history)}
		if !a.extensionEnabled(PageWidgets) {
			labels, values = append(labels[:2], labels[3:]...), append(values[:2], values[3:]...)
		}
		tileW := (w - 52) / 2
		for i, label := range labels {
			xx, yy := x+20+float32(i%2)*(tileW+12), y+54+float32(i/2)*82
			Label(c, itoa(values[i]), xx, yy+4, 32, s.OnSurface, true, tileW-12)
			Label(c, label, xx+2, yy+48, 11, s.OnSurfaceVariant, false, tileW-12)
		}
	case "notifications":
		events := a.historyEvents()
		cardBadge(c, p, itoa(len(events))+" 条", x+w-80, y+14, 60, false)
		if len(events) == 0 {
			Icon(c, "volume_up", x+20, y+64, 30, s.OnSurfaceVariant)
			Label(c, "暂时没有通知", x+66, y+65, 16, s.OnSurface, true, w-86)
			Label(c, "新收到的通知与到期提醒会显示在这里", x+20, y+115, 12, s.OnSurfaceVariant, false, w-40)
		}
		for i, event := range events {
			if i == 2 {
				break
			}
			top := y + 54 + float32(i)*63
			textX := x + 20
			if event.Kind == "notice" {
				a.notificationRowIcon(c, event, textX, top+9, 24, s.OnSurfaceVariant)
				textX += 34
			}
			Label(c, event.Title, textX, top, 14, s.OnSurface, true, x+w-textX-84)
			Label(c, event.Clock, x+w-70, top+2, 10, s.OnSurfaceVariant, false, 50)
			Label(c, event.AppName+"  "+event.Body, textX, top+28, 11, s.OnSurfaceVariant, false, x+w-textX-20)
			if i == 0 {
				ui.Box(c).Absolute().Left(x + 20).Top(top + 53).Width(w - 40).Height(1).Background(Col(s.OutlineVariant)).IgnoreInput(true)
			}
		}
		widgetTextAction(c, p, "概览全部通知", "查看全部通知", x+20, y+r.h-44, w-40, func() { a.navigate(PageNotifications) })
	case "widgets":
		cardBadge(c, p, itoa(a.widgetCount())+" / 16", x+w-80, y+14, 60, false)
		Label(c, "添加常用组件到桌面", x+20, y+55, 12, s.OnSurfaceVariant, false, w-40)
		tw := (w - 56) / 3
		for i, item := range []struct{ kind, title, icon string }{{"clock", "时钟", "timer"}, {"music", "音乐", "music_note"}, {"todos", "待办", "checklist"}} {
			xx := x + 20 + float32(i)*(tw+8)
			tile := ui.ButtonBase(c).Key("quick-widget-" + item.kind).Absolute().Left(xx).Top(y + 84).Width(tw).Height(82).Radius(14).Background(Col(s.High)).Label("添加" + item.title + "桌面组件").Cursor(ui.CursorPointer)
			enabled := a.Connected && a.widgetCount() < 16
			tile.Disabled(!enabled)
			hoverLayer(&tile, Col(s.High), s.OnSurface, enabled)
			if enabled && tile.Clicked() {
				a.command("widgetAdd", map[string]any{"kind": item.kind, "size": "medium", "style": "original"})
			}
			tile.Children(func() {
				Icon(c, item.icon, (tw-24)/2, 13, 24, s.OnSurfaceVariant)
				CenteredText(c, item.title, 4, 47, tw-8, 22, 12, s.OnSurface, true)
			})
		}
		Button(c, p, "概览管理桌面组件", x+20, y+r.h-46, w-40, 32, "管理组件", "arrow_forward", true, true, func() { a.navigate(PageWidgets) })
	default:
		a.overviewWidget(c, r)
	}
}

func overviewWide(key string) bool {
	switch key {
	case "music", "clock", "stats", "notifications", "widgets", "information":
		return true
	}
	return false
}
