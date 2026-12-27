package ui

import "dotisle/settings/themes"

// The shell and layout preview depend on the original 0..4 page numbers.
const islandQuickConfig60 = 5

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
	case 2, 3, 4:
		group = 2
	}
	rule60(t, x, y+36, w)
	for i, name := range []string{"基础", "模块", "高级"} {
		i := i
		tabItem60(t, "island-section-"+name, name, name, x+float32(i)*84, y, 80, 36, group == i, func() {
			if i != group || a.islandBaseTab == islandQuickConfig60 {
				a.showIslandGroup60(i, 0)
			}
		})
	}
	right := x + w - themes.SpaceMD60
	switch a.islandBaseTab {
	case 1:
		Button60(t, "前往扩展模块", right-138, y, 138, 36, "管理扩展模块 ›", "", ButtonKindText, true, func() { a.navigate(PageModules60) }).Key("island-goto-modules")
	case islandQuickConfig60:
		Button60(t, "返回基础", right-108, y, 108, 36, "返回基础", "", ButtonKindSecondary, true, func() {
			a.showIslandGroup60(0, 0)
		})
	default:
		Button60(t, "快速配置", right-108, y, 108, 36, "快速配置", "", ButtonKindSecondary, true, func() { a.showIslandGroup60(islandQuickConfig60, 0) }).Key("island-open-quick")
	}
	y += 36 + gap
	switch a.islandBaseTab {
	case islandQuickConfig60:
		return a.islandPresets20(t, x, y, w)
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

// islandModuleRoutingSummary60 在模块页底部呈现上岛活动优先级与避让策略说明卡。
func (a *App) islandModuleRoutingSummary60(t *tokens60, x, y, w float32) float32 {
	const h float32 = 172
	card60(t, x, y, w, h, themes.RadiusCard60)
	heading60("上岛调度优先级与避让规则", x+16, y+14, 14, t.text, w-32)
	rule60(t, x+16, y+44, w-32)
	rows := [3][2]string{
		{"瞬时高优事件", "验证码、耳机/手柄连接与 AI Agent 审批请求自动抢占前台"},
		{"常驻媒体与专注", "无高优事件时自动回归音乐歌词或番茄钟卫星胶囊"},
		{"全屏智能避让", "检测到全屏游戏或视频播放时按配置自动淡出隐藏"},
	}
	for i, r := range rows {
		ry := y + 54 + float32(i)*36
		if i > 0 {
			rule60(t, x+16, ry-4, w-32)
		}
		label60(r[0], x+16, ry+4, 12, t.text, 500, 108)
		label60(r[1], x+128, ry+4, 12, t.secondary, 400, w-144)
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
	segmented60(t, labels, x, y, min(w, 650), 30, selected, func(i int) {
		a.openUnifiedIslandSetting(islandAdvanced60[i].tab)
	})
	y += 30 + themes.CardGap60
	tab := islandAdvanced60[selected].tab
	switch tab {
	case TabLayoutEditor:
		return a.musicLayoutEditor(&a.Palette, x, y, w)
	case 130:
		y = a.islandMultiMonitor60(t, x, y, w) + themes.CardGap60
	}
	return a.islandSettingsBody(&a.Palette, x, y, w, tab-TabIslandFirst)
}
