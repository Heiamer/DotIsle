package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"
	"strings"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

const islandAsideMin60 float32 = 900

// islandAsideW60 is the width of the pinned preview. The layout editor brings
// its own preview, and narrow windows stack it above the settings.
func (a *App) islandAsideW60(w float32) float32 {
	if w < islandAsideMin60 || a.islandBaseTab == 4 || a.islandBaseTab == islandMotionStage60 {
		return 0
	}
	return min(float32(420), w*.36) + 20
}

// islandAside60 stays put while the settings scroll, so every change is seen.
func (a *App) islandAside60(t *tokens60, x, y, w float32) {
	a.ensureIslandDraft60()
	const stageH float32 = 252
	a.islandPreviewCard60(t, x, y, w, stageH)
	a.islandGuide20(t, x, y+stageH+themes.CardGap60, w)
}

// island20Page is the settings column, with the preview above it when there is
// no room beside it.
func (a *App) island20Page(x, y, w float32) float32 {
	a.ensureIslandDraft60()
	t := theme60(&a.Palette)
	right := float32(20)
	if a.islandAsideShown {
		right = themes.CardGap60
	}
	x, y, w = x+20, y+10, w-20-right
	if !a.islandAsideShown && a.islandBaseTab != 4 && a.islandBaseTab != islandMotionStage60 {
		const stageH float32 = 190
		a.islandPreviewCard60(&t, x, y, w, stageH)
		y = a.islandGuide20(&t, x, y+stageH+themes.SpaceSM60, w) + themes.SpaceSM60
	}
	return a.islandGroups60(&t, x, y, w)
}

func (a *App) islandPresets20(t *tokens60, x, y, w float32) float32 {
	y = SectionHeader60(t, tr(i18n.KeyUiIsland20E8bd778c), tr(i18n.KeyUiIsland208dcf689a), x, y, w)
	presets := [...]struct {
		key, title, badge, desc string
	}{
		{"music", tr(i18n.KeyUiIsland20D0e9c394), tr(i18n.KeyUiIsland2062b46f24), tr(i18n.KeyUiIsland20Cafb3138)},
		{"productivity", tr(i18n.KeyUiIsland207bb12354), tr(i18n.KeyUiIsland20743d047b), tr(i18n.KeyUiIsland202df5eef3)},
		{"gaming", tr(i18n.KeyUiIsland20590f9730), tr(i18n.KeyUiIsland203613f20a), tr(i18n.KeyUiIsland20F374c07a)},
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
	btn := ui.ButtonBase().Key("island-preset-"+key).Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(themes.RadiusCard60), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiIsland20250daf06) + title)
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
			tag = tr(i18n.KeyUiIsland20E6aa2cbd)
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
		a.pushToast(tr(i18n.KeyUiIsland20Cdc04330))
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
		a.pushToast(tr(i18n.KeyUiIsland20241124e9))
	case "gaming":
		d.sizeMode = "mini"
		d.dualSatellite = false
		d.hideFullscreen = true
		d.dirty = true
		a.islandDraft = d
		a.applyIsland60()
		a.pushToast(tr(i18n.KeyUiIsland20121393f8))
	}
}

// islandGuide20 pairs the connection state with the three gestures worth knowing.
func (a *App) islandGuide20(t *tokens60, x, y, w float32) float32 {
	status, hint, tone := tr(i18n.KeyUiCoui205496f3e8), tr(i18n.KeyUiIsland20A72bf5b8), themes.ToneWarning
	if a.Connected {
		status, hint, tone = tr(i18n.KeyUiExtensions2065fe35c4), tr(i18n.KeyUiIsland20448c524d), themes.ToneSuccess
	}
	steps := [...][3]string{
		{"target", tr(i18n.KeyUiIsland20255f991b), tr(i18n.KeyUiIsland200fec6cb5)},
		{"layers", tr(i18n.KeyUiIsland206638a54f), tr(i18n.KeyUiIsland20698d4e7c)},
		{"open_with", tr(i18n.KeyUiIsland209180dabd), tr(i18n.KeyUiIsland20Ebde78ce)},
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
		Button60(t, tr(i18n.KeyUiCoui20F856d672), right-102, y+8, 102, 30, tr(i18n.KeyUiCoui20F856d672), "play_arrow", ButtonKindSecondary, true, func() {
			a.startGestureTutorial()
			a.Refresh()
		})
		right -= 108
	}
	guide := boolText(a.guideCollapsed60, tr(i18n.KeyUiIsland20A501feac), tr(i18n.KeyUiIsland2075726251))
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
		weatherVal = tr(i18n.KeyUiIsland20505caf0f)
	} else if weatherVal == "" {
		weatherVal = city
	}
	r0 := ui.ButtonBase().Key("status20-weather").Style(
		style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(rowH),
		style.Radius(themes.RadiusCard60),
		style.Hover(style.Background(AlphaCol(t.spec.BgRowHover.RGB, t.spec.BgRowHover.Alpha))),
		style.Cursor(style.CursorPointer),
	).Label(tr(i18n.KeyUiIsland20415b8fb6))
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
		label60(tr(i18n.KeyUiIsland201a654b56), 68, 12, 15, t.text, 500, 200).IgnoreInput(true)
		label60(tr(i18n.KeyUiIsland20142455b8), 68, 35, 12, t.secondary, 400, w-300).Style(style.Overflow(style.Clip)).IgnoreInput(true)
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
	sysVal := fmt.Sprintf(tr(i18n.KeyUiIsland20B74e3327), cpu, mem)
	if hasBat && batPct >= 0 {
		sysVal += fmt.Sprintf(tr(i18n.KeyUiIsland201a174c7b), batPct)
	}
	// TODO(mygo 1.0): .Background(AlphaCol(t.green, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y1+13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.green, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("bolt", 9, 9, 18, t.green)
	})
	label60(tr(i18n.KeyUiIsland201fdab862), x+68, y1+12, 15, t.text, 500, 220)
	label60(tr(i18n.KeyUiIsland203210385b), x+68, y1+35, 12, t.secondary, 400, w-320).Style(style.Overflow(style.Clip))
	rightLabel60(sysVal, x+w-260, y1+21, 240, 13, t.secondary, false)

	// 行 3：高频设置快捷直达（解决 Issue #30 找不到各项设置藏在哪的问题）
	y2 := y + rowH*2
	rule60(t, x+68, y2, w-88)
	// TODO(mygo 1.0): .Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha())) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(style.Position(style.Absolute), style.Left(x+20), style.Top(y2+13), style.Width(36), style.Height(36), style.Radius(12), style.Background(AlphaCol(t.blue, t.spec.SemIconBgAlpha()))).IgnoreInput(true).Children(func() {
		icon60("settings", 9, 9, 18, t.blue)
	})
	label60(tr(i18n.KeyUiIsland20Eaaf04bf), x+68, y2+12, 15, t.text, 500, 180)
	label60(tr(i18n.KeyUiIsland208097b975), x+68, y2+35, 12, t.secondary, 400, w-400).Style(style.Overflow(style.Clip))
	Button60(t, tr(i18n.KeyUiIsland2041cc1d7f), x+w-316, y2+14, 92, 34, tr(i18n.KeyUiIsland2083f24dc0), "", 1, true, func() {
		a.openSettings(132)
	})
	Button60(t, tr(i18n.KeyUiIsland204149301d), x+w-216, y2+14, 92, 34, tr(i18n.KeyUiIsland201613e49e), "", 1, true, func() {
		a.openSettings(2)
	})
	Button60(t, tr(i18n.KeyUiIsland20F23112b6), x+w-116, y2+14, 96, 34, tr(i18n.KeyUiIsland20E83881b5), "", 1, true, func() {
		a.openUnifiedIslandSetting(129)
	})

	return y + cardH
}

func (a *App) islandAppearanceGroup20(t *tokens60, x, y, w float32) float32 {
	const pad = themes.CardPad60
	const row = themes.RowHeight44
	const inset = themes.SpaceXS60
	// 基础外观卡保持清爽聚焦：形态 + 5 档统一材质 + 悬空距 + 全屏隐藏 + 显示器 + 圆角 + 双胶囊；其余字体/尺寸等均归入「高级设置」二级菜单
	const matRowH float32 = 82
	const h = 4*row + matRowH + 2*themes.RowHeight56 + 2*inset
	card60(t, x, y, w, h, themes.RadiusCard60)
	left, right := x+pad, x+w-pad
	inner := right - left
	cur := y + inset
	d := &a.islandDraft
	mode := 0
	if d.sizeMode == "mini" {
		mode = 1
	}
	// The segmented picker and display menu exceed SettingRow60's trailing slot.
	wideRow := func(title string, control func(float32)) {
		label60(title, left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-280)
		control(cur + (row-30)/2)
		cur += row
		rule60(t, left, cur, inner)
	}
	wideRow(tr(i18n.KeyUiIsland20512521f4), func(top float32) {
		segmented60(t, []string{tr(i18n.KeyUiIsland203963600b), tr(i18n.KeyUiIsland2032af51e4)}, right-216, top, 216, 30, mode, func(i int) {
			next := a.islandDraft
			if i == 1 {
				next.sizeMode = "mini"
			} else {
				next.sizeMode = "classic"
			}
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		})
	})
	// 4 档灵动岛原生材质：曜光流体 / 冰雾毛玻璃 / 流彩渐变 / 曜黑哑光
	curMat := materialSelectedValue60(a.settings(), "IslandMaterial", "SolidDark")
	label60(tr(i18n.KeyUiIsland20A4c7f42a), left, cur+11, themes.TypeBodyStrong60.Size, t.text, 500, 140)
	rightLabel60(tr(i18n.KeyUiIsland20196fdec0), right-210, cur+12, 210, 11.5, t.muted, false)
	const matGap float32 = 8
	matBtnW := (inner - matGap*float32(len(materialOptions)-1)) / float32(len(materialOptions))
	for i, opt := range materialOptions {
		i, opt := i, opt
		active := opt[1] == curMat
		kind := ButtonKindInset
		if active {
			kind = ButtonKindPrimary
		}
		Button60(t, "island-mat-"+opt[1], left+float32(i)*(matBtnW+matGap), cur+40, matBtnW, 32, opt[0], "", kind, true, func() {
			for _, key := range islandMaterialKeys60 {
				a.pushNative(key, opt[1])
			}
			a.pushToast(tr(i18n.KeyUiIsland2069ea789f) + opt[0] + tr(i18n.KeyUiIsland2041ebb23e))
		}).AccessSelected(active)
	}
	cur += matRowH
	rule60(t, left, cur, inner)
	rangeRow := func(title, key string, value, lo, hi float64, commit func(float64)) {
		const numberW float32 = 66
		trackW := min(float32(320), inner-144-numberW)
		label60(title, left, cur+(row-themes.TypeBodyStrong60.LineHeight)/2, themes.TypeBodyStrong60.Size, t.text, 500, inner-trackW-numberW-12)
		slider60(t, key, right-numberW-trackW, cur+(row-24)/2, trackW, 24, value, lo, hi, commit)
		rightLabel60(fmt.Sprintf("%.0f px", value), right-numberW, cur+(row-18)/2, numberW, 13, t.secondary, false)
		cur += row
		rule60(t, left, cur, inner)
	}
	rangeRow(tr(i18n.KeyUiIsland200b09919d), "island-top-gap", d.topGap, 0, 24, func(value float64) {
		next := a.islandDraft
		next.topGap = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	cur = SettingRow60(t, left, cur, inner, tr(i18n.KeyUiIsland2060317a33), tr(i18n.KeyUiIsland205246cfb7), true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, d.hideFullscreen, func() {
			next := a.islandDraft
			next.hideFullscreen = !next.hideFullscreen
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label(tr(i18n.KeyUiIsland2060317a33))
	})
	wideRow(tr(i18n.KeyUiIsland20Ca84ded4), func(top float32) { a.islandDisplayPicker(right-216, top, 216, 30) })
	rangeRow(tr(i18n.KeyUiIsland20Ac34aa8d), "island-corner", d.cornerRadius, 8, 48, func(value float64) {
		next := a.islandDraft
		next.cornerRadius = math.Round(value)
		next.dirty = true
		a.islandDraft = next
		a.applyIsland60()
	})
	SettingRow60(t, left, cur, inner, tr(i18n.KeyUiIsland209bdcca01), tr(i18n.KeyUiIsland2017cb5171), false, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, d.dualSatellite, func() {
			next := a.islandDraft
			next.dualSatellite = !next.dualSatellite
			next.dirty = true
			a.islandDraft = next
			a.applyIsland60()
		}).Label(tr(i18n.KeyUiIsland209bdcca01))
	})
	return y + h
}

// islandModulesGroup20 渲染「上岛模块与拖拽排序」（全部即时生效）。
func (a *App) islandModulesGroup20(t *tokens60, x, y, w float32) float32 {
	const headerH = themes.RowHeight44
	const rowH = themes.RowHeight56 + themes.Grid60
	cardH := headerH + float32(len(a.islandDraft.order))*rowH + themes.SpaceSM60
	card60(t, x, y, w, cardH, themes.RadiusCard60)
	heading60(tr(i18n.KeyUiIsland20E4ddf169), x+themes.CardPad60, y+13, themes.TypeSectionTitle60.Size, t.text, 160)
	rightLabel60(tr(i18n.KeyUiIsland20F0cee535), x+w-themes.CardPad60-100, y+15, 100, themes.TypeCaption60.Size, t.secondary, false)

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
	for i, key := range a.islandDraft.order {
		idx := i
		modKey := key
		label := islandModuleLabels60[key]
		cursor := y + headerH + float32(i)*rowH
		if i > 0 {
			rule60(t, x+96, cursor, w-118)
		}
		if drag.key != "" && drag.target == i {
			ui.Box().Style(style.Position(style.Absolute), style.Left(x+12), style.Top(cursor+4), style.Width(w-24), style.Height(rowH-8), style.Radius(10), style.Background(Col(t.rowActive))).IgnoreInput(true)
		}

		handle := ui.ButtonBase().Key("island-module-handle-"+key).Style(style.Position(style.Absolute), style.Left(x+14), style.Top(cursor+(rowH-36)/2), style.Width(28), style.Height(36), style.Radius(8), style.Cursor(style.CursorGrab)).Label(tr(i18n.KeyUiIsland2087c702fd) + label[0] + tr(i18n.KeyUiIsland2020ee03ce))
		var startY float32
		handle.OnPointer(func(ev ui.PointerEvent) {
			switch ev.Kind {
			case ui.PointerPress:
				if ev.Button != 0 {
					return
				}
				*drag = islandModuleDrag60{key: modKey, target: idx}
				startY = ev.Window.Y
			case ui.PointerMove:
				if drag.key != modKey {
					return
				}
				drag.dy = ev.Window.Y - startY
				nextTarget := min(len(a.islandDraft.order)-1, max(0, idx+int(math.Round(float64(drag.dy/rowH)))))
				if nextTarget != drag.target {
					drag.target = nextTarget
				}
			case ui.PointerRelease:
				if drag.key == modKey {
					a.moveIslandModule60(idx, drag.target)
					*drag = islandModuleDrag60{}
					a.applyIsland60()
					a.requestRebuild()
				}
			case ui.PointerCancel:
				if drag.key == modKey {
					*drag = islandModuleDrag60{}
					a.requestRebuild()
				}
			}
		})
		dotColor := t.muted
		if drag.key == key {
			handle.Style(style.Background(Col(t.rowActive)), style.Cursor(style.CursorGrabbing))
			dotColor = t.blue
		} else {
			handle.Style(style.Hover(style.Background(Col(t.rowActive))))
		}
		handle.Children(func() {
			for col := 0; col < 2; col++ {
				for row := 0; row < 3; row++ {
					ui.Box().Style(style.Position(style.Absolute), style.Left(10+float32(col)*5), style.Top(10+float32(row)*6.5), style.Width(2.5), style.Height(2.5), style.Radius(1.25), style.Background(Col(dotColor))).IgnoreInput(true)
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
			chip60(t, tr(i18n.KeyUiIsland20C1810cf9), x+w-themes.CardPad60-66, cursor+(rowH-22)/2, 66, 22, t.secondary, false)
		}
	}
	return y + cardH
}
