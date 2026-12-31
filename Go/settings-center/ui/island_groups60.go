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

// islandSections60 is the page's single tab row.
var islandSections60 = [...]struct {
	name      string
	base, sub int
}{
	{"基础", 0, 0},
	{"模块", 1, 0},
	{"常驻显示", 2, 1},
	{"交互", 2, 0},
	{"外观", 3, 0},
	{"动效", islandMotionStage60, 0},
}

func (a *App) islandSection60() int {
	for i, section := range islandSections60 {
		if section.base == a.islandBaseTab && (section.base != 2 || section.sub == a.islandAdvSubTab) {
			return i
		}
	}
	return -1
}

func (a *App) showIslandGroup60(base, sub int) {
	a.islandBaseTab, a.islandAdvSubTab = base, sub
	// Search and the strip shortcut may be entered from a scrolled page.
	ensureScroll(&a.Scroll[PageIsland60]).ScrollTo(0, 0)
	a.navigate(PageIsland60)
}

// openUnifiedIslandSetting maps a settings route to its tab; the finer routes
// open that tab's details and scroll to them.
func (a *App) openUnifiedIslandSetting(tab uint8) {
	base, sub := 0, 0
	switch tab {
	case 128:
		base = 3
	case 129:
		base, sub = 3, 1
	case 130:
		base = 2
	case 131:
		base, sub = islandMotionStage60, 1
	case tabIslandProgressStyles:
		base = islandMotionStage60
	}
	a.showIslandGroup60(base, sub)
	a.islandReveal60 = sub == 1
}

// islandDetails60 is the row that folds a tab's rarely used options.
func (a *App) islandDetails60(t *tokens60, x, y, w float32, title, detail string) (float32, bool) {
	open := a.islandAdvSubTab == 1
	if a.islandReveal60 {
		a.islandReveal60 = false
		top := y
		requestAnimFrame(func() {
			if a.Page == PageIsland60 && a.islandAdvSubTab == 1 {
				ensureScroll(&a.Scroll[PageIsland60]).ScrollTo(0, top)
			}
		})
	}
	card60(t, x, y, w, themes.RowHeight56, themes.RadiusCard60)
	y = generalAction60(t, x, y, w, title, detail, boolText(open, "收起细节", "展开细节"), ButtonKindSecondary, true, func() {
		a.islandAdvSubTab = 1 - a.islandAdvSubTab
	})
	return y + themes.CardGap60, open
}

func (a *App) islandGroups60(t *tokens60, x, y, w float32) float32 {
	const gap = themes.CardGap60
	group := a.islandSection60()
	const tabH, actionW float32 = 38, 92
	quick := a.islandBaseTab == islandQuickConfig60
	tabs := islandSections60
	// 内嵌圆角分组胶囊轨道 + 跨重建物理弹簧滑块底托，丝滑切换同级视图且零闪烁
	const trayPad float32 = 3
	var totalTabsW float32 = trayPad * 2
	var tabLefts, tabWidths [len(tabs)]float32
	curX := x + trayPad
	for i, tab := range tabs {
		tabW := textWidth60(tab.name, 13) + 26
		tabLefts[i], tabWidths[i] = curX, tabW
		totalTabsW += tabW
		curX += tabW + 2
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
		thumb := ui.Box().Style(
			style.Position(style.Absolute), style.Left(thumbX), style.Top(y+trayPad), style.Width(tabWidths[group]), style.Height(tabH-trayPad*2),
			style.Radius(themes.RadiusControl60), style.Background(Col(t.controlSelected)),
		).IgnoreInput(true)
		if t.highContrast {
			thumb.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)))
		} else {
			thumb.Style(style.Shadow(style.BoxShadow{Y: 1, Blur: 2, Color: AlphaCol(t.spec.ShadowSelected.RGB, t.spec.ShadowSelected.Alpha)}))
		}
	}
	for i, tab := range tabs {
		tabW := tabWidths[i]
		selected := group == i && !quick
		btn := ui.ButtonBase().Key("island-section-"+tab.name).Label(tab.name).Tooltip(tab.name).AccessSelected(selected).Style(
			style.Position(style.Absolute), style.Left(tabLefts[i]), style.Top(y+trayPad), style.Width(tabW), style.Height(tabH-trayPad*2),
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
				a.showIslandGroup60(tab.base, tab.sub)
			}
		}))
		btn.Children(func() {
			centered60(tab.name, 0, 0, tabW, tabH-trayPad*2, 13, ink, weight).IgnoreInput(true)
		})
	}
	action, target := "快速配置", islandQuickConfig60
	if quick {
		action, target = "返回基础", 0
	}
	if a.islandBaseTab == 1 {
		Button60(t, "island-goto-modules", x+w-actionW, y+3, actionW, 32, "管理模块", "", ButtonKindText, true, func() { a.navigate(PageModules60) })
	} else {
		Button60(t, "island-open-quick", x+w-actionW, y+3, actionW, 32, action, "", ButtonKindSecondary, true, func() { a.showIslandGroup60(target, 0) })
	}
	y += tabH + gap
	switch a.islandBaseTab {
	case islandQuickConfig60:
		return a.islandPresets20(t, x, y, w)
	case islandMotionStage60:
		p := &a.Palette
		y = a.musicStageView60(t, x, y, w) + gap
		y = a.islandGlow60(p, x, y, w)
		y, open := a.islandDetails60(t, x, y, w, "形变曲线与弹簧", "展开收起的时长、手感和圆角，默认值适合大多数人。")
		if open {
			y = a.islandMotionCurve60(p, x, y, w)
		}
		return y
	case 1:
		y = a.islandModulesGroup20(t, x, y, w) + gap
		return a.islandModuleRoutingSummary60(t, x, y, w)
	case 3:
		p := &a.Palette
		y = a.islandTabSize(p, x, y, w)
		y = a.islandColors60(p, x, y, w)
		y, open := a.islandDetails60(t, x, y, w, "颜色与材质细节", "固定颜色、分别设置材质、透明度与磨砂。")
		if open {
			y = a.islandMaterialDetails60(p, x, y, w)
		}
		return y
	case 2:
		if a.islandAdvSubTab == 1 {
			return a.islandResidentBody60(&a.Palette, x, y, w)
		}
		if len(a.multiMonitorDisplays()) > 1 {
			y = a.islandMultiMonitor60(t, x, y, w) + gap
			return a.islandInteractionBody60(&a.Palette, x, y, w)
		}
		return a.islandMultiMonitor60(t, x, a.islandInteractionBody60(&a.Palette, x, y, w), w)
	}
	a.musicCard60(t, x, y, w, 124)
	return a.islandAppearanceGroup20(t, x, y+124+gap, w)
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
