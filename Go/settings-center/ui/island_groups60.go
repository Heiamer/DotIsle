package ui

import (
	"fmt"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const (
	islandQuickConfig60 = 5
	islandMotionStage60 = 6
)

// Search and in-page navigation share the same base/sub pair.
var islandAdvanced60 = [...]struct {
	name      string
	tab       uint8
	base, sub int
}{
	{"多屏与交互", 130, 2, 0},
	{"尺寸与排版", 128, 3, 0},
	{"材质与取色", 129, 3, 1},
	{"光效与动效", 131, 3, 2},
}

func (a *App) showIslandGroup60(base, sub int) {
	a.islandBaseTab, a.islandAdvSubTab = base, sub
	// Search and the strip shortcut may be entered from a scrolled page.
	ensureScroll(&a.Scroll[PageIsland60]).ScrollTo(0, 0)
	a.navigate(PageIsland60)
}

func (a *App) openUnifiedIslandSetting(tab uint8) {
	if tab == tabIslandProgressStyles {
		a.showIslandGroup60(islandMotionStage60, 0)
		return
	}
	for _, section := range islandAdvanced60 {
		if tab == section.tab {
			a.showIslandGroup60(section.base, section.sub)
			return
		}
	}
	a.showIslandGroup60(0, 0)
}

func (a *App) islandGroups60(t *tokens60, x, y, w float32) float32 {
	const gap = themes.CardGap60
	group := 0
	switch a.islandBaseTab {
	case 1:
		group = 1
	case islandMotionStage60:
		group = 2
	case 2, 3:
		group = 3
	}
	const tabH float32 = 38
	quick := a.islandBaseTab == islandQuickConfig60
	tabs := [...]struct {
		name string
		base int
		w    float32
	}{
		{"基础", 0, 62},
		{"模块", 1, 62},
		{"动效预演", islandMotionStage60, 84},
		{"高级设置", 2, 84},
	}
	// 内嵌圆角分组胶囊轨道 + 跨重建物理弹簧滑块底托，丝滑切换同级视图且零闪烁
	const trayPad float32 = 3
	var totalTabsW float32 = trayPad * 2
	var tabLefts [len(tabs)]float32
	curX := x + trayPad
	for i, tab := range tabs {
		tabLefts[i] = curX
		totalTabsW += tab.w
		curX += tab.w + 2
		if i > 0 {
			totalTabsW += 2
		}
	}
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(totalTabsW), style.Height(tabH),
		style.Radius(themes.RadiusInset60), style.Background(Col(t.inset)),
	).IgnoreInput(true)
	if !quick && group >= 0 && group < len(tabs) {
		c := ui.Current()
		reduced := t.reducedMotion || c.Preferences().ReduceMotion
		thumbX := namedSpringValue("island-group-x", tabLefts[group], motionSettle, reduced)
		thumbW := namedSpringValue("island-group-w", tabs[group].w, motionSettle, reduced)
		thumb := ui.Box().Style(
			style.Position(style.Absolute), style.Left(thumbX), style.Top(y+trayPad), style.Width(thumbW), style.Height(tabH-trayPad*2),
			style.Radius(themes.RadiusControl60), style.Background(Col(t.controlSelected)),
		).IgnoreInput(true)
		if t.highContrast {
			thumb.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
		} else {
			thumb.Style(style.Shadow(style.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha)}))
		}
	}
	for i, tab := range tabs {
		i, tab := i, tab
		selected := group == i && !quick
		btn := ui.ButtonBase().Key("island-section-"+tab.name).Label(tab.name).AccessSelected(selected).Style(
			style.Position(style.Absolute), style.Left(tabLefts[i]), style.Top(y+trayPad), style.Width(tab.w), style.Height(tabH-trayPad*2),
			style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer), style.Pressed(style.Scale(0.97)),
			poseOnlySnappy,
		)
		ink, weight := t.secondary, 400
		if selected {
			ink, weight = t.text, 600
		} else {
			btn.Style(style.Background(style.Transparent), style.Hover(style.Background(hoverFill60(t))))
		}
		btn.OnClick(wrapClick(func() {
			if i != group || quick {
				playSelectCue()
				a.showIslandGroup60(tab.base, 0)
			}
		}))
		btn.Children(func() {
			centered60(tab.name, 0, 0, tab.w, tabH-trayPad*2, 13, ink, weight).IgnoreInput(true)
		})
	}
	action, target := "快速配置", islandQuickConfig60
	if quick {
		action, target = "返回基础", 0
	}
	if a.islandBaseTab == 1 {
		Button60(t, "island-goto-modules", x+w-116, y+3, 116, 32, "管理扩展模块", "", ButtonKindText, true, func() { a.navigate(PageModules60) })
	} else {
		Button60(t, "island-open-quick", x+w-92, y+3, 92, 32, action, "", ButtonKindSecondary, true, func() { a.showIslandGroup60(target, 0) })
	}
	y += tabH + gap
	switch a.islandBaseTab {
	case islandQuickConfig60:
		return a.islandPresets20(t, x, y, w)
	case islandMotionStage60:
		return a.musicStageView60(t, x, y, w)
	case 1:
		y = a.islandModulesGroup20(t, x, y, w) + gap
		y = a.islandPersistent60(t, x, y, w) + gap
		return a.islandModuleRoutingSummary60(t, x, y, w)
	case 2, 3:
		return a.islandAdvancedGroup60(t, x, y, w)
	default:
		y = a.islandAppearanceGroup20(t, x, y, w) + gap
	}
	return a.islandModulesGroup20(t, x, y, w)
}

// islandModuleRoutingSummary60 explains what wins when several things want the island.
func (a *App) islandModuleRoutingSummary60(t *tokens60, x, y, w float32) float32 {
	rows := [...][2]string{
		{"先显示突发事件", "验证码、设备连接和 Agent 审批会临时占用灵动岛"},
		{"再回到常驻内容", "没有突发事件时显示音乐歌词或番茄钟"},
		{"全屏时让开", "全屏游戏或视频时，按设置自动隐藏"},
	}
	const rowH = themes.RowHeight56
	h := 46 + float32(len(rows))*rowH + 4
	card60(t, x, y, w, h, 0)
	top := cardHead60(t, "info", "同时有多件事时怎么显示", x, y, w) + 2
	for i, row := range rows {
		rowY := top + float32(i)*rowH
		if i > 0 {
			rule60(t, x+44, rowY, w-60)
		}
		centered60(fmt.Sprint(i+1), x+14, rowY+18, 22, 22, 12, t.blue, 600)
		label60(row[0], x+44, rowY+10, 13.5, t.text, 500, w-60)
		label60(row[1], x+44, rowY+31, 12, t.muted, 400, w-60)
	}
	return y + h
}

func (a *App) islandAdvancedGroup60(t *tokens60, x, y, w float32) float32 {
	labels := make([]string, len(islandAdvanced60))
	selected := 0
	for i, section := range islandAdvanced60 {
		labels[i] = section.name
		if section.base == a.islandBaseTab && (section.base != 3 || section.sub == a.islandAdvSubTab) {
			selected = i
		}
	}
	segmented60(t, labels, x, y, w, 34, selected, func(i int) {
		a.openUnifiedIslandSetting(islandAdvanced60[i].tab)
	})
	y += 34 + themes.CardGap60
	tab := islandAdvanced60[selected].tab
	switch tab {
	case 130:
		y = a.islandMultiMonitor60(t, x, y, w) + themes.CardGap60
	}
	y = a.islandSettingsBody(&a.Palette, x, y, w, tab-TabIslandFirst)
	if tab == 130 {
		y = a.islandHoverWheelCard60(t, x, y+themes.CardGap60, w)
	}
	return y
}

func clampInt60(v, lo, hi int) int {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

// islandHoverWheelCard60 在所有常驻/活动/边缘模式中统一暴露悬停展开触发方式、展开/收起延迟滑块与滚轮行为配置。
func (a *App) islandHoverWheelCard60(t *tokens60, x, y, w float32) float32 {
	cfg := a.persistentConfigSnapshot()
	expandTrigger := persistentStr(cfg, "expand_trigger", "hover")
	hoverMs := clampInt60(persistentInt(cfg, "hover_expand_delay_ms", 300), 150, 600)
	collapseMs := clampInt60(persistentInt(cfg, "collapse_delay_ms", 450), 200, 1500)
	wheelAction := persistentStr(cfg, "hover_wheel_action", "")
	if wheelAction == "" {
		if persistentBool(cfg, "wheel_paging_enabled", true) {
			wheelAction = "cycle_cards"
		} else {
			wheelAction = "none"
		}
	}

	const cardH float32 = 312
	card60(t, x, y, w, cardH, 0)
	iy := cardHead60(t, "sliders", "悬停、延迟与滚轮交互", x, y, w) + 6
	ix := x + 18
	innerW := w - 36

	// 1. 展开触发方式
	label60("展开方式", ix, iy+6, 13, t.text, 500, 110)
	trigIdx := 0
	if expandTrigger == "click" {
		trigIdx = 1
	}
	segmented60(t, []string{"悬停自动展开", "点击展开"}, ix+120, iy, innerW-120, 32, trigIdx, func(i int) {
		if i == 1 {
			cfg["expand_trigger"] = "click"
		} else {
			cfg["expand_trigger"] = "hover"
		}
		a.commitPersistentConfig(cfg)
	})
	iy += 46

	// 2. 悬停展开延迟（150-600ms）
	label60("悬停展开延迟", ix, iy, 13, t.text, 500, 140)
	rightLabel60(fmt.Sprintf("%d ms", hoverMs), ix+innerW-88, iy, 88, 12.5, t.blue, true)
	Slider(&a.Palette, "pm-hover-delay", ix, iy+24, innerW, 24, float64(hoverMs-150)/450.0, true, func(f float64) {
		ms := clampInt60(150+int(f*450.0+0.5), 150, 600)
		cfg["hover_expand_delay_ms"] = ms
		a.commitPersistentConfig(cfg)
	})
	iy += 58

	// 3. 离开自动收起延迟（200-1500ms）
	label60("自动收起延迟", ix, iy, 13, t.text, 500, 140)
	rightLabel60(fmt.Sprintf("%d ms", collapseMs), ix+innerW-88, iy, 88, 12.5, t.blue, true)
	Slider(&a.Palette, "pm-collapse-delay", ix, iy+24, innerW, 24, float64(collapseMs-200)/1300.0, true, func(f float64) {
		ms := clampInt60(200+int(f*1300.0+0.5), 200, 1500)
		cfg["collapse_delay_ms"] = ms
		a.commitPersistentConfig(cfg)
	})
	iy += 60

	// 4. 悬停滚轮行为（切换卡片 / 调节音量 / 切歌 / 禁用）
	rule60(t, ix, iy, innerW)
	iy += 12
	label60("悬停滚轮行为", ix, iy, 13, t.text, 500, innerW)
	iy += 24
	wheelKeys := []string{"cycle_cards", "volume", "media_track", "none"}
	wheelLabels := []string{"切换卡片", "调节音量", "切歌", "禁用"}
	wheelIdx := 0
	for i, k := range wheelKeys {
		if k == wheelAction {
			wheelIdx = i
			break
		}
	}
	segmented60(t, wheelLabels, ix, iy, innerW, 34, wheelIdx, func(i int) {
		if i < 0 || i >= len(wheelKeys) {
			return
		}
		cfg["hover_wheel_action"] = wheelKeys[i]
		cfg["wheel_paging_enabled"] = wheelKeys[i] == "cycle_cards"
		a.commitPersistentConfig(cfg)
	})
	return y + cardH
}
