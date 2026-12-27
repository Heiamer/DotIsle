package ui

import (
	"fmt"

	"dotisle/settings/themes"

	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// home60Page 100% 全幅双栏深空工作室首页：
// 左区（67%）：顶部状态工具条 + 沉浸式灵动岛实时演示舞台 + 底部 4 列等宽数字精密 KPI 摘要带；
// 右区（33%，1px 竖线分割检查器面板）：常用入口列表 + 实时运行遥测（液态玻璃引擎 / Agent Hook 状态）。
func (a *App) home60Page(x, y, w float32) float32 {
	t := theme60(&a.Palette)
	split := w >= 840
	var leftW, rightX, rightW float32
	if split {
		rightW = min(float32(300), max(float32(272), w*0.26))
		leftW = w - rightW
		rightX = x + leftW
	} else {
		leftW = w
		rightX = x
		rightW = w
	}

	tone, status := themes.ToneWarning, "等待连接"
	detail := "请启动点屿主程序，连接后即可查看实时预览。"
	if a.Connected {
		tone, status = themes.ToneSuccess, "已连接"
		detail = "打开灵动岛设置，调整位置并查看实时预览。"
	}

	// -------- 左区：顶部紧凑标题条 + 全幅舞台 + 4 格精密遥测卡带 --------
	ly := y + 16
	lx := x + 20
	lw := leftW - 40
	heading60("我的灵动岛", lx, ly, 20, t.text, 128)
	Badge60(&t, tone, status, lx+116, ly+3)
	label60(detail, lx, ly+28, 12.5, t.secondary, 400, max(120, lw-156)).Style(s.Overflow(s.Clip))
	Button60(&t, "home-open-island", lx+lw-140, ly+4, 140, 30, "打开灵动岛设置", "settings", ButtonKindPrimary, true, func() {
		a.navigate(PageIsland60)
	})
	ly += 56
	rule60(&t, x, ly, leftW)
	ly += 16

	// 核心沉浸媒体/灵动岛实时舞台
	ly = a.musicStageView60(&t, lx, ly, lw) + 18

	// 底部 4 格精密等宽 KPI 带（1:1 复刻深空仪表板底栏风格）
	rule60(&t, x, ly, leftW)
	ly += 14
	agentCount := 0
	if raw, ok := a.State["aiSessions"].(map[string]any); ok {
		if list, ok := raw["sessions"].([]any); ok {
			agentCount = len(list)
		}
	}
	todoCount := len(a.todayTodos60())
	quotaState, _ := a.quotaState60()
	quotaConnected := len(quotaReadings60(quotaState))

	type kpiItem struct {
		icon, label, val, sub string
		color                 uint32
		onClick               func()
	}
	kpis := []kpiItem{
		{"island", "核心引擎", status, "C++23 · 液态玻璃", boolColor(a.Connected, t.green, t.orange), func() { a.navigate(PageIsland60) }},
		{"bolt", "活跃 Agent", fmt.Sprintf("%d", agentCount), "HTTP Hook 就绪", boolColor(agentCount > 0, t.blue, t.secondary), func() { a.navigate(PageQuota60) }},
		{"overview", "AI 额度源", fmt.Sprintf("%d", quotaConnected), "实时余量监控", t.water, func() { a.navigate(PageQuota60) }},
		{"timer", "待办 / 组件", fmt.Sprintf("%d / %d", todoCount, a.widgetCount()), "今日同步项", t.focus, func() { a.navigate(PageOverview60) }},
	}
	kpiCols := 4
	if lw < 620 {
		kpiCols = 2
	}
	const kpiGap float32 = 12
	const kpiH float32 = 68
	kw := (lw - kpiGap*float32(kpiCols-1)) / float32(kpiCols)
	for i, k := range kpis {
		k := k
		col, row := i%kpiCols, i/kpiCols
		kx := lx + float32(col)*(kw+kpiGap)
		ky := ly + float32(row)*(kpiH+kpiGap)
		btn := ui.ButtonBase().Key(fmt.Sprintf("home-kpi-%d", i)).Label(k.label+" "+k.val).Style(
			s.Position(s.Absolute), s.Left(kx), s.Top(ky), s.Width(kw), s.Height(kpiH),
			s.Radius(themes.RadiusInset60), s.Background(Col(t.surface)), s.Cursor(s.CursorPointer),
			s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
			s.Hover(s.Background(Col(t.inset))),
		)
		btn.OnClick(k.onClick)
		btn.Children(func() {
			ui.Box().Style(s.Position(s.Absolute), s.Left(12), s.Top(19), s.Width(30), s.Height(30), s.Radius(6), s.Background(AlphaCol(k.color, 0.14))).IgnoreInput(true).Children(func() {
				icon60(k.icon, 7, 7, 16, k.color)
			})
			label60(k.label, 52, 13, 12, t.muted, 500, kw-62).IgnoreInput(true)
			heading60(k.val, 52, 34, 16.5, t.text, kw-62).IgnoreInput(true)
		})
	}
	kpiRows := (len(kpis) + kpiCols - 1) / kpiCols
	leftEnd := ly + float32(kpiRows)*kpiH + float32(kpiRows-1)*kpiGap + 18

	// -------- 右区：固定精密工作台检查器（1px 竖分割线） --------
	ry := y
	if !split {
		ry = leftEnd + 8
		rule60(&t, x, ry, w)
		ry += 14
	}
	rx := rightX + 18
	rw := rightW - 36
	rCursor := ry + 16

	heading60("常用入口", rx, rCursor, 14, t.text, rw)
	rightLabel60("工作台直达", rx, rCursor+2, rw, 12, t.muted, false)
	rCursor += 30

	links := []struct {
		title, detail, icon string
		page                int
	}{
		{"灵动岛", "位置、外观、交互与预览", "island", PageIsland60},
		{"功能中心", "启用需要的功能，进入各自配置", "widgets", PageModules60},
		{"功能概览", "查看音乐、专注、待办与系统状态", "overview", PageOverview60},
		{"通用设置", "主题、启动、隐私与快捷键", "settings", PageSettings},
	}
	for i, link := range links {
		link := link
		page := link.page
		a.homeLinkCard60(&t, rx, rCursor, rw, 58, link.title, link.detail, link.icon, func() {
			if page == PageSettings {
				a.openSettings(TabRoot)
				return
			}
			a.navigate(page)
		})
		rCursor += 66
		_ = i
	}

	rCursor += 6
	rule60(&t, rightX, rCursor, rightW)
	rCursor += 16

	// 引擎运行时遥测明细表（左键右值等宽排布）
	heading60("运行态遥测", rx, rCursor, 13.5, t.text, rw)
	rCursor += 26
	kvRows := [][2]string{
		{"玻璃合成管线", "WUC 实时磨砂 · 1px 锋利边光"},
		{"Agent Hook", "127.0.0.1:19876 / 命名管道"},
		{"小组件目录", fmt.Sprintf("精选 %d 款 · 已摆 %d", len(widgetKindLabels), a.widgetCount())},
		{"本地隐私模式", "零云端上报"},
	}
	for i, kv := range kvRows {
		if i > 0 {
			rule60(&t, rx, rCursor, rw)
		}
		label60(kv[0], rx, rCursor+9, 12, t.muted, 400, 108)
		rightLabel60(kv[1], rx+108, rCursor+9, rw-108, 12, t.secondary, false)
		rCursor += 32
	}
	rCursor += 10
	Button60(&t, "home-tutorial", rx, rCursor, rw, 30, "启动 30 秒实操教程", "play_arrow", ButtonKindSecondary, true, func() {
		a.startGestureTutorial()
		a.Refresh()
	})
	rightEnd := rCursor + 44

	totalH := max(leftEnd, rightEnd)
	if split {
		// 右侧检查器 1px 全高发丝左分割线与微深底色区分
		ui.Box().Style(s.Position(s.Absolute), s.Left(rightX), s.Top(y), s.Width(1), s.Height(max(float32(clipH), totalH-y)), s.Background(AlphaCol(t.spec.Divider.RGB, t.spec.Divider.Alpha))).IgnoreInput(true)
	}
	return totalH
}

func (a *App) homeLinkCard60(t *tokens60, x, y, w, h float32, title, detail, icon string, onClick func()) {
	btn := ui.ButtonBase().Key("home-link-"+title).Label(title+"："+detail).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(themes.RadiusInset60), s.Background(Col(t.surface)), s.Cursor(s.CursorPointer),
		s.BorderWidth(1), s.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)),
		s.Hover(s.Background(Col(t.inset))), s.Pressed(s.Background(Col(t.rowActive))))
	btn.OnClick(onClick)
	btn.Children(func() {
		ui.Box().Style(s.Position(s.Absolute), s.Left(10), s.Top((h-30)/2), s.Width(30), s.Height(30), s.Radius(6), s.Background(Col(t.inset))).IgnoreInput(true).Children(func() {
			icon60(icon, 7, 7, 16, t.blue)
		})
		label60(title, 50, 10, 13.5, t.text, 600, w-76).IgnoreInput(true)
		label60(detail, 50, 30, 12, t.secondary, 400, w-76).Style(s.Overflow(s.Clip)).IgnoreInput(true)
		icon60("arrow_forward", w-24, (h-14)/2, 14, t.muted).IgnoreInput(true)
	})
}
