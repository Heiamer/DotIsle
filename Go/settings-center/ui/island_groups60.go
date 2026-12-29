package ui

import (
	"fmt"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// The shell and layout preview depend on the original 0..4 page numbers.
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
	{"布局编辑器", TabLayoutEditor, 4, 0},
}

func (a *App) showIslandGroup60(base, sub int) {
	a.islandBaseTab, a.islandAdvSubTab = base, sub
	// Search and the strip shortcut may be entered from a scrolled page.
	ensureScroll(&a.Scroll[PageIsland60]).ScrollTo(0, 0)
	a.navigate(PageIsland60)
}

func (a *App) openUnifiedIslandSetting(tab uint8) {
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
	case 2, 3, 4:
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
	case 2, 3, 4:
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
	case TabLayoutEditor:
		return a.musicLayoutEditor(&a.Palette, x, y, w)
	case 130:
		y = a.islandMultiMonitor60(t, x, y, w) + themes.CardGap60
	}
	return a.islandSettingsBody(&a.Palette, x, y, w, tab-TabIslandFirst)
}
