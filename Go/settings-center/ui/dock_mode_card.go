// PRD §6.1: 显示与停靠模式、当前模式专属设置与全局共享空闲策略三张克制白卡。
package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func (a *App) nestedObj(key string) map[string]any {
	s := a.settings()
	if m, ok := s[key].(map[string]any); ok && m != nil {
		return m
	}
	return map[string]any{}
}

func (a *App) nestedString(objKey, field, def string) string {
	if v, ok := a.nestedObj(objKey)[field].(string); ok && v != "" {
		return v
	}
	return def
}

func (a *App) nestedBool(objKey, field string, def bool) bool {
	if v, ok := a.nestedObj(objKey)[field].(bool); ok {
		return v
	}
	return def
}

func (a *App) nestedFloat(objKey, field string, def float64) float64 {
	if v, ok := numeric60(a.nestedObj(objKey)[field]); ok {
		return v
	}
	return def
}

func (a *App) pushNestedField(objKey, field string, val any) {
	a.pushNative(objKey, map[string]any{field: val})
}

func (a *App) pushNoLyricField(field, val string) {
	cur := map[string]any{}
	if existing, ok := a.nestedObj("taskbar")["noLyricDisplay"].(map[string]any); ok {
		for k, v := range existing {
			cur[k] = v
		}
	}
	cur[field] = val
	a.pushNestedField("taskbar", "noLyricDisplay", cur)
}

func (a *App) noLyricPolicy(field, def string) string {
	if nl, ok := a.nestedObj("taskbar")["noLyricDisplay"].(map[string]any); ok {
		if v, ok := nl[field].(string); ok && v != "" {
			return v
		}
	}
	return def
}

// dockAndIdleCards 渲染 PRD §6.1 三张克制白卡（显示与停靠模式 / 当前模式专属设置 / 空闲显示）。
func (a *App) dockAndIdleCards(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	dockMode := a.islandString("dockMode", "Top")
	if dockMode == "" {
		if a.islandBool("TaskbarModeEnabled", false) {
			dockMode = "Taskbar"
		} else {
			dockMode = "Top"
		}
	}

	// ==================== 卡片一：显示与停靠模式（顶部与侧边灵动岛合并为统一形态） ====================
	y = a.islandHeading(p, tr(i18n.KeyUiDockModeCardB7e6803e), x, y, w)
	isTaskbar := dockMode == "Taskbar"
	modeIdx := 0
	if isTaskbar {
		modeIdx = 1
	}
	floatingOn := a.islandBool("Floating", false)
	dragSide := !floatingOn && a.islandBool("dragToSideDock", true)
	const card1H = float32(104 + settingToggleH*2)
	settingCard(x, y, w, card1H, s.Container)
	Label(tr(i18n.KeyUiDockModeCard3ca7c5ba), x+24, y+15, 15, s.OnSurface, true, w-48)
	SegmentedKeyed(p, "dockMode", x+24, y+50, w-48, []string{tr(i18n.KeyUiDockModeCard1ddb01f0), tr(i18n.KeyUiDockModeCard5bb2d21c)}, modeIdx, func(i int) {
		if i == 1 {
			a.pushNative("dockMode", "Taskbar")
		} else {
			a.pushNative("dockMode", "Top")
		}
	})
	rowY := y + 104
	settingSeparator(p, x+16, rowY, w-32)
	dragDetail := tr(i18n.KeyUiDockModeCard3b6905ee)
	if floatingOn {
		dragDetail = tr(i18n.KeyUiDockModeCard26e7a38d)
	}
	settingToggleRow(p, "dragToSideDock", tr(i18n.KeyUiDockModeCard6c8b56ec),
		dragDetail, x+16, rowY, w-32, dragSide, func() {
			a.pushNative("dragToSideDock", !dragSide)
		})
	rowY += settingToggleH
	settingSeparator(p, x+16, rowY, w-32)
	hideFull := a.islandBool("HideIslandWhenFullscreen", true)
	settingToggleRow(p, "HideIslandWhenFullscreen_dock", tr(i18n.KeyUiDockModeCardBc9f14a6),
		tr(i18n.KeyUiDockModeCardB3962b92), x+16, rowY, w-32, hideFull, func() {
			a.pushNative("HideIslandWhenFullscreen", !hideFull)
		})
	y += card1H + 16

	// ==================== 卡片二：当前模式专属设置 ====================
	if !isTaskbar && dragSide {
		y = a.islandHeading(p, tr(i18n.KeyUiDockModeCardD094c251), x, y, w)
		edge := a.nestedString("sideDock", "edge", "Left")
		trig := a.nestedString("sideDock", "expandTrigger", "Click")
		prog := a.nestedString("sideDock", "coverProgressStyle", "Stroke")

		const sideH = float32(100 * 3)
		settingCard(x, y, w, sideH, s.Container)

		// 1. 当前停靠边缘（顶边 / 左侧 / 右侧，拖拽后自动同步）
		Label(tr(i18n.KeyUiDockModeCard628276cf), x+24, y+14, 15, s.OnSurface, true, w-48)
		posIdx := 0
		if dockMode == "Side" {
			if edge == "Right" {
				posIdx = 2
			} else {
				posIdx = 1
			}
		}
		SegmentedKeyed(p, "sideDock.position", x+24, y+48, w-48, []string{tr(i18n.KeyUiDockModeCardD74c15b6), tr(i18n.KeyUiDockModeCardBd14ce86), tr(i18n.KeyUiDockModeCardCe8cd407)}, posIdx, func(i int) {
			switch i {
			case 0:
				a.pushNative("dockMode", "Top")
			case 1:
				a.pushNestedField("sideDock", "edge", "Left")
				a.pushNative("dockMode", "Side")
			case 2:
				a.pushNestedField("sideDock", "edge", "Right")
				a.pushNative("dockMode", "Side")
			}
		})

		// 2. 侧边展开触发
		y2 := y + 100
		settingSeparator(p, x+16, y2, w-32)
		Label(tr(i18n.KeyUiDockModeCardA7d9898b), x+24, y2+14, 15, s.OnSurface, true, w-48)
		trigIdx := 0
		if trig == "Hover" {
			trigIdx = 1
		}
		SegmentedKeyed(p, "sideDock.expandTrigger", x+24, y2+48, w-48, []string{tr(i18n.KeyUiDockModeCardB98e8359), tr(i18n.KeyUiDockModeCard8a68e1d6)}, trigIdx, func(i int) {
			if i == 1 {
				a.pushNestedField("sideDock", "expandTrigger", "Hover")
			} else {
				a.pushNestedField("sideDock", "expandTrigger", "Click")
			}
		})

		// 3. 侧边封面进度
		y3 := y + 200
		settingSeparator(p, x+16, y3, w-32)
		Label(tr(i18n.KeyUiDockModeCard68473fc0), x+24, y3+14, 15, s.OnSurface, true, w-48)
		progOpts := []string{"Stroke", "Wave", "Off"}
		progIdx := 0
		for i, k := range progOpts {
			if prog == k {
				progIdx = i
			}
		}
		SegmentedKeyed(p, "sideDock.coverProgressStyle", x+24, y3+48, w-48, []string{tr(i18n.KeyUiDockModeCard12e560c0), tr(i18n.KeyUiDockModeCard846d7f26), tr(i18n.KeyCommonActionClose)}, progIdx, func(i int) {
			a.pushNestedField("sideDock", "coverProgressStyle", progOpts[i])
		})
		y += sideH + 16
	} else if isTaskbar {
		y = a.islandHeading(p, tr(i18n.KeyUiDockModeCard65d2e28f), x, y, w)
		autoAvoid := a.nestedBool("taskbar", "autoAvoidIcons", true)
		showBadge := a.nestedBool("taskbar", "showPlayerBadge", true)
		trig := a.nestedString("taskbar", "expandTrigger", "Click")
		prog := a.nestedString("taskbar", "coverProgressStyle", "Stroke")

		extraH := float32(0)
		if !autoAvoid {
			extraH = 196
		}
		const baseTbH = float32(settingToggleH*2 + 100*2 + 118)
		tbH := baseTbH + extraH
		settingCard(x, y, w, tbH, s.Container)

		curY := y
		settingToggleRow(p, "taskbar.autoAvoidIcons", tr(i18n.KeyUiDockModeCardD703846d),
			tr(i18n.KeyUiDockModeCard9d686675), x+16, curY, w-32, autoAvoid, func() {
				a.pushNestedField("taskbar", "autoAvoidIcons", !autoAvoid)
			})
		curY += settingToggleH

		if !autoAvoid {
			settingSeparator(p, x+16, curY, w-32)
			Label(tr(i18n.KeyUiDockModeCardD6352acd), x+24, curY+14, 15, s.OnSurface, true, w-48)
			align := a.nestedString("taskbar", "alignMode", a.islandString("TaskbarDockAlign", "Auto"))
			alignOpts := []string{"Auto", "Left", "Right", "Free"}
			alignIdx := 0
			for i, k := range alignOpts {
				if align == k {
					alignIdx = i
				}
			}
			SegmentedKeyed(p, "taskbar.alignMode", x+24, curY+48, w-48, []string{tr(i18n.KeyUiDockModeCard4afad877), tr(i18n.KeyUiDockModeCard440495fc), tr(i18n.KeyUiDockModeCard1e4e7a17), tr(i18n.KeyUiDockModeCard4c974ea8)}, alignIdx, func(i int) {
				a.pushNestedField("taskbar", "alignMode", alignOpts[i])
			})
			curY += 100
			settingSeparator(p, x+16, curY, w-32)
			posVal := a.nestedFloat("taskbar", "positionPct", a.islandFloat("TaskbarPosition", 0))
			Label(tr(i18n.KeyUiDockModeCardC62be4a7), x+24, curY+14, 15, s.OnSurface, false, w-160)
			Label(fmt.Sprintf("%.0f %%", posVal), x+w-110, curY+14, 13, s.Primary, true, 86)
			Slider(p, "taskbar.positionPct", x+24, curY+52, w-48, 28, clamp01(posVal/100.0), true, func(f float64) {
				a.pushNestedField("taskbar", "positionPct", math.Round(f*100.0))
			})
			curY += 96
		}

		settingSeparator(p, x+16, curY, w-32)
		Label(tr(i18n.KeyUiDockModeCard0dcfc991), x+24, curY+14, 15, s.OnSurface, true, w-48)
		trigIdx := 0
		if trig == "Hover" {
			trigIdx = 1
		}
		SegmentedKeyed(p, "taskbar.expandTrigger", x+24, curY+48, w-48, []string{tr(i18n.KeyUiDockModeCardB98e8359), tr(i18n.KeyUiDockModeCard8a68e1d6)}, trigIdx, func(i int) {
			if i == 1 {
				a.pushNestedField("taskbar", "expandTrigger", "Hover")
			} else {
				a.pushNestedField("taskbar", "expandTrigger", "Click")
			}
		})
		curY += 100

		settingSeparator(p, x+16, curY, w-32)
		Label(tr(i18n.KeyUiDockModeCard088ed926), x+24, curY+14, 15, s.OnSurface, true, w-48)
		progOpts := []string{"Stroke", "Wave", "Off"}
		progIdx := 0
		for i, k := range progOpts {
			if prog == k {
				progIdx = i
			}
		}
		SegmentedKeyed(p, "taskbar.coverProgressStyle", x+24, curY+48, w-48, []string{tr(i18n.KeyUiDockModeCard12e560c0), tr(i18n.KeyUiDockModeCard846d7f26), tr(i18n.KeyCommonActionClose)}, progIdx, func(i int) {
			a.pushNestedField("taskbar", "coverProgressStyle", progOpts[i])
		})
		curY += 100

		settingSeparator(p, x+16, curY, w-32)
		settingToggleRow(p, "taskbar.showPlayerBadge", tr(i18n.KeyUiDockModeCard810e62f1),
			tr(i18n.KeyUiDockModeCardFd545a5f), x+16, curY, w-32, showBadge, func() {
				a.pushNestedField("taskbar", "showPlayerBadge", !showBadge)
			})
		curY += settingToggleH

		// 无歌词三态快捷切换（检索中 / 纯音乐 / 未找到）
		settingSeparator(p, x+16, curY, w-32)
		Label(tr(i18n.KeyUiDockModeCard1ad3fce2), x+24, curY+14, 14, s.OnSurface, true, w-48)
		nf := a.noLyricPolicy("notFound", "Title")
		nfOpts := []string{"Title", "Artist", "Empty"}
		nfIdx := 0
		for i, k := range nfOpts {
			if nf == k {
				nfIdx = i
			}
		}
		SegmentedKeyed(p, "taskbar.noLyric", x+24, curY+52, w-48, []string{tr(i18n.KeyUiDockModeCard7dcc41a1), tr(i18n.KeyUiDockModeCard46a16630), tr(i18n.KeyUiDockModeCard29d1a3d7)}, nfIdx, func(i int) {
			v := nfOpts[i]
			a.pushNoLyricField("searching", v)
			a.pushNoLyricField("instrumental", v)
			a.pushNoLyricField("notFound", v)
		})
		y += tbH + 16
	}

	// ==================== 卡片三：不播歌时的空闲显示（侧边与任务栏全局共享） ====================
	y = a.islandHeading(p, tr(i18n.KeyUiDockModeCardD020afee), x, y, w)
	idleMode := a.nestedString("idleFallback", "mode", "FallbackChain")
	graceSec := int(math.Round(a.nestedFloat("idleFallback", "pauseGraceSeconds", 15)))

	const card3H = float32(100 + 100 + 82)
	settingCard(x, y, w, card3H, s.Container)

	Label(tr(i18n.KeyUiDockModeCard42355801), x+24, y+14, 15, s.OnSurface, true, w-48)
	idleOpts := []string{"FallbackChain", "AutoHide", "WakeIconOnly"}
	idleIdx := 0
	for i, k := range idleOpts {
		if idleMode == k {
			idleIdx = i
		}
	}
	SegmentedKeyed(p, "idleFallback.mode", x+24, y+48, w-48, []string{tr(i18n.KeyUiDockModeCardEaad5f74), tr(i18n.KeyUiDockModeCard90482e5d), tr(i18n.KeyUiDockModeCard22cefc49)}, idleIdx, func(i int) {
		a.pushNestedField("idleFallback", "mode", idleOpts[i])
	})

	gY := y + 100
	settingSeparator(p, x+16, gY, w-32)
	Label(tr(i18n.KeyUiDockModeCard6a98557b), x+24, gY+14, 15, s.OnSurface, true, w-48)
	graceOpts := []int{0, 15, 30, 60}
	graceIdx := 1
	for i, sec := range graceOpts {
		if graceSec == sec {
			graceIdx = i
		}
	}
	SegmentedKeyed(p, "idleFallback.pauseGraceSeconds", x+24, gY+48, w-48, []string{"0s", "15s", "30s", "60s"}, graceIdx, func(i int) {
		a.pushNestedField("idleFallback", "pauseGraceSeconds", float64(graceOpts[i]))
	})

	// 回退链实时状态预览：1. AI 配额 -> 2. 外设电量 -> 3. 系统性能
	pY := y + 200
	settingSeparator(p, x+16, pY, w-32)
	Label(tr(i18n.KeyUiDockModeCard0876a67a), x+24, pY+12, 13, s.OnSurfaceVariant, true, w-48)
	aiReady, batReady := false, false
	if st, ok := a.State["idleFallbackStatus"].(map[string]any); ok && st != nil {
		aiReady, _ = st["aiReady"].(bool)
		batReady, _ = st["batteryReady"].(bool)
	}
	statusTag := func(ready bool) string {
		if ready {
			return tr(i18n.KeyWidgetNetOnline)
		}
		return tr(i18n.KeyUiDockModeCard786d17cf)
	}
	previewLine := fmt.Sprintf(tr(i18n.KeyUiDockModeCardCf72216f),
		statusTag(aiReady), statusTag(batReady))
	// TODO(mygo 1.0): .Background(Col(s.High)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+24), style.Top(pY+38), style.Width(w-48), style.Height(30), style.Radius(8), style.Background(Col(s.High))).Children(func() {
		Label(previewLine, 12, 7, 12, s.OnSurface, false, w-72)
	})

	return y + card3H + 16
}
