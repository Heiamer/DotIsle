package ui

import (
	"dotisle/settings/i18n"
	"strconv"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

func persistentModeDesc(mode string) string {
	if mode == "active_only" {
		return tr(i18n.KeyUiPersistentCard604f172f9b)
	}
	return tr(i18n.KeyUiPersistentCard60997eea7c)
}

func persistentLayoutDesc(layoutStyle string) string {
	if layoutStyle == "compact_pager" {
		return tr(i18n.KeyUiPersistentCard60D173d41d)
	}
	return tr(i18n.KeyUiPersistentCard60B2560413)
}

func persistentTriggerDesc(expandTrigger string) string {
	if expandTrigger == "click" {
		return tr(i18n.KeyUiPersistentCard60B48c910c)
	}
	return tr(i18n.KeyUiPersistentCard605c1f4ffc)
}

// persistentSample60 返回预览里每项内容显示的示例文字，帮助用户一眼看懂小条长什么样。
func persistentSample60(id string) string {
	switch id {
	case "clock":
		return "14:30"
	case "cpu":
		return "CPU 23%"
	case "gpu":
		return tr(i18n.KeyUiPersistentCard60B9286114)
	case "memory":
		return tr(i18n.KeyUiPersistentCard606a9910e5)
	case "network":
		return tr(i18n.KeyUiPersistentCard60665c6689)
	case "disk":
		return tr(i18n.KeyUiPersistentCard60A8e908eb)
	case "battery":
		return tr(i18n.KeyUiPersistentCard60Ad18e5ae)
	case "devices":
		return tr(i18n.KeyUiPersistentCard60B7f8dea1)
	case "ai_quota":
		return tr(i18n.KeyUiPersistentCard609538654d)
	case "todo":
		return tr(i18n.KeyUiPersistentCard60C5cc8da5)
	case "weather":
		return tr(i18n.KeyUiPersistentCard6001327b9d)
	case "system_load":
		return tr(i18n.KeyUiPersistentCard606429a065)
	}
	return id
}

func persistentEnabled60(widgets []any) []string {
	var ids []string
	for _, raw := range widgets {
		item, ok := raw.(map[string]any)
		if !ok || !persistentBool(item, "enabled", false) {
			continue
		}
		if id := persistentStr(item, "id", ""); id != "" {
			ids = append(ids, id)
		}
	}
	return ids
}

// persistentSwitchRow60 是一整行都能点的大开关，比小拨钮更好点、更好懂。
func persistentSwitchRow60(t *tokens60, key, title string, x, y, w, h float32, on bool, onClick func()) {
	// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	btn := ui.ButtonBase().Key(key).Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Radius(12), s.Background(Col(t.inset)), s.Cursor(s.CursorPointer)).Label(title)
	if t.highContrast {
		// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
		btn.Style(s.BorderWidth(1), s.BorderColor(Col(t.border)))
	}
	btn.Style(s.Hover(s.Background(Col(mix(t.inset, t.text, .04)))))
	if onClick != nil {
		btn.OnClick(onClick)
	}
	btn.Children(func() {
		ui.Box().Style(s.Position(s.Absolute), s.Left(16), s.Top(0), s.Width(w-90), s.Height(h), s.Justify(s.Center), s.Align(s.Start)).IgnoreInput(true).Children(func() {
			// TODO(mygo 1.0): .TextColor(Col(t.text)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.TextColor(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Text(title).Style(s.Font(textFamily60(title)), s.FontSize(14), s.FixedLineHeight(19), s.TextColor(Col(t.text)), s.FontWeight(500), s.SingleLine(true))
		})
		track := t.switchOff
		if on {
			track = t.blue
		}
		// TODO(mygo 1.0): .Background(Col(track)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		trackBox := ui.Box().Style(s.Position(s.Absolute), s.Left(w-56), s.Top((h-24)/2), s.Width(40), s.Height(24), s.Radius(12), s.Background(Col(track))).IgnoreInput(true)
		if t.highContrast {
			// TODO(mygo 1.0): .Border is an attribute now: put s.BorderWidth(…), s.BorderColor(…) in the element's Style, given a signal or a function of the state
			trackBox.Style(s.BorderWidth(1), s.BorderColor(Col(t.border)))
		}
		knobX := float32(2)
		if on {
			knobX = 18
		}
		knob := ui.Box().Style(s.Position(s.Absolute), s.Left(w-56+knobX), s.Top((h-24)/2+2), s.Width(20), s.Height(20), s.Radius(10), s.Background(Col(toggleThumbColor60(t, on)))).IgnoreInput(true)
		if !t.highContrast {
			// TODO(mygo 1.0): .Shadow is an attribute now: put s.Shadow(s.BoxShadow{X, Y, Blur, Spread, Color}) in the element's Style, given a signal or a function of the state; an element's shadows, outer and inset, are one s.Shadow(first, more…), in their order
			knob.Style(s.Shadow(s.BoxShadow{X: 0, Y: 1, Blur: 2, Spread: 0, Color: AlphaCol(0x000000, .20)}))
		}
	})
}

// previewTextWidth60 给示例文字留一点余量，避免单行文本被省略号截断。
func previewTextWidth60(text string) float32 {
	return textWidth60(text, 13) + 14
}

func previewText60(text string, x, y, w, h float32, rgb uint32, weight int) {
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Justify(s.Center), s.Align(s.Center)).IgnoreInput(true).Children(func() {
		ui.Text(text).Style(s.Font(textFamily60(text)), s.FontFeatures("tnum"), s.FontSize(13), s.FixedLineHeight(17), s.TextColor(Col(rgb)), s.FontWeight(s.Weight(weight)), s.SingleLine(true))
	})
}

// persistentStripPreview60 画出小条在屏幕上的样子（示例数据），改选项时立即变化。
func persistentStripPreview60(t *tokens60, x, y, w float32, layoutStyle string, widgets []any, mode string) {
	const pillH float32 = 54
	const darkBg uint32 = 0x1B1F25
	const darkInk uint32 = 0xFFFFFF
	const accent uint32 = 0x6CB8FF

	if mode == "active_only" {
		const pillW float32 = 260
		px := x + (w-pillW)/2
		// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.control)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(px), s.Top(y), s.Width(pillW), s.Height(pillH), s.Radius(21), s.Background(Col(t.control))).IgnoreInput(true)
		previewText60(tr(i18n.KeyUiPersistentCard60Afc9f274), px, y, pillW, pillH, t.secondary, 400)
		return
	}

	enabled := persistentEnabled60(widgets)
	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if len(enabled) == 0 {
		const pillW float32 = 280
		px := x + (w-pillW)/2
		// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(px), s.Top(y), s.Width(pillW), s.Height(pillH), s.Radius(21), s.Background(Col(darkBg)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, .12))).IgnoreInput(true)
		previewText60(tr(i18n.KeyUiPersistentCard60Efb40022), px, y, pillW, pillH, 0xB8C0CC, 400)
		return
	}

	if layoutStyle == "compact_pager" {
		const pillW float32 = 260
		px := x + (w-pillW)/2
		// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(px), s.Top(y), s.Width(pillW), s.Height(pillH), s.Radius(21), s.Background(Col(darkBg)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, .12))).IgnoreInput(true)
		id := enabled[0]
		text := persistentSample60(id)
		tw := previewTextWidth60(text)
		startX := px + (pillW-tw)/2
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if persistentWidgetHasDetail(id) {
			// TODO(mygo 1.0): .Left(startX - 5) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(startX-5), s.Top(y+24), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(accent))).IgnoreInput(true)
		}
		previewText60(text, startX, y-2, tw, pillH, darkInk, 500)
		dots := len(enabled)
		if dots > 8 {
			dots = 8
		}
		// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
		if dots > 1 {
			const dotSize float32 = 4
			const gap float32 = 6
			total := float32(dots)*dotSize + float32(dots-1)*gap
			dx := px + (pillW-total)/2
			for i := 0; i < dots; i++ {
				col := AlphaCol(0xFFFFFF, .35)
				if i == 0 {
					col = Col(accent)
				}
				// TODO(mygo 1.0): .Left(dx + float32(i)*(dotSize+gap)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
				ui.Box().Style(s.Position(s.Absolute), s.Left(dx+float32(i)*(dotSize+gap)), s.Top(y+44), s.Width(dotSize), s.Height(dotSize), s.Radius(dotSize/2), s.Background(col)).IgnoreInput(true)
			}
		}
		return
	}

	// 全部放在一排：放不下时用 +N 表示。
	type chip struct {
		text   string
		detail bool
		textW  float32
		w      float32
	}
	const padX float32 = 18
	const gap float32 = 16
	var chips []chip
	used := float32(0)
	remaining := 0
	avail := int(w) - int(padX*2)
	for i, id := range enabled {
		text := persistentSample60(id)
		textW := previewTextWidth60(text)
		detail := persistentWidgetHasDetail(id)
		cw := textW
		if detail {
			cw += 11
		}
		need := int(cw)
		if len(chips) > 0 {
			need += int(gap)
		}
		reserve := 0
		if i+1 < len(enabled) {
			more := "+" + strconv.Itoa(len(enabled)-i-1)
			reserve = int(previewTextWidth60(more)+gap) + 1
		}
		if int(used)+need+reserve > avail {
			remaining = len(enabled) - i
			break
		}
		chips = append(chips, chip{text, detail, textW, cw})
		used += cw
		if len(chips) > 1 {
			used += gap
		}
	}
	if len(chips) == 0 {
		id := enabled[0]
		text := persistentSample60(id)
		textW := previewTextWidth60(text)
		detail := persistentWidgetHasDetail(id)
		cw := textW
		if detail {
			cw += 11
		}
		chips = append(chips, chip{text, detail, textW, cw})
		used += cw
		remaining = len(enabled) - 1
	}
	if remaining > 0 {
		more := "+" + strconv.Itoa(remaining)
		mw := previewTextWidth60(more)
		chips = append(chips, chip{more, false, mw, mw})
		used += mw + gap
	}
	total := used + padX*2
	pillW := total
	if pillW > w {
		pillW = w
	}
	px := x + (w-pillW)/2
	// TODO(mygo 1.0): .Left(px) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	// TODO(mygo 1.0): .Width(pillW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
	ui.Box().Style(s.Position(s.Absolute), s.Left(px), s.Top(y), s.Width(pillW), s.Height(pillH), s.Radius(21), s.Background(Col(darkBg)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, .12))).IgnoreInput(true)
	cx := px + padX
	for i, ch := range chips {
		if i > 0 {
			cx += gap
			// TODO(mygo 1.0): .Left(cx - gap/2) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(cx-gap/2), s.Top(y+16), s.Width(1), s.Height(22), s.Background(AlphaCol(0xFFFFFF, .18))).IgnoreInput(true)
		}
		tx := cx
		if ch.detail {
			// TODO(mygo 1.0): .Left(tx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			ui.Box().Style(s.Position(s.Absolute), s.Left(tx), s.Top(y+24), s.Width(6), s.Height(6), s.Radius(3), s.Background(Col(accent))).IgnoreInput(true)
			tx += 11
		}
		previewText60(ch.text, tx, y, ch.textW, pillH, darkInk, 500)
		cx += ch.w
	}
}

func persistent60CardHeight(mode string, widgetCount int) float32 {
	h := float32(18 + 24 + 22) // 顶边距 + 标题 + 副标题
	h += 56 + 14               // 总开关
	h += 54 + 6 + 16 + 16      // 小条预览 + 说明
	if mode != "active_only" {
		h += 22 + 22 + float32(widgetCount)*52 + 8 + 10 + 16 + 16 // 显示什么 + 排序说明 + 列表 + 提示
		h += 22 + 36 + 8 + 16 + 16                                // 怎么显示
		h += 22 + 36 + 8 + 16 + 16                                // 怎么打开待办和 AI 额度
	}
	h += 18 // 底边距
	return h
}

// islandPersistent60 把「屏幕小条」直接放在「灵动岛」页，用直白的大白话和实时预览，
// 不暴露交互模式：待办提醒 / AI 额度固定点一下打开，其余内容只显示且不挡鼠标。
func (a *App) islandPersistent60(t *tokens60, x, y, w float32) float32 {
	cfg := a.persistentConfigSnapshot()
	mode := persistentStr(cfg, "mode", "always_on")
	layoutStyle := persistentStr(cfg, "layout_style", "inline_strip")
	expandTrigger := persistentStr(cfg, "expand_trigger", "hover")
	widgets, _ := cfg["widgets"].([]any)
	cardH := persistent60CardHeight(mode, len(widgets))
	card60(t, x, y, w, cardH, themes.RadiusCard60)

	const pad float32 = 22
	innerW := w - pad*2
	ix := x + pad
	iy := y + 18
	heading60(tr(i18n.KeyUiPersistentCard6f3bbaca), ix, iy, 15, t.text, innerW-120)
	Button60(t, tr(i18n.KeyUiPersistentCard60F1dfd3d6), x+w-pad-84, iy-4, 84, 26, tr(i18n.KeyUiPersistentCard60F1dfd3d6), "", 2, true, func() {
		a.openSettingsSearchMatch(130)
	})
	iy += 24
	label60(tr(i18n.KeyUiPersistentCard60Ba18db5f), ix, iy, 12, t.secondary, 400, innerW)
	iy += 22

	// 1. 一个总开关
	on := mode != "active_only"
	persistentSwitchRow60(t, "pm-show", tr(i18n.KeyUiPersistentCard60A77d04ce), ix, iy, innerW, 56, on, func() {
		if on {
			cfg["mode"] = "active_only"
		} else {
			cfg["mode"] = "always_on"
		}
		a.commitPersistentConfig(cfg)
	})
	iy += 56 + 14

	// 2. 实时预览
	persistentStripPreview60(t, ix, iy, innerW, layoutStyle, widgets, mode)
	iy += 54 + 6
	enabled := persistentEnabled60(widgets)
	hasDetail := false
	for _, id := range enabled {
		if persistentWidgetHasDetail(id) {
			hasDetail = true
		}
	}
	caption := tr(i18n.KeyUiPersistentCard6081b270de)
	if !on {
		caption = tr(i18n.KeyUiPersistentCard60974c0663)
	} else if len(enabled) == 0 {
		caption = tr(i18n.KeyUiPersistentCard60980cf5dc)
	} else if layoutStyle == "compact_pager" {
		caption = tr(i18n.KeyUiPersistentCard608a61223d)
		if hasDetail {
			caption = tr(i18n.KeyUiPersistentCard609119f9c6)
		}
	} else if hasDetail {
		caption = tr(i18n.KeyUiPersistentCard600ca2d420)
	}
	label60(caption, ix, iy, 12, t.secondary, 400, innerW)
	iy += 16 + 16

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if on {
		// 3. 显示什么？
		label60(tr(i18n.KeyUiPersistentCard34159f77), ix, iy, 13, t.text, 500, innerW)
		iy += 22
		label60(tr(i18n.KeyUiPersistentCard600c532f3e), ix, iy, 12, t.secondary, 400, innerW)
		iy += 16 + 6
		slotH := float32(len(widgets))*52 + 8
		// TODO(mygo 1.0): .Height(slotH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Background(Col(t.inset)) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(s.Position(s.Absolute), s.Left(ix), s.Top(iy), s.Width(innerW), s.Height(slotH), s.Radius(10), s.Background(Col(t.inset))).IgnoreInput(true)
		// 遍历副本，避免同帧内点击上移/下移交换 widgets 时重复渲染同一个 key。
		ordered := append([]any(nil), widgets...)
		for idx, raw := range ordered {
			idx := idx
			item, ok := raw.(map[string]any)
			if !ok {
				continue
			}
			wid := persistentStr(item, "id", "")
			en := persistentBool(item, "enabled", false)
			ry := iy + 4 + float32(idx)*52
			if idx > 0 {
				rule60(t, ix+12, ry, innerW-24)
			}
			label60(persistentWidgetLabel(wid), ix+12, ry+8, 13, t.text, 500, innerW-132)
			label60(persistentWidgetDesc(wid), ix+12, ry+27, 12, t.secondary, 400, innerW-132)

			// 上移 / 下移排序
			Button60(t, tr(i18n.KeyUiPersistentCard608a0c8397)+wid, ix+innerW-112, ry+14, 24, 24, "↑", "", 3, idx > 0, func() {
				if idx > 0 {
					widgets[idx-1], widgets[idx] = widgets[idx], widgets[idx-1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
				}
			}).Label(tr(i18n.KeyUiPersistentCard2bad1d6f) + persistentWidgetLabel(wid))
			Button60(t, tr(i18n.KeyUiPersistentCard6005c46fa3)+wid, ix+innerW-86, ry+14, 24, 24, "↓", "", 3, idx < len(widgets)-1, func() {
				if idx < len(widgets)-1 {
					widgets[idx+1], widgets[idx] = widgets[idx], widgets[idx+1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
				}
			}).Label(tr(i18n.KeyUiPersistentCardE821c7b1) + persistentWidgetLabel(wid))

			toggle60(t, ix+innerW-52, ry+14, en, func() {
				item["enabled"] = !en
				if layoutStyle == "compact_pager" {
					cfg["idle_content"] = "widget_pager"
				}
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			}).Label(tr(i18n.KeyUiPersistentCard5d908bf5) + persistentWidgetLabel(wid))
		}
		iy += slotH + 10

		hint := tr(i18n.KeyUiPersistentCardE8ccdf5c)
		if layoutStyle == "compact_pager" {
			hint = tr(i18n.KeyUiPersistentCard531374a9)
		}
		label60(hint, ix, iy, 12, t.secondary, 400, innerW)
		iy += 16 + 16

		// 4. 小条怎么显示？
		label60(tr(i18n.KeyUiPersistentCard769f1278), ix, iy, 13, t.text, 500, innerW)
		iy += 22
		layouts := []string{"inline_strip", "compact_pager"}
		layoutIdx := 0
		if layoutStyle == "compact_pager" {
			layoutIdx = 1
		}
		segmented60(t, []string{tr(i18n.KeyUiPersistentCard57f81791), tr(i18n.KeyUiPersistentCardD2238449)}, ix, iy, innerW, 36, layoutIdx, func(i int) {
			cfg["layout_style"] = layouts[i]
			if layouts[i] == "compact_pager" {
				cfg["idle_content"] = "widget_pager"
			}
			persistentNormalizeWidgetModes(cfg)
			a.commitPersistentConfig(cfg)
		})
		iy += 36
		label60(persistentLayoutDesc(layoutStyle), ix, iy+8, 12, t.secondary, 400, innerW)
		iy += 8 + 16 + 16

		// 5. 怎么打开待办和 AI 额度？
		label60(tr(i18n.KeyUiPersistentCard91cdae7f), ix, iy, 13, t.text, 500, innerW)
		iy += 22
		triggerIdx := 0
		if expandTrigger == "click" {
			triggerIdx = 1
		}
		segmented60(t, []string{tr(i18n.KeyUiPersistentCard5dc32652), tr(i18n.KeyUiPersistentCard1b3ef47f)}, ix, iy, innerW, 36, triggerIdx, func(i int) {
			if i == 0 {
				cfg["expand_trigger"] = "hover"
			} else {
				cfg["expand_trigger"] = "click"
			}
			a.commitPersistentConfig(cfg)
		})
		iy += 36
		label60(persistentTriggerDesc(expandTrigger), ix, iy+8, 12, t.secondary, 400, innerW)
		iy += 8 + 16 + 16
	}
	return y + cardH
}
