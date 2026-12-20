package ui

import (
	"strconv"

	"dotisle/settings/themes"
	"github.com/egoist/mygo/ui"
)

func persistentModeDesc(mode string) string {
	if mode == "active_only" {
		return "不显示小条，其他功能照常使用。"
	}
	return "小条会一直留在屏幕上。"
}

func persistentLayoutDesc(layoutStyle string) string {
	if layoutStyle == "compact_pager" {
		return "一次只显示一个，滚动鼠标滚轮可以换下一个。"
	}
	return "选中的内容排成一排，一眼都能看到。"
}

func persistentTriggerDesc(expandTrigger string) string {
	if expandTrigger == "click" {
		return "点一下「待办提醒」或「AI 额度」，才会打开。"
	}
	return "鼠标停在「待办提醒」或「AI 额度」上，就会自动打开。"
}

// persistentSample60 返回预览里每项内容显示的示例文字，帮助用户一眼看懂小条长什么样。
func persistentSample60(id string) string {
	switch id {
	case "clock":
		return "14:30"
	case "cpu":
		return "CPU 23%"
	case "gpu":
		return "显卡 18%"
	case "memory":
		return "内存 48%"
	case "network":
		return "网速 1.2 MB/s"
	case "disk":
		return "磁盘 0 MB/s"
	case "battery":
		return "电量 86%"
	case "devices":
		return "耳机 72%"
	case "ai_quota":
		return "AI 额度 80%"
	case "todo":
		return "待办 3 件"
	case "notifications":
		return "通知 3"
	case "weather":
		return "晴 22°C"
	case "system_load":
		return "CPU 23% · 内存 48%"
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

// persistentSwitchRow60 是一整行都能点的 ColorOS 17 开关行，集成 CouiPressMotion 与 44×24px 1.3x 弹簧开关。
func persistentSwitchRow60(c *ui.Context, t *tokens60, key, title string, x, y, w, h float32, on bool, onClick func()) {
	const (
		switchW float32 = 44
		switchH float32 = 24
		knobD   float32 = 20
		pad     float32 = 2
	)
	btn := ui.ButtonBase(c.Key(key)).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(14).
		Background(Col(t.inset)).Label(title).Cursor(ui.CursorPointer)
	if btn.Hovered() {
		btn.Background(Col(mix(t.inset, t.text, .04)))
	}
	couiPressMotion(c, t.reducedMotion, &btn, true, false, w*h)
	if btn.Clicked() && onClick != nil {
		onClick()
	}
	btn.Children(func() {
		ui.Box(c).Absolute().Left(16).Top(0).Width(w - 94).Height(h).Justify(ui.Center).AlignItems(ui.Start).IgnoreInput(true).Children(func() {
			ui.Text(c, title).Font(textFamily60(title)).FontSize(14).FixedLineHeight(19).TextColor(Col(t.text)).FontWeight(500).SingleLine()
		})
		track := t.switchOff
		if on {
			track = t.blue
		}
		trackX := w - 16 - switchW
		trackY := (h - switchH) / 2
		ui.Box(c).Absolute().Left(trackX).Top(trackY).Width(switchW).Height(switchH).Radius(switchH / 2).Background(Col(track)).IgnoreInput(true)
		progress, widthScale := couiSwitchSample(c, btn, "coui-persistent-switch-"+key, on, t.reducedMotion)
		thumbW := min(switchW-2*pad, knobD*widthScale)
		maxTravel := switchW - 2*pad - thumbW
		knobX := pad + clamp01F(progress)*maxTravel
		ui.Box(c).Absolute().Left(trackX + knobX).Top(trackY + pad).Width(thumbW).Height(knobD).Radius(knobD / 2).
			Background(Col(t.onBlue)).NoShadow().IgnoreInput(true)
	})
}

// previewTextWidth60 给示例文字留一点余量，避免单行文本被省略号截断。
func previewTextWidth60(text string) float32 {
	return textWidth60(text, 13) + 14
}

func previewText60(c *ui.Context, text string, x, y, w, h float32, rgb uint32, weight int) {
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Justify(ui.Center).AlignItems(ui.Center).IgnoreInput(true).Children(func() {
		ui.Text(c, text).Font(textFamily60(text)).FontFeatures("tnum").FontSize(13).FixedLineHeight(17).TextColor(Col(rgb)).FontWeight(weight).SingleLine()
	})
}

// persistentStripPreview60 画出小条在屏幕上的样子（示例数据），改选项时立即变化。
func persistentStripPreview60(c *ui.Context, t *tokens60, x, y, w float32, layoutStyle string, widgets []any, mode string) {
	const pillH float32 = 54
	const darkBg uint32 = 0x1B1F25
	const darkInk uint32 = 0xFFFFFF
	const accent uint32 = 0x6CB8FF

	if mode == "active_only" {
		const pillW float32 = 260
		px := x + (w-pillW)/2
		ui.Box(c).Absolute().Left(px).Top(y).Width(pillW).Height(pillH).Radius(21).Background(Col(t.control)).IgnoreInput(true)
		previewText60(c, "小条已关闭", px, y, pillW, pillH, t.secondary, 400)
		return
	}

	enabled := persistentEnabled60(widgets)
	if len(enabled) == 0 {
		const pillW float32 = 280
		px := x + (w-pillW)/2
		ui.Box(c).Absolute().Left(px).Top(y).Width(pillW).Height(pillH).Radius(21).Background(Col(darkBg)).Border(1, AlphaCol(0xFFFFFF, .12)).IgnoreInput(true)
		previewText60(c, "还没有选内容", px, y, pillW, pillH, 0xB8C0CC, 400)
		return
	}

	if layoutStyle == "compact_pager" {
		const pillW float32 = 260
		px := x + (w-pillW)/2
		ui.Box(c).Absolute().Left(px).Top(y).Width(pillW).Height(pillH).Radius(21).Background(Col(darkBg)).Border(1, AlphaCol(0xFFFFFF, .12)).IgnoreInput(true)
		id := enabled[0]
		text := persistentSample60(id)
		tw := previewTextWidth60(text)
		startX := px + (pillW-tw)/2
		if persistentWidgetHasDetail(id) {
			ui.Box(c).Absolute().Left(startX - 5).Top(y + 24).Width(6).Height(6).Radius(3).Background(Col(accent)).IgnoreInput(true)
		}
		previewText60(c, text, startX, y-2, tw, pillH, darkInk, 500)
		dots := len(enabled)
		if dots > 8 {
			dots = 8
		}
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
				ui.Box(c).Absolute().Left(dx + float32(i)*(dotSize+gap)).Top(y + 44).Width(dotSize).Height(dotSize).Radius(dotSize / 2).Background(col).IgnoreInput(true)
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
	ui.Box(c).Absolute().Left(px).Top(y).Width(pillW).Height(pillH).Radius(21).Background(Col(darkBg)).Border(1, AlphaCol(0xFFFFFF, .12)).IgnoreInput(true)
	cx := px + padX
	for i, ch := range chips {
		if i > 0 {
			cx += gap
			ui.Box(c).Absolute().Left(cx - gap/2).Top(y + 16).Width(1).Height(22).Background(AlphaCol(0xFFFFFF, .18)).IgnoreInput(true)
		}
		tx := cx
		if ch.detail {
			ui.Box(c).Absolute().Left(tx).Top(y + 24).Width(6).Height(6).Radius(3).Background(Col(accent)).IgnoreInput(true)
			tx += 11
		}
		previewText60(c, ch.text, tx, y, ch.textW, pillH, darkInk, 500)
		cx += ch.w
	}
}

func persistent60CardHeight(mode string, widgetCount int) float32 {
	h := float32(18 + 24 + 22) // 顶边距 + 标题 + 副标题
	h += 56 + 14               // 总开关
	h += 54 + 6 + 16 + 16      // 小条预览 + 说明
	if mode != "active_only" {
		h += 56 + 14                                              // 允许点击灵动岛交互开关
		h += 22 + 22 + float32(widgetCount)*52 + 8 + 10 + 16 + 16 // 显示什么 + 排序说明 + 列表 + 提示
		h += 22 + 36 + 8 + 16 + 16                                // 怎么显示
		h += 22 + 36 + 8 + 16 + 16                                // 怎么打开待办和 AI 额度
	}
	h += 18 // 底边距
	return h
}

// islandPersistent60 把「屏幕小条」直接放在「灵动岛」页，用直白的大白话和实时预览，
// 不暴露交互模式：待办提醒 / AI 额度固定点一下打开，其余内容只显示且不挡鼠标。
func (a *App) islandPersistent60(c *ui.Context, t *tokens60, x, y, w float32) float32 {
	cfg := a.persistentConfigSnapshot()
	mode := persistentStr(cfg, "mode", "always_on")
	layoutStyle := persistentStr(cfg, "layout_style", "inline_strip")
	expandTrigger := persistentStr(cfg, "expand_trigger", "hover")
	widgets, _ := cfg["widgets"].([]any)
	cardH := persistent60CardHeight(mode, len(widgets))
	card60(c, t, x, y, w, cardH, themes.RadiusCard60)

	const pad float32 = 22
	innerW := w - pad*2
	ix := x + pad
	iy := y + 18
	heading60(c, "屏幕小条与常驻", ix, iy, 15, t.text, innerW-120)
	Button60(c, t, "更多设置", x+w-pad-84, iy-4, 84, 26, "更多设置", "", 2, true, func() {
		a.openIslandSection60(islandSectionInteraction)
	})
	iy += 24
	label60(c, "把一排常用信息放在屏幕上，随时都能看到。", ix, iy, 12, t.secondary, 400, innerW)
	iy += 22

	// 1. 一个总开关
	on := mode != "active_only"
	persistentSwitchRow60(c, t, "pm-show", "在屏幕上显示小条", ix, iy, innerW, 56, on, func() {
		if on {
			cfg["mode"] = "active_only"
		} else {
			cfg["mode"] = "always_on"
		}
		a.commitPersistentConfig(cfg)
	})
	iy += 56 + 14

	// 2. 实时预览
	persistentStripPreview60(c, t, ix, iy, innerW, layoutStyle, widgets, mode)
	iy += 54 + 6
	enabled := persistentEnabled60(widgets)
	hasDetail := false
	for _, id := range enabled {
		if persistentWidgetHasDetail(id) {
			hasDetail = true
		}
	}
	caption := "这就是小条在屏幕上的样子。"
	if !on {
		caption = "打开上面的开关，小条就会出现在屏幕上。"
	} else if len(enabled) == 0 {
		caption = "在下面打开想看的内容，它就会出现在这里。"
	} else if layoutStyle == "compact_pager" {
		caption = "这就是小条在屏幕上的样子，滚轮可以换下一个。"
		if hasDetail {
			caption = "这就是小条在屏幕上的样子，滚轮可以换下一个，带蓝点的内容点一下就能打开。"
		}
	} else if hasDetail {
		caption = "这就是小条在屏幕上的样子，带蓝点的内容点一下就能打开。"
	}
	label60(c, caption, ix, iy, 12, t.secondary, 400, innerW)
	iy += 16 + 16

	if on {
		// 2.5. 全局交互防误触开关（整合原三选一模式，默认开启点击交互，关闭则鼠标完全穿透）
		allowClick := !persistentBool(cfg, "global_click_through", false)
		persistentSwitchRow60(c, t, "pm-allow-click", "允许点击灵动岛交互", ix, iy, innerW, 56, allowClick, func() {
			cfg["global_click_through"] = allowClick
			persistentNormalizeWidgetModes(cfg)
			a.commitPersistentConfig(cfg)
		})
		iy += 56 + 14

		// 3. 显示什么？
		label60(c, "小条上显示什么？", ix, iy, 13, t.text, 500, innerW)
		iy += 22
		label60(c, "打开想看的内容，点 ↑ ↓ 可以换顺序。", ix, iy, 12, t.secondary, 400, innerW)
		iy += 16 + 6
		slotH := float32(len(widgets))*52 + 8
		ui.Box(c).Absolute().Left(ix).Top(iy).Width(innerW).Height(slotH).Radius(14).Background(Col(t.inset)).IgnoreInput(true)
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
				rule60(c, t, ix+16, ry, innerW-32)
			}
			label60(c, persistentWidgetLabel(wid), ix+12, ry+8, 13, t.text, 500, innerW-132)
			label60(c, persistentWidgetDesc(wid), ix+12, ry+27, 12, t.secondary, 400, innerW-132)

			// 上移 / 下移排序
			Button60(c, t, "上移"+wid, ix+innerW-112, ry+14, 24, 24, "↑", "", 3, idx > 0, func() {
				if idx > 0 {
					widgets[idx-1], widgets[idx] = widgets[idx], widgets[idx-1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
				}
			}).Label("上移 " + persistentWidgetLabel(wid))
			Button60(c, t, "下移"+wid, ix+innerW-86, ry+14, 24, 24, "↓", "", 3, idx < len(widgets)-1, func() {
				if idx < len(widgets)-1 {
					widgets[idx+1], widgets[idx] = widgets[idx], widgets[idx+1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
				}
			}).Label("下移 " + persistentWidgetLabel(wid))

			toggle60(c, t, "显示 "+persistentWidgetLabel(wid), ix+innerW-52, ry+14, en, func() {
				item["enabled"] = !en
				if layoutStyle == "compact_pager" {
					cfg["idle_content"] = "widget_pager"
				}
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			})
		}
		iy += slotH + 10

		hint := "在屏幕上点「待办提醒」或「AI 额度」，就能打开它；其他内容只是看看，不会挡住鼠标。"
		if layoutStyle == "compact_pager" {
			hint = "滚动鼠标滚轮可以换内容；点「待办提醒」或「AI 额度」就能打开它，其他内容只是看看。"
		}
		label60(c, hint, ix, iy, 12, t.secondary, 400, innerW)
		iy += 16 + 16

		// 4. 小条怎么显示？
		label60(c, "小条怎么显示？", ix, iy, 13, t.text, 500, innerW)
		iy += 22
		layouts := []string{"inline_strip", "compact_pager"}
		layoutIdx := 0
		if layoutStyle == "compact_pager" {
			layoutIdx = 1
		}
		segmented60(c, t, []string{"全部放在一排", "一次只看一个"}, ix, iy, innerW, 36, layoutIdx, func(i int) {
			cfg["layout_style"] = layouts[i]
			if layouts[i] == "compact_pager" {
				cfg["idle_content"] = "widget_pager"
			}
			persistentNormalizeWidgetModes(cfg)
			a.commitPersistentConfig(cfg)
		})
		iy += 36
		label60(c, persistentLayoutDesc(layoutStyle), ix, iy+8, 12, t.secondary, 400, innerW)
		iy += 8 + 16 + 16

		// 5. 怎么打开待办和 AI 额度？
		label60(c, "怎么打开待办和 AI 额度？", ix, iy, 13, t.text, 500, innerW)
		iy += 22
		triggerIdx := 0
		if expandTrigger == "click" {
			triggerIdx = 1
		}
		segmented60(c, t, []string{"鼠标移上去就打开", "点一下才打开"}, ix, iy, innerW, 36, triggerIdx, func(i int) {
			if i == 0 {
				cfg["expand_trigger"] = "hover"
			} else {
				cfg["expand_trigger"] = "click"
			}
			a.commitPersistentConfig(cfg)
		})
		iy += 36
		label60(c, persistentTriggerDesc(expandTrigger), ix, iy+8, 12, t.secondary, 400, innerW)
		iy += 8 + 16 + 16
	}
	return y + cardH
}
