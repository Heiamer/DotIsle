package ui

import (
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const islandAsideMin60 float32 = 900

// islandAsideW60 is the width of the pinned preview. The motion stage has
// its own preview, and narrow windows stack it above the settings.
func (a *App) islandAsideW60(w float32) float32 {
	if w < islandAsideMin60 || a.islandBaseTab == islandMotionStage60 {
		return 0
	}
	return min(float32(424), w*.36) + themes.PageX60
}

// islandAside60 stays put while the settings scroll, so every change is seen.
func (a *App) islandAside60(t *tokens60, x, y, w float32) {
	a.ensureIslandDraft60()
	const stageH float32 = 256
	a.islandPreviewCard60(t, x, y, w, stageH)
	a.islandGuide20(t, x, y+stageH+themes.CardGap60, w)
}

// island20Page is the settings column, with the preview above it when there is
// no room beside it.
func (a *App) island20Page(x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	right := themes.PageX60
	if a.islandAsideShown {
		right = float32(20)
	}
	x, y, w = x+themes.PageX60, y+themes.PageTop60, w-themes.PageX60-right
	if !a.islandAsideShown && a.islandBaseTab != islandMotionStage60 {
		const stageH float32 = 196
		a.islandPreviewCard60(&t, x, y, w, stageH)
		y = a.islandGuide20(&t, x, y+stageH+themes.CardGap60, w) + themes.CardGap60
	}
	return a.islandGroups60(&t, x, y, w)
}

func (a *App) islandPresets20(t *tokens60, x, y, w float32) float32 {
	y = SectionHeader60(t, "快速配置", "点击后立即生效。三套配置都会开启全屏自动隐藏。", x, y, w)
	presets := [...]struct {
		key, title, badge, desc string
	}{
		{"music", "纯净听歌党", "推荐", "标准悬浮岛，关闭双胶囊"},
		{"productivity", "桌面效率党", "办公", "标准悬浮岛，开启双胶囊、验证码和设备提醒"},
		{"gaming", "游戏防误触", "沉浸", "全屏自动隐藏，关闭双胶囊"},
	}
	const gap = themes.CardGap60
	const cardH float32 = 76
	// Only use columns if the longest effect description fits in full.
	cw := (w - gap*2) / 3
	stacked := cw < textWidth60(presets[1].desc, themes.TypeCaption60.Size)+themes.CardPad60*2
	if stacked {
		cw = w
	}
	for i, p := range presets {
		px := x + float32(i)*(cw+gap)
		if stacked {
			px = x
			if i > 0 {
				y += cardH + gap
			}
		}
		a.renderPresetCard20(t, px, y, cw, cardH, p.key, p.title, p.badge, p.desc)
	}
	return y + cardH
}

func (a *App) renderPresetCard20(t *tokens60, x, y, w, h float32, key, title, badge, desc string) {
	active := a.activePreset20 == key
	btn := ui.ButtonBase().Key("island-preset-"+key).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(themes.RadiusCard60), style.Cursor(style.CursorPointer)).Label("场景预设 " + title)
	// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
	btn.Style(style.Background(Col(t.surface)))
	if active {
		btn.Style(style.BorderWidth(1), style.BorderColor(Col(t.blue)), style.Background(activeFill60(t)))
	} else if t.highContrast {
		btn.Style(style.BorderWidth(1), style.BorderColor(Col(t.border)), style.Hover(style.Of(style.BorderWidth(1), style.BorderColor(Col(t.blue)))))
	} else {
		btn.Style(style.BorderWidth(1), style.BorderColor(AlphaCol(t.spec.BorderSurface.RGB, t.spec.BorderSurface.Alpha)), style.Hover(style.Of(style.BorderWidth(1), style.BorderColor(Col(t.blue)))))
	}
	btn.OnClick(wrapClick(func() {
		a.applyScenePreset20(key)
	}))
	btn.Children(func() {
		heading60(title, themes.CardPad60, 13, themes.TypeSectionTitle60.Size, t.text, w-94).IgnoreInput(true)
		tag := badge
		tagCol := t.secondary
		if active {
			tag = "使用中"
			tagCol = t.blue
		}
		chip60(t, tag, w-themes.CardPad60-52, 12, 52, 22, tagCol, active)
		label60(desc, themes.CardPad60, 42, themes.TypeCaption60.Size, t.secondary, 400, w-themes.CardPad60*2).Style(style.Overflow(style.Clip)).IgnoreInput(true)
	})
}

func (a *App) applyScenePreset20(key string) {
	a.activePreset20 = key
	d := a.islandDraft
	switch key {
	case "music":
		d.sizeMode = "classic"
		d.dualSatellite = false
		d.hideFullscreen = true
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast("已切换「纯净听歌党」预设（即时生效）")
	case "productivity":
		d.sizeMode = "classic"
		d.dualSatellite = true
		d.hideFullscreen = true
		if d.modules != nil {
			d.modules["devices"] = true
			d.modules["verification"] = true
		}
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast("已切换「桌面效率党」预设（即时生效）")
	case "gaming":
		d.sizeMode = "classic"
		d.dualSatellite = false
		d.hideFullscreen = true
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast("已切换「游戏防误触」预设（即时生效）")
	}
}

// islandGuide20 pairs the connection state with the three gestures worth knowing.
func (a *App) islandGuide20(t *tokens60, x, y, w float32) float32 {
	status, hint, tone := "等待连接", "请启动点屿主程序以查看预览。", themes.ToneWarning
	if a.Connected {
		status, hint, tone = "已连接", "更改设置后立即生效。", themes.ToneSuccess
	}
	steps := [...][3]string{
		{"target", "点击或悬停", "展开卡片，切歌、调进度和音量"},
		{"layers", "滚动滚轮", "切换音乐、番茄钟和常驻内容"},
		{"open_with", "拖动或右键", "拖到屏幕两侧贴边，右键隐藏"},
	}
	const headH, stepH float32 = 46, 50
	h := headH
	if a.guideCollapsed60 {
		h += float32(len(steps))*stepH + 8
	}
	card60(t, x, y, w, h, 0)
	badgeW := Badge60(t, tone, status, x+14, y+12)
	right := x + w - 8
	if !a.Shell60 {
		// Shell60 already places the tutorial in its title bar.
		Button60(t, "30 秒教程", right-102, y+8, 102, 30, "30 秒教程", "play_arrow", ButtonKindSecondary, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		right -= 108
	}
	guide := boolText(a.guideCollapsed60, "收起指南", "展开指南")
	Button60(t, guide, right-76, y+8, 76, 30, guide, "", ButtonKindText, true, func() {
		a.guideCollapsed60 = !a.guideCollapsed60
	})
	label60(hint, x+badgeW+24, y+14, 12, t.secondary, 400, max(40, right-76-x-badgeW-30))
	if !a.guideCollapsed60 {
		return y + h
	}
	rule60(t, x, y+headH-1, w)
	for i, step := range steps {
		top := y + headH + 4 + float32(i)*stepH
		icon60(step[0], x+16, top+16, 16, t.blue)
		label60(step[1], x+44, top+7, 13, t.text, 500, w-60)
		label60(step[2], x+44, top+26, 12, t.muted, 400, w-60)
	}
	return y + h
}

// islandStatusGroup20 以 COUI 17 CardListGroup 偏好行重做系统实时状态（天气城市可点、电池/CPU/内存、快捷设置直达）。
func (a *App) islandStatusGroup20(t *tokens60, x, y, w float32) float32 {
	const rowH float32 = 62
	const rows = 3
	cardH := rowH * rows
	card60(t, x, y, w, cardH, themes.RadiusCard60)

	// 行 1：所在城市与天气（点击直接打开城市设置弹窗，保留「设置天气城市」无障碍标签）
	weather, _ := a.State["weather"].(map[string]any)
	city := strings.TrimSpace(a.configuredWeatherCity())
	weatherVal := weatherLabel60(weather)
	if city == "" && weatherVal == "" {
		weatherVal = "未设置城市 · 点击配置"
	} else if weatherVal == "" {
		weatherVal = city
	}
	r0 := ui.ButtonBase().Key("status20-weather").Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(rowH),
		style.Radius(themes.RadiusCard60),
		style.Hover(style.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
		style.Cursor(style.CursorPointer),
	).Label("设置天气城市")
	// TODO(mygo 1.0): this handler changes a.cityPrompt, which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
	r0.OnClick(func() {
		a.cityPrompt = &cityPromptState{text: a.configuredWeatherCity()}
		a.Refresh()
	})
	r0.Children(func() {
		// TODO(mygo 1.0): .Background(AlphaCol(t.orange, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(20), style.Top(13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.orange, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60("light_mode", 9, 9, 18, t.orange)
		})
		label60("天气与所在城市", 68, 12, 15, t.text, 500, 200).IgnoreInput(true)
		label60("用于在灵动岛常驻条与桌面组件中显示实时温度", 68, 35, 12, t.secondary, 400, w-300).Style(style.Overflow(style.Clip)).IgnoreInput(true)
		rightLabel60(weatherVal+"  ›", w-240, 21, 220, 13, t.secondary, false).IgnoreInput(true)
	})

	// 行 2：实时硬件负载（CPU / 内存 / 电量）
	y1 := y + rowH
	rule60(t, x+68, y1, w-88)
	metrics, _ := a.State["systemMetrics"].(map[string]any)
	cpu, _ := stateFloat(metrics, "cpuPercent")
	mem, _ := stateFloat(metrics, "memoryPercent")
	bat, _ := a.State["battery"].(map[string]any)
	batPct, hasBat := stateFloat(bat, "percent")
	sysVal := fmt.Sprintf("CPU %.0f%% · 内存 %.0f%%", cpu, mem)
	if hasBat && batPct >= 0 {
		sysVal += fmt.Sprintf(" · 电量 %.0f%%", batPct)
	}
	// TODO(mygo 1.0): .Background(AlphaCol(t.green, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y1+13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.green, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("bolt", 9, 9, 18, t.green)
	})
	label60("系统实时负载与电量", x+68, y1+12, 15, t.text, 500, 220)
	label60("同步自原生内核，可按需在上方开启常驻监控显示", x+68, y1+35, 12, t.secondary, 400, w-320).Style(style.Overflow(style.Clip))
	rightLabel60(sysVal, x+w-260, y1+21, 240, 13, t.secondary, false)

	// 行 3：高频设置快捷直达（解决 Issue #30 找不到各项设置藏在哪的问题）
	y2 := y + rowH*2
	rule60(t, x+68, y2, w-88)
	// TODO(mygo 1.0): .Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y2+13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("settings", 9, 9, 18, t.blue)
	})
	label60("常用进阶设置直达", x+68, y2+12, 15, t.text, 500, 180)
	label60("直达歌词来源、通知筛选与灵动岛材质动效", x+68, y2+35, 12, t.secondary, 400, w-400).Style(style.Overflow(style.Clip))
	Button60(t, "音乐歌词设置", x+w-316, y2+14, 92, 34, "音乐歌词", "", 1, true, func() {
		a.openSettings(132)
	})
	Button60(t, "通知提醒设置", x+w-216, y2+14, 92, 34, "通知提醒", "", 1, true, func() {
		a.openSettings(2)
	})
	Button60(t, "材质与动效", x+w-116, y2+14, 96, 34, "材质动效", "", 1, true, func() {
		a.openUnifiedIslandSetting(129)
	})

	return y + cardH
}

func (a *App) islandAppearanceGroup20(t *tokens60, x, y, w float32) float32 {
	const pad = themes.CardPad60
	const row = themes.RowHeight44
	const inset = themes.SpaceXS60
	// 基础外观卡保持清爽聚焦：四档原生材质（内嵌圆角分组轨道） + 悬空距 + 全屏隐藏 + 显示器 + 圆角 + 双胶囊；其余字体/尺寸等均归入「高级设置」二级菜单
	const matRowH float32 = 96
	const h = 3*row + matRowH + 3*themes.RowHeight56 + 2*inset
	card60(t, x, y, w, h, themes.RadiusCard60)
	left, right := x+pad, x+w-pad
	inner := right - left
	cur := y + inset
	d := &a.islandDraft
	// The display menu exceeds SettingRow60's trailing slot.
	wideRow := func(title string, control func(float32)) {
		label60(title, left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-280)
		control(cur + (row-30)/2)
		cur += row
		rule60(t, left, cur, inner)
	}
	islandOn := a.islandMasterEnabled()
	cur = SettingRow60(t, left, cur, inner, "显示灵动岛", "关闭后可从这里或托盘找回。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, islandOn, func() { a.command("toggleVisibility", nil) }).Label("灵动岛显示")
	})
	// 5 档灵动岛原生材质：凝光视效 / 云母材质 / 莫奈毛玻璃 / 流彩渐变 / 曜黑哑光（同心内嵌圆角轨道分组）
	curMat := materialSelectedValue60(a.settings(), "IslandMaterial", "LiquidGlass")
	label60("灵动岛材质", left, cur+14, themes.TypeBodyStrong60.Size, t.text, 600, 140)
	rightLabel60("五档原生渲染材质 · 实时生效", right-220, cur+15, 220, 12, t.muted, false)
	const trayPad float32 = 4
	const trayH float32 = 42
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(left), style.Top(cur+42), style.Width(inner), style.Height(trayH),
		style.Radius(themes.RadiusInset60+2), style.Background(Col(t.inset)),
	).IgnoreInput(true)
	const matGap float32 = 4
	matBtnW := (inner - trayPad*2 - matGap*float32(len(materialOptions)-1)) / float32(len(materialOptions))
	selMatIdx := 0
	for i, opt := range materialOptions {
		if opt[1] == curMat {
			selMatIdx = i
			break
		}
	}
	c := ui.Current()
	matPos := namedSpringValue("island-mat-slider", float32(selMatIdx), motionSettle, t.reducedMotion || c.Preferences().ReduceMotion)
	matThumb := ui.Box().Style(
		style.Position(style.Absolute),
		style.Left(left+trayPad+matPos*(matBtnW+matGap)),
		style.Top(cur+42+trayPad),
		style.Width(matBtnW),
		style.Height(trayH-trayPad*2),
		style.Radius(themes.RadiusControl60),
		style.Background(Col(t.blue)),
	).IgnoreInput(true)
	if !t.highContrast {
		matThumb.Style(style.Shadow(style.BoxShadow{Y: 1, Blur: 3, Color: AlphaCol(t.blue, 0.28)}))
	}
	for i, opt := range materialOptions {
		i, opt := i, opt
		active := opt[1] == curMat
		btn := ui.ButtonBase().Key("btn60-island-mat-"+opt[1]).Label(opt[0]).AccessSelected(active).Style(
			style.Position(style.Absolute),
			style.Left(left+trayPad+float32(i)*(matBtnW+matGap)),
			style.Top(cur+42+trayPad),
			style.Width(matBtnW),
			style.Height(trayH-trayPad*2),
			style.Radius(themes.RadiusControl60),
			style.Justify(style.Center),
			style.Align(style.Center),
			style.Cursor(style.CursorPointer),
			style.Background(style.Transparent),
			style.Pressed(style.Scale(0.97)),
			poseOnlySnappy,
		)
		ink, weight := t.secondary, 500
		if active {
			ink, weight = t.onBlue, 600
		} else {
			btn.Style(style.Hover(style.Background(hoverFill60(t))))
		}
		btn.OnClick(wrapClick(func() {
			playSelectCue()
			for _, key := range islandMaterialKeys60 {
				a.pushNative(key, opt[1])
			}
			a.pushToast("已切换为「" + opt[0] + "」材质")
		}))
		btn.Children(func() {
			centered60(opt[0], 0, 0, matBtnW, trayH-trayPad*2, 13, ink, weight).IgnoreInput(true)
		})
	}
	cur += matRowH
	rule60(t, left, cur, inner)
	rangeRow := func(title string, value, lo, hi float64, commit func(float64)) {
		const numberW float32 = 66
		trackW := min(float32(320), inner-144-numberW)
		label60(title, left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-trackW-numberW-12)
		slider60(t, title, right-numberW-trackW, cur+(row-24)/2, trackW, 24, value, lo, hi, commit)
		rightLabel60(fmt.Sprintf("%.0f px", value), right-numberW, cur+(row-18)/2, numberW, 13, t.secondary, false)
		cur += row
		rule60(t, left, cur, inner)
	}
	rangeRow("顶部悬空距", d.topGap, 0, 32, func(value float64) {
		next := a.islandDraft
		next.topGap = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60("IslandTopGap")
	})
	cur = SettingRow60(t, left, cur, inner, "全屏应用自动隐藏", "退出全屏后自动恢复显示。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, d.hideFullscreen, func() {
			next := a.islandDraft
			next.hideFullscreen = !next.hideFullscreen
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label("全屏应用自动隐藏")
	})
	wideRow("显示所在屏幕", func(top float32) { a.islandDisplayPicker(right-216, top, 216, 30) })
	rangeRow("展开卡片圆角", d.cornerRadius, 8, 48, func(value float64) {
		next := a.islandDraft
		next.cornerRadius = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60("MotionRadius")
	})
	SettingRow60(t, left, cur, inner, "多任务双胶囊显示", "听歌时，将运行中的番茄钟单独显示。", false, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, d.dualSatellite, func() {
			next := a.islandDraft
			next.dualSatellite = !next.dualSatellite
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label("多任务双胶囊显示")
	})
	return y + h
}

// islandModulesGroup20 渲染「上岛模块与拖拽排序」（全部即时生效）。
func (a *App) islandModulesGroup20(t *tokens60, x, y, w float32) float32 {
	const headerH = themes.RowHeight44
	const rowH = themes.RowHeight56 + themes.Grid60
	cardH := headerH + float32(len(a.islandDraft.order))*rowH + themes.SpaceSM60
	card60(t, x, y, w, cardH, themes.RadiusCard60)
	heading60("上岛模块与顺序", x+themes.CardPad60, y+13, themes.TypeSectionTitle60.Size, t.text, 160)
	rightLabel60("拖动把手排序", x+w-themes.CardPad60-100, y+15, 100, themes.TypeCaption60.Size, t.secondary, false)

	modIcons := map[string]struct {
		icon  string
		color uint32
	}{
		"music":        {"music_note", t.music},
		"devices":      {"bluetooth", t.blue},
		"verification": {"mail", t.green},
		"focus":        {"timer", t.focus},
		"quota":        {"bolt", t.orange},
	}

	drag := &a.islandModuleDrag60
	dragSig := a.islandModuleDragSignal60()
	for i, key := range a.islandDraft.order {
		idx := i
		modKey := key
		label := islandModuleLabels60[key]
		cursor := y + headerH + float32(i)*rowH
		if i > 0 {
			rule60(t, x+96, cursor, w-118)
		}
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+12), style.Top(cursor+4), style.Width(w-24), style.Height(rowH-8), style.Radius(10), style.Background(func() style.Color {
			state := dragSig.Get()
			if state.key != "" && state.target == idx {
				return Col(t.rowActive)
			}
			return style.Transparent
		})).IgnoreInput(true)

		handle := ui.ButtonBase().Key("island-module-handle-"+key).Style(style.Position(style.Absolute), style.Left(x+14), style.Top(cursor+(rowH-36)/2), style.Width(28), style.Height(36), style.Radius(8), style.Cursor(style.CursorGrab)).Label("拖动调整" + label[0] + "顺序")
		handle.OnPointer(func(ev ui.PointerEvent) {
			switch ev.Kind {
			case ui.PointerPress:
				if ev.Button != 0 {
					return
				}
				*drag = islandModuleDrag60{key: modKey, startY: ev.Window.Y, target: idx}
				dragSig.Set(*drag)
			case ui.PointerMove:
				if drag.key != modKey {
					return
				}
				drag.dy = ev.Window.Y - drag.startY
				nextTarget := min(len(a.islandDraft.order)-1, max(0, idx+int(math.Round(float64(drag.dy/rowH)))))
				if nextTarget != drag.target {
					drag.target = nextTarget
				}
				dragSig.Set(*drag)
			case ui.PointerRelease:
				if drag.key == modKey {
					a.moveIslandModule60(idx, drag.target)
					*drag = islandModuleDrag60{}
					dragSig.Set(*drag)
					a.applyIsland60()
					a.requestRebuild()
				}
			case ui.PointerCancel:
				if drag.key == modKey {
					*drag = islandModuleDrag60{}
					dragSig.Set(*drag)
					a.requestRebuild()
				}
			}
		})
		handle.Style(style.Dynamic(func() style.Attr {
			if dragSig.Get().key == modKey {
				return style.Of(style.Background(Col(t.rowActive)), style.Cursor(style.CursorGrabbing))
			}
			return style.Of(style.Background(style.Transparent), style.Cursor(style.CursorGrab))
		}), style.Hover(style.Background(Col(t.rowActive))))
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box().Style(style.Position(style.Absolute), style.Left(10+float32(col)*5), style.Top(10+float32(row)*6.5), style.Width(2.5), style.Height(2.5), style.Radius(1.25), style.Background(func() style.Color {
						if dragSig.Get().key == modKey {
							return Col(t.blue)
						}
						return Col(t.muted)
					})).IgnoreInput(true)
				}
			}
		})

		meta := modIcons[key]
		if meta.icon == "" {
			meta.icon, meta.color = "widgets", t.blue
		}
		// TODO(mygo 1.0): .Top(cursor + 15) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(AlphaCol(meta.color, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(x+48), style.Top(cursor+(rowH-36)/2), style.Width(36), style.Height(36), style.Radius(10), style.Background(AlphaCol(meta.color, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
			icon60(meta.icon, 9, 9, 18, meta.color)
		})

		textW := w - 172
		if !islandModuleHasNativeToggle60(key) {
			textW = w - 196
		}
		label60(label[0], x+96, cursor+9, themes.TypeBodyStrong60.Size, t.text, 500, textW)
		label60(label[1], x+96, cursor+31, themes.TypeCaption60.Size, t.secondary, 400, textW).Style(style.Overflow(style.Clip))
		if islandModuleHasNativeToggle60(key) {
			on := a.islandDraft.modules[key]
			// TODO(mygo 1.0): toggle60 no longer takes a context: give the key to the element it makes with .Key
			toggle60(t, x+w-themes.CardPad60-36, cursor+(rowH-24)/2, on, func() {
				a.islandDraft.modules[key] = !on
				a.islandDraft.dirty = true
				a.applyIsland60()
			}).Label(label[0])
		} else {
			chip60(t, "核心常驻", x+w-themes.CardPad60-66, cursor+(rowH-22)/2, 66, 22, t.secondary, false)
		}
	}
	return y + cardH
}
