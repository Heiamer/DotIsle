package ui

import (
	"fmt"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const homeRowH60 float32 = 54

// home60Page answers three questions in order: is the island running, what does
// it look like, and where to go next.
func (a *App) home60Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	const pad, gap = float32(20), themes.CardGap60
	x, w = x+pad, w-2*pad
	y += 16

	tone, status := themes.ToneWarning, "等待连接"
	detail := "请启动点屿主程序，连接后即可查看实时预览。"
	if a.Connected {
		tone, status = themes.ToneSuccess, "已连接"
		detail = "打开灵动岛设置，调整位置并查看实时预览。"
	}
	heading60("我的灵动岛", x, y, 20, t.text, 128)
	Badge60(&t, tone, status, x+112, y+3)
	label60(detail, x, y+29, 13, t.secondary, 400, max(120, w-180))
	Button60(&t, "home-open-island", x+w-138, y+8, 138, 34, "打开灵动岛设置", "", ButtonKindPrimary, true, func() {
		a.navigate(PageIsland60)
	})
	y += 62

	if w < 800 {
		y = a.musicStageView60(&t, x, y, w) + gap
		return a.homeAside60(&t, x, y, w, 0) + 16
	}
	const asideW float32 = 296
	mainW := w - asideW - gap
	end := a.musicStageView60(&t, x, y, mainW)
	return max(end, a.homeAside60(&t, x+mainW+gap, y, asideW, end)) + 16
}

// homeAside60 stacks today, shortcuts and the tutorial; the last card stretches
// to bottom so both columns end on one line.
func (a *App) homeAside60(t *tokens60, x, y, w, bottom float32) float32 {
	const gap = themes.CardGap60
	date, _ := a.todoNow()
	todos, done := a.todayTodos60(), 0
	for _, todo := range todos {
		if todoDone(todo, date) {
			done++
		}
	}
	screen, _ := a.State["screenTime"].(map[string]any)
	usage := "暂无数据"
	if ms, ok := stateFloat(screen, "todayMs"); ok && ms > 0 {
		usage = compactDuration60(ms)
	}
	today := []struct {
		icon, label, value string
		color              uint32
		page               int
	}{
		{"list_todo", "待办完成", fmt.Sprintf("%d / %d", done, len(todos)), t.green, PageFocus60},
		{"target", "深度专注", compactDuration60(a.focusToday60()), t.focus, PageFocus60},
		{"activity", "用机时长", usage, t.water, PageOverview60},
	}
	const todayRowH float32 = 42
	h := 46 + float32(len(today))*todayRowH + 8
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "calendar_days", "今天", x, y, w) + 4
	for i, row := range today {
		a.homeRow60(t, "home-today-"+row.label, row.label+" "+row.value, x+4, top+float32(i)*todayRowH, w-8, todayRowH, func() { a.navigate(row.page) }, func(rw float32) {
			icon60(row.icon, 12, 13, 16, row.color)
			label60(row.label, 38, 12, 13, t.secondary, 400, 90)
			rightLabel60(row.value, rw-152, 11, 140, 14, t.text, true)
		})
	}
	y += h + gap

	links := []struct {
		title, detail, icon string
		color               uint32
		page                int
	}{
		{"灵动岛", "位置、外观、交互与预览", "island", t.blue, PageIsland60},
		{"功能中心", "启用需要的功能，进入各自配置", "widgets", t.focus, PageModules60},
		{"功能概览", "查看音乐、专注、待办与系统状态", "overview", t.green, PageOverview60},
		{"通用设置", "主题、启动、隐私与快捷键", "settings", t.orange, PageSettings},
	}
	h = 46 + float32(len(links))*homeRowH60 + 8
	card60(t, x, y, w, h, 0)
	top = cardHead60(t, "sparkles", "常用入口", x, y, w) + 4
	for i, link := range links {
		a.homeRow60(t, "home-link-"+link.title, link.title+"："+link.detail, x+4, top+float32(i)*homeRowH60, w-8, homeRowH60, func() {
			if link.page == PageSettings {
				a.openSettings(TabRoot)
				return
			}
			a.navigate(link.page)
		}, func(rw float32) {
			iconTile60(t, link.icon, 12, 10, 34, link.color)
			label60(link.title, 58, 9, 13.5, t.text, 500, rw-90)
			label60(link.detail, 58, 29, 12, t.muted, 400, rw-90)
			icon60("chevron_right", rw-28, 19, 16, t.muted)
		})
	}
	y += h + gap

	h = max(118, bottom-y)
	card60(t, x, y, w, h, 0)
	mid := y + (h-86)/2
	label60("第一次用？", x+16, mid, 14, t.text, 500, w-32)
	label60("在真实的灵动岛上练一遍点击、滚轮和拖动。", x+16, mid+22, 12, t.secondary, 400, w-32)
	Button60(t, "home-tutorial", x+16, mid+52, w-32, 34, "启动 30 秒实操教程", "play_arrow", ButtonKindSecondary, true, func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	return y + h
}

func (a *App) homeRow60(t *tokens60, key, label string, x, y, w, h float32, onClick func(), content func(w float32)) {
	btn := ui.ButtonBase().Key(key).Label(label).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(themes.RadiusControl60), s.Cursor(s.CursorPointer),
		s.Hover(s.Background(hoverFill60(t))), s.Pressed(s.Background(activeFill60(t)), s.Scale(0.99)),
		poseOnlySnappy)
	if onClick != nil {
		btn.OnClick(func() {
			playTapCue()
			onClick()
		})
	}
	btn.Children(func() {
		ui.Box().Style(s.Position(s.Absolute), s.Left(0), s.Top(0), s.Width(w), s.Height(h)).IgnoreInput(true).Children(func() { content(w) })
	})
}
