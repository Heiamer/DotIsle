package ui

import (
	"fmt"
	"math"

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
	const stageH float32 = 268
	a.islandPreviewCard60(t, x, y, w, stageH)
	nextY := a.islandGuide20(t, x, y+stageH+themes.CardGap60, w)
	if !a.guideCollapsed60 {
		a.islandAsideQuickToggles60(t, x, nextY+themes.CardGap60, w)
	}
}

// islandAsideQuickToggles60 在右侧预览栏下方提供高频开关（统一常驻模式总控 + 全屏自动隐藏），消除双常驻开关互搏。
func (a *App) islandAsideQuickToggles60(t *tokens60, x, y, w float32) {
	cfg := a.persistentConfigSnapshot()
	persistentOn := a.islandBool("IslandKeepVisibleEnabled", false) || persistentStr(cfg, "mode", "active_only") != "active_only"
	hideFullscreen := a.islandDraft.hideFullscreen
	const pad float32 = themes.CardPad60
	inner := w - 2*pad
	const h float32 = 44 + 2*themes.RowHeight56
	card60(t, x, y, w, h, themes.RadiusCard60)
	cur := cardHead60(t, "bolt", "常用快捷开关", x, y, w)
	cur = SettingRow60(t, x+pad, cur, inner, "常驻模式", "空闲时保持停驻，悬停或点击直开工作台", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, persistentOn, func() {
			a.setUnifiedPersistentEnabled60(!persistentOn)
		}).Key("aside-resident-toggle").Label("常驻模式快捷开关")
	})
	SettingRow60(t, x+pad, cur, inner, "全屏自动隐藏", "全屏观影或游戏时自动让开", false, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, hideFullscreen, func() {
			a.syncIslandNative60(&a.islandDraft)
			next := a.islandDraft
			next.hideFullscreen = !next.hideFullscreen
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60("HideIslandWhenFullscreen")
		}).Key("aside-fullscreen-toggle").Label("全屏自动隐藏快捷开关")
	})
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

// drawMaterialSwatch60 为五档灵动岛原生材质绘制直观的微型质感色卡（含胶囊轮廓与顶部微光）。
func drawMaterialSwatch60(p *ui.Painter, r ui.Rect, matKey string, dark bool) {
	rad := float32(7)
	// 背景底色模拟壁纸光影，便于衬托磨砂/玻璃/哑光质感差异
	bg := Col(0xDDE7F5)
	if dark {
		bg = Col(0x232B3A)
	}
	p.Fill(r, bg, rad)
	switch matKey {
	case "LiquidGlass":
		p.Fill(ui.Rect{X: r.X + 4, Y: r.Y + 4, W: r.W * 0.52, H: r.H - 8}, AlphaCol(0x38BDF8, 0.35), 6)
		p.Fill(ui.Rect{X: r.X + r.W*0.42, Y: r.Y + 3, W: r.W * 0.52, H: r.H - 6}, AlphaCol(0x818CF8, 0.32), 6)
	case "MonetFrost":
		p.Fill(ui.Rect{X: r.X + 3, Y: r.Y + 3, W: r.W - 6, H: r.H - 6}, AlphaCol(0x94A3B8, 0.28), 6)
	case "MonetGlass":
		p.Fill(ui.Rect{X: r.X + 3, Y: r.Y + 3, W: r.W * 0.58, H: r.H - 6}, AlphaCol(0xA78BFA, 0.40), 6)
		p.Fill(ui.Rect{X: r.X + r.W*0.38, Y: r.Y + 4, W: r.W * 0.58, H: r.H - 8}, AlphaCol(0xF472B6, 0.35), 6)
	case "ColorCard":
		p.Fill(ui.Rect{X: r.X + 2, Y: r.Y + 2, W: r.W * 0.55, H: r.H - 4}, AlphaCol(0x06B6D4, 0.48), 6)
		p.Fill(ui.Rect{X: r.X + r.W*0.38, Y: r.Y + 2, W: r.W * 0.60, H: r.H - 4}, AlphaCol(0xEC4899, 0.45), 6)
	case "SolidDark":
		p.Fill(ui.Rect{X: r.X + 2, Y: r.Y + 2, W: r.W - 4, H: r.H - 4}, AlphaCol(0x64748B, 0.22), 6)
	}
	// 中央微型灵动岛胶囊本体
	pw := min(r.W-14, float32(46))
	ph := float32(14)
	pill := ui.Rect{X: r.X + (r.W-pw)/2, Y: r.Y + (r.H-ph)/2, W: pw, H: ph}
	switch matKey {
	case "LiquidGlass":
		p.Fill(pill, AlphaCol(0x111827, 0.78), ph/2)
		p.Border(pill, AlphaCol(0xFFFFFF, 0.65), 1, ph/2)
	case "MonetFrost":
		p.Fill(pill, AlphaCol(0x1E293B, 0.72), ph/2)
		p.Border(pill, AlphaCol(0xE2E8F0, 0.42), 1, ph/2)
	case "MonetGlass":
		p.Fill(pill, AlphaCol(0x312E81, 0.74), ph/2)
		p.Border(pill, AlphaCol(0xF5D0FE, 0.48), 1, ph/2)
	case "ColorCard":
		p.Fill(pill, AlphaCol(0x0F172A, 0.72), ph/2)
		p.Fill(ui.Rect{X: pill.X + 1, Y: pill.Y + 1, W: pill.W * 0.55, H: pill.H - 2}, AlphaCol(0x38BDF8, 0.36), ph/2)
		p.Border(pill, AlphaCol(0xBAE6FD, 0.55), 1, ph/2)
	default: // SolidDark
		p.Fill(pill, Col(0x09090B), ph/2)
		p.Border(pill, AlphaCol(0xFFFFFF, 0.16), 1, ph/2)
	}
	// 胶囊内微型音符点与波形条
	p.Fill(ui.Rect{X: pill.X + 5, Y: pill.Y + 4, W: 6, H: 6}, AlphaCol(0xFFFFFF, 0.85), 3)
	p.Fill(ui.Rect{X: pill.X + 14, Y: pill.Y + 5.5, W: pw - 22, H: 3}, AlphaCol(0xFFFFFF, 0.48), 1.5)
}

func (a *App) islandAppearanceGroup20(t *tokens60, x, y, w float32) float32 {
	const pad = themes.CardPad60
	const row = themes.RowHeight44
	const gap = themes.CardGap60
	left, right := x+pad, x+w-pad
	inner := right - left
	d := &a.islandDraft

	// 卡片 1：核心开关 + 五档可视化材质画廊
	const trayPad float32 = 4
	const tileH float32 = 58
	const trayH = tileH + trayPad*2
	const matGalleryH float32 = 34 + trayH + 12
	const card1H = themes.RowHeight56 + matGalleryH
	card60(t, x, y, w, card1H, themes.RadiusCard60)
	cur := y
	islandOn := a.islandMasterEnabled()
	cur = SettingRow60(t, left, cur, inner, "显示灵动岛", "关闭后可从这里或托盘找回。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, islandOn, func() { a.command("toggleVisibility", nil) }).Label("灵动岛显示")
	})

	curMat := materialSelectedValue60(a.settings(), "IslandMaterial", "LiquidGlass")
	label60("灵动岛材质", left, cur+10, themes.TypeBodyStrong60.Size, t.text, 600, 140)
	rightLabel60("五档原生渲染材质 · 实时生效", right-220, cur+11, 220, 12, t.muted, false)
	const matGap float32 = 5
	ui.Box().Style(
		style.Position(style.Absolute), style.Left(left), style.Top(cur+34), style.Width(inner), style.Height(trayH),
		style.Radius(themes.RadiusInset60+2), style.Background(Col(t.inset)),
	).IgnoreInput(true)
	matBtnW := (inner - trayPad*2 - matGap*float32(len(materialOptions)-1)) / float32(len(materialOptions))
	for i, opt := range materialOptions {
		i, opt := i, opt
		active := opt[1] == curMat
		bx := left + trayPad + float32(i)*(matBtnW+matGap)
		by := cur + 34 + trayPad
		btn := ui.ButtonBase().Key("btn60-island-mat-"+opt[1]).Label(opt[0]).AccessSelected(active).Style(
			style.Position(style.Absolute), style.Left(bx), style.Top(by), style.Width(matBtnW), style.Height(tileH),
			style.Radius(themes.RadiusControl60), style.Cursor(style.CursorPointer),
			style.Background(style.Transparent), style.Pressed(style.Scale(0.97)), poseOnlySnappy,
		)
		if active {
			bg := Col(t.controlSelected)
			if t.dark {
				bg = activeFill60(t)
			}
			btn.Style(style.Background(bg), style.BorderWidth(1.5), style.BorderColor(Col(t.blue)))
			if !t.highContrast {
				btn.Style(style.Shadow(style.BoxShadow{Y: 1, Blur: 4, Color: AlphaCol(t.blue, 0.22)}))
			}
		} else {
			btn.Style(style.Hover(style.Background(hoverFill60(t))))
		}
		ink, weight := t.secondary, 500
		if active {
			ink, weight = t.blue, 600
		}
		btn.OnClick(wrapClick(func() {
			playSelectCue()
			for _, key := range islandMaterialKeys60 {
				a.pushNative(key, opt[1])
			}
			a.pushToast("已切换为「" + opt[0] + "」材质")
		}))
		btn.Children(func() {
			matKey := opt[1]
			ui.Box().Style(style.Position(style.Absolute), style.Left(5), style.Top(5), style.Width(matBtnW-10), style.Height(29)).IgnoreInput(true).Draw(func(p *ui.Painter, r ui.Rect) {
				drawMaterialSwatch60(p, r, matKey, t.dark)
			})
			centered60(opt[0], 0, 36, matBtnW, 19, 12, ink, weight).IgnoreInput(true)
		})
	}
	y += card1H + gap

	// 卡片 2：几何、屏幕与行为（紧凑统一分组：悬空距 + 圆角 + 全屏隐藏 + 显示器 + 双胶囊）
	const card2H = 3*row + 2*themes.RowHeight56 + 8
	card60(t, x, y, w, card2H, themes.RadiusCard60)
	cur = y + 4
	rangeRow := func(title string, value, lo, hi float64, commit func(float64)) {
		const numberW float32 = 60
		trackW := min(float32(310), inner-144-numberW)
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
	rangeRow("展开卡片圆角", d.cornerRadius, 8, 48, func(value float64) {
		next := a.islandDraft
		next.cornerRadius = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60("MotionRadius")
	})
	cur = SettingRow60(t, left, cur, inner, "全屏应用自动隐藏", "退出全屏后自动恢复显示。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, d.hideFullscreen, func() {
			a.syncIslandNative60(&a.islandDraft)
			next := a.islandDraft
			next.hideFullscreen = !next.hideFullscreen
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60("HideIslandWhenFullscreen")
		}).Label("全屏应用自动隐藏")
	})
	label60("显示所在屏幕", left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-240)
	a.islandDisplayPicker(right-216, cur+(row-30)/2, 216, 30)
	cur += row
	rule60(t, left, cur, inner)
	SettingRow60(t, left, cur, inner, "多任务双胶囊显示", "听歌时，将运行中的番茄钟单独显示。", false, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, d.dualSatellite, func() {
			next := a.islandDraft
			next.dualSatellite = !next.dualSatellite
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label("多任务双胶囊显示")
	})
	return y + card2H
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
