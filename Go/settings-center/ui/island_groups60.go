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
	a.recordBreadcrumb("nav", fmt.Sprintf("灵动岛分栏(%d/%d)", base, sub), "", true)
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
		// 按轨道内相对偏移与宽度做弹簧过渡，避免切到动效页/窗口缩放/折叠侧栏时选块飞出胶囊轨
		thumbW := namedSpringValue("island-group-w", tabWidths[group], motionSettle, reduced)
		thumbW = clampF32(thumbW, 24, max(24, totalTabsW-trayPad*2))
		relX := namedSpringValue("island-group-rel-x", tabLefts[group]-x, motionSettle, reduced)
		relX = clampF32(relX, trayPad, max(trayPad, totalTabsW-trayPad-thumbW))
		thumb := ui.Box().Key("island-group-thumb").Style(
			style.Position(style.Absolute), style.Left(x+relX), style.Top(y+trayPad), style.Width(thumbW), style.Height(tabH-trayPad*2),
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
		y, open := a.islandDetails60(t, x, y, w, "边缘柔光与形变曲线", "计时/更新微光、音乐光晕方式，以及展开收起的弹簧手感。")
		if open {
			y = a.islandGlow60(p, x, y, w)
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
	a.musicCardCompact60(t, x, y, w, 78)
	return a.islandAppearanceGroup20(t, x, y+78+gap, w)
}

// islandModuleRoutingSummary60 以单行轻量提示说明多事件抢占优先级，避免大块静态说教卡片占屏。
func (a *App) islandModuleRoutingSummary60(t *tokens60, x, y, w float32) float32 {
	const h float32 = 42
	card60(t, x, y, w, h, themes.RadiusCard60)
	icon60("info", x+themes.CardPad60, y+(h-15)/2, 15, t.blue).IgnoreInput(true)
	label60("显示优先级：验证码与设备突发提醒优先上岛，随后回到音乐或专注，全屏时自动让开。", x+themes.CardPad60+24, y+(h-18)/2, 12.5, t.secondary, 400, w-themes.CardPad60*2-24).Style(style.Overflow(style.Clip))
	return y + h
}
