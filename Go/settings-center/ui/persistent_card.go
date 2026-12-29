package ui

import (
	"dotisle/settings/i18n"
	"fmt"
	"math"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// persistentWidgetMeta 描述常驻小条的全部可选内容：id、简短名称、一句话说明与默认交互态。
// 只有「待办提醒」和「AI 额度」点一下能打开详情，其余内容只显示。
var persistentWidgetMeta = []struct {
	id, label, desc, defaultInteract string
}{
	{"clock", tr(i18n.KeyUiDesktopAppleCb6d970c), tr(i18n.KeyUiPersistentCardD4691523), "display_only"},
	{"cpu", tr(i18n.KeyUiPersistentCard89f8a08e), tr(i18n.KeyUiPersistentCardB04ac33a), "display_only"},
	{"gpu", tr(i18n.KeyUiPersistentCard24114e79), tr(i18n.KeyUiPersistentCard532e87fd), "display_only"},
	{"memory", tr(i18n.KeyUiPersistentCard871ca4ff), tr(i18n.KeyUiPersistentCard899367a5), "display_only"},
	{"network", tr(i18n.KeyWidgetNetTitle), tr(i18n.KeyUiPersistentCardD2791dd6), "display_only"},
	{"disk", tr(i18n.KeyWidgetDiskTitle), tr(i18n.KeyUiPersistentCard9de0d6a1), "display_only"},
	{"battery", tr(i18n.KeyUiPersistentCard5bd84937), tr(i18n.KeyUiPersistentCardAcf73330), "display_only"},
	{"devices", tr(i18n.KeyUiPersistentCard39bce209), tr(i18n.KeyUiPersistentCard3fd88fe4), "display_only"},
	{"ai_quota", tr(i18n.KeyWidgetQuotaTitle), tr(i18n.KeyUiPersistentCard816d0466), "expandable"},
	{"todo", tr(i18n.KeyUiPersistentCard6a901ddf), tr(i18n.KeyUiPersistentCardA207dc61), "expandable"},
	{"weather", tr(i18n.KeyWidgetWeatherTitle), tr(i18n.KeyUiPersistentCardF6af99e8), "display_only"},
	{"system_load", tr(i18n.KeyUiPersistentCard31b7bfc7), tr(i18n.KeyUiPersistentCard4081eec3), "display_only"},
}

func persistentWidgetLabel(id string) string {
	for _, m := range persistentWidgetMeta {
		if m.id == id {
			return m.label
		}
	}
	return id
}

func persistentWidgetDesc(id string) string {
	for _, m := range persistentWidgetMeta {
		if m.id == id {
			return m.desc
		}
	}
	return ""
}

// persistentWidgetHasDetail 判断常驻内容是否有可打开的真实详情卡片。
// 目前只有「待办提醒」与「AI 额度」有详情卡片，点一下就会打开；其余内容只显示。
func persistentWidgetHasDetail(id string) bool {
	return id == "todo" || id == "ai_quota"
}

func persistentNonExpandMode(layoutStyle string) string {
	if layoutStyle == "compact_pager" {
		return "page_only"
	}
	return "display_only"
}

// persistentNormalizeWidgetModes 不再向用户暴露交互模式：
// 有详情的内容固定为 expandable（点一下打开）；展开长条里其余内容为 display_only（鼠标穿透），
// 紧凑翻页里其余内容为 page_only（保留滚轮翻页，不打开详情）。
func persistentNormalizeWidgetModes(cfg map[string]any) {
	layoutStyle := persistentStr(cfg, "layout_style", "inline_strip")
	widgets, _ := cfg["widgets"].([]any)
	for _, raw := range widgets {
		item, ok := raw.(map[string]any)
		if !ok {
			continue
		}
		if persistentWidgetHasDetail(persistentStr(item, "id", "")) {
			item["interact_mode"] = "expandable"
		} else {
			item["interact_mode"] = persistentNonExpandMode(layoutStyle)
		}
	}
	if widgets != nil {
		cfg["widgets"] = widgets
	}
}

// persistentConfigSnapshot 从 App.State 读取常驻配置（默认关闭常驻，与 IslandKeepVisibleEnabled 保持一致）。
func (a *App) persistentConfigSnapshot() map[string]any {
	defMode := "active_only"
	if a.State != nil {
		if kv, ok := a.State["IslandKeepVisibleEnabled"].(bool); ok && kv {
			defMode = "always_on"
		}
	}
	out := map[string]any{
		"mode":                    defMode,
		"layout_style":            "inline_strip",
		"strip_style":             "stacked",
		"edge_peek_anchor":        "top",
		"idle_content":            "clock",
		"idle_clock_format":       "date_hm",
		"strip_max_tiles":         float64(10),
		"strip_max_width":         float64(960),
		"strip_compress_on_media": true,
		"avoid_maximized":         false,
		"idle_opacity":            float64(55),
		"expand_trigger":          "hover",
		"hover_expand_delay_ms":   float64(300),
		"collapse_delay_ms":       float64(450),
		"wheel_paging_enabled":    true,
		"global_click_through":    false,
		"reduced_motion":          false,
	}
	defaultWidgets := make([]any, 0, len(persistentWidgetMeta))
	for _, m := range persistentWidgetMeta {
		defOn := m.id == "clock" || m.id == "cpu" || m.id == "memory" || m.id == "network"
		defaultWidgets = append(defaultWidgets, map[string]any{
			"id":            m.id,
			"enabled":       defOn,
			"interact_mode": m.defaultInteract,
		})
	}
	out["widgets"] = defaultWidgets

	if raw, ok := a.State["persistent"].(map[string]any); ok {
		for k, v := range raw {
			if k == "widgets" {
				if arr, ok := v.([]any); ok && len(arr) > 0 {
					copied := make([]any, 0, len(arr)+len(persistentWidgetMeta))
					seen := map[string]bool{}
					for _, item := range arr {
						if m, ok := item.(map[string]any); ok {
							clone := map[string]any{}
							for mk, mv := range m {
								clone[mk] = mv
							}
							if id, ok := clone["id"].(string); ok && id != "" && id != "mic" && id != "pin" {
								seen[id] = true
								copied = append(copied, clone)
							}
						}
					}
					// 自动补齐新增的可选内容（默认关闭，不破坏用户现有顺序与勾选）
					for _, meta := range persistentWidgetMeta {
						if !seen[meta.id] {
							copied = append(copied, map[string]any{
								"id":            meta.id,
								"enabled":       false,
								"interact_mode": meta.defaultInteract,
							})
						}
					}
					if len(copied) > 0 {
						out["widgets"] = copied
					}
				}
				continue
			}
			out[k] = v
		}
	}
	// 只保留两个模式：一直显示 / 关闭。旧的贴边隐匿（edge_peek）等值统一归为一直显示。
	if mode := persistentStr(out, "mode", "always_on"); mode != "always_on" && mode != "active_only" {
		out["mode"] = "always_on"
	}
	persistentNormalizeWidgetModes(out)
	return out
}

func (a *App) commitPersistentConfig(cfg map[string]any) {
	if a.State == nil {
		a.State = map[string]any{}
	}
	a.State["persistent"] = cfg
	a.command("updatePersistent", map[string]any{"persistent": cfg})
	a.Refresh()
}

func persistentStr(cfg map[string]any, key, def string) string {
	if s, ok := cfg[key].(string); ok && s != "" {
		return s
	}
	return def
}

func persistentBool(cfg map[string]any, key string, def bool) bool {
	if b, ok := cfg[key].(bool); ok {
		return b
	}
	return def
}

func persistentInt(cfg map[string]any, key string, def int) int {
	if f, ok := cfg[key].(float64); ok {
		return int(math.Round(f))
	}
	if i, ok := cfg[key].(int); ok {
		return i
	}
	return def
}

// persistentSegBar 渲染无边框胶囊分段控件（r=999px，槽底 #F4F5F7，选中纯白块 #FFFFFF）。
func persistentSegBar(p *Palette, key string, x, y, w float32, items [][2]string, current string, onPick func(string)) {
	trackCol := uint32(0xF4F5F7)
	activeCol := uint32(0xFFFFFF)
	textCol := p.Scheme.OnSurface
	subCol := p.Scheme.OnSurfaceVariant
	if p.Dark {
		trackCol = p.Scheme.High
		activeCol = p.Scheme.Container
	}
	const h = float32(36)
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(h), style.Radius(h/2), style.Background(Col(trackCol))).IgnoreInput(true)
	n := len(items)
	if n == 0 {
		return
	}
	segW := (w - 6) / float32(n)
	for i, it := range items {
		it := it
		sx := x + 3 + float32(i)*segW
		sel := current == it[1]
		// TODO(mygo 1.0): .Left(sx) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Left(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Width(segW) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		btn := ui.ButtonBase().Key(key+"-"+it[1]).Style(style.Position(style.Absolute), style.Left(sx), style.Top(y+3), style.Width(segW), style.Height(h-6), style.Radius((h-6)/2), style.Cursor(style.CursorPointer)).Label(it[0])
		if sel {
			// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
			btn.Style(style.Background(Col(activeCol)))
		}
		btn.OnClick(func() {
			onPick(it[1])
		})
		btn.Children(func() {
			CenteredText(it[0], 0, 0, segW, h-6, 12, boolColor(sel, textCol, subCol), sel).IgnoreInput(true)
		})
	}
}

// persistentModeCard 严格按 §8 规范渲染「常驻小条」独立卡片（#FFFFFF 无边框，r=24px，内边距 20px）。
func (a *App) persistentModeCard(p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	cfg := a.persistentConfigSnapshot()
	mode := persistentStr(cfg, "mode", "always_on")
	layoutStyle := persistentStr(cfg, "layout_style", "inline_strip")
	idleContent := persistentStr(cfg, "idle_content", "clock")
	expandTrigger := persistentStr(cfg, "expand_trigger", "hover")
	hoverDelay := persistentInt(cfg, "hover_expand_delay_ms", 300)
	stripMax := persistentInt(cfg, "strip_max_tiles", 10)
	stripCompress := persistentBool(cfg, "strip_compress_on_media", true)
	avoidMaximized := persistentBool(cfg, "avoid_maximized", false)
	wheelPaging := persistentBool(cfg, "wheel_paging_enabled", true)
	reducedMotion := persistentBool(cfg, "reduced_motion", false)
	widgets, _ := cfg["widgets"].([]any)

	// 预先计算精确高度，确保纯白卡片无边框 r=24px 完整包裹
	innerW := w - 40
	curH := float32(20 + 36) // 顶边距 + 标题
	curH += 20 + 36 + 6 + 18 + 12
	if mode != "active_only" {
		curH += 20 + 36 + 6 + 18 + 12
		curH += 20 + 36 + 6 + 18 + 12
		if expandTrigger == "hover" {
			curH += 26 + 12
		}
		curH += 50 // 减弱动画
		if layoutStyle == "compact_pager" {
			curH += 20 + 36 + 12
			curH += 44
		} else {
			curH += 20 + 36 + 12
			curH += 44
			curH += 44
		}
		curH += 22 + 20 + 8 + float32(len(widgets))*52 + 8
	}
	curH += 20 // 底边距

	cardBg := uint32(0xFFFFFF)
	slotBg := uint32(0xF4F5F7)
	if p.Dark {
		cardBg = s.Container
		slotBg = s.High
	}
	ui.Box().Style(style.Position(style.Absolute), style.Left(x), style.Top(y), style.Width(w), style.Height(curH), style.Radius(24), style.Background(Col(cardBg))).IgnoreInput(true)

	ix := x + 20
	iy := y + 20
	Label(tr(i18n.KeyUiPersistentCard6f3bbaca), ix, iy, 16, s.OnSurface, true, innerW)
	iy += 36

	// 1. 什么时候显示？
	Label(tr(i18n.KeyUiPersistentCard76cf0cff), ix, iy, 12, s.OnSurfaceVariant, true, innerW)
	iy += 20
	persistentSegBar(p, "pm-mode", ix, iy, innerW, [][2]string{
		{tr(i18n.KeyUiPersistentCard89472c9e), "always_on"},
		{tr(i18n.KeyCommonActionClose), "active_only"},
	}, mode, func(v string) {
		cfg["mode"] = v
		a.commitPersistentConfig(cfg)
	})
	iy += 36 + 6
	Label(persistentModeDesc(mode), ix, iy, 12, s.OnSurfaceVariant, false, innerW)
	iy += 18 + 12

	// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
	if mode != "active_only" {
		// 2. 小条怎么显示？
		Label(tr(i18n.KeyUiPersistentCard769f1278), ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 20
		persistentSegBar(p, "pm-layout", ix, iy, innerW, [][2]string{
			{tr(i18n.KeyUiPersistentCard57f81791), "inline_strip"},
			{tr(i18n.KeyUiPersistentCardD2238449), "compact_pager"},
		}, layoutStyle, func(v string) {
			cfg["layout_style"] = v
			if v == "compact_pager" {
				cfg["idle_content"] = "widget_pager"
			}
			persistentNormalizeWidgetModes(cfg)
			a.commitPersistentConfig(cfg)
		})
		iy += 36 + 6
		Label(persistentLayoutDesc(layoutStyle), ix, iy, 12, s.OnSurfaceVariant, false, innerW)
		iy += 18 + 12

		// 3. 怎么打开待办和 AI 额度？
		Label(tr(i18n.KeyUiPersistentCard91cdae7f), ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 20
		persistentSegBar(p, "pm-trigger", ix, iy, innerW, [][2]string{
			{tr(i18n.KeyUiPersistentCard5dc32652), "hover"},
			{tr(i18n.KeyUiPersistentCard1b3ef47f), "click"},
		}, expandTrigger, func(v string) {
			cfg["expand_trigger"] = v
			a.commitPersistentConfig(cfg)
		})
		iy += 36 + 6
		Label(persistentTriggerDesc(expandTrigger), ix, iy, 12, s.OnSurfaceVariant, false, innerW)
		iy += 18 + 12

		if expandTrigger == "hover" {
			Label(fmt.Sprintf(tr(i18n.KeyUiPersistentCard8f313793), float64(hoverDelay)/1000), ix, iy, 12, s.OnSurface, false, innerW-160)
			frac := clamp01(float64(hoverDelay-150) / 450.0)
			Slider(p, "pm-hover-delay", ix+160, iy-4, innerW-160, 26, frac, true, func(f float64) {
				ms := int(math.Round(150 + clamp01(f)*450))
				cfg["hover_expand_delay_ms"] = float64(ms)
				a.commitPersistentConfig(cfg)
			})
			iy += 26 + 12
		}

		ToggleRow(p, "pm-reduced-motion", ix, iy, innerW, tr(i18n.KeyUiPersistentCardE9ff6964), tr(i18n.KeyUiPersistentCard7bf36f99), reducedMotion, func() {
			cfg["reduced_motion"] = !reducedMotion
			a.commitPersistentConfig(cfg)
		})
		iy += 50

		if layoutStyle == "compact_pager" {
			Label(tr(i18n.KeyUiPersistentCard9d7912d1), ix, iy, 12, s.OnSurfaceVariant, true, innerW)
			iy += 20
			persistentSegBar(p, "pm-idle", ix, iy, innerW, [][2]string{
				{tr(i18n.KeyUiPersistentCard51ec681e), "clock"},
				{tr(i18n.KeyUiPersistentCardFcbf9a45), "blank"},
				{tr(i18n.KeyUiPersistentCard063413be), "widget_pager"},
			}, idleContent, func(v string) {
				cfg["idle_content"] = v
				a.commitPersistentConfig(cfg)
			})
			iy += 48
			ToggleRow(p, "pm-wheel", ix, iy, innerW, tr(i18n.KeyUiPersistentCard81b262a7), tr(i18n.KeyUiPersistentCard256bfc48), wheelPaging, func() {
				cfg["wheel_paging_enabled"] = !wheelPaging
				a.commitPersistentConfig(cfg)
			})
			iy += 44
		} else {
			Label(tr(i18n.KeyUiPersistentCardFeb46498), ix, iy, 12, s.OnSurfaceVariant, true, innerW)
			iy += 20
			persistentSegBar(p, "pm-max-tiles", ix, iy, innerW, [][2]string{
				{tr(i18n.KeyUiPersistentCard6d38cb1c), "2"},
				{tr(i18n.KeyUiPersistentCard9d8cffad), "4"},
				{tr(i18n.KeyUiPersistentCardB5828578), "6"},
				{tr(i18n.KeyUiPersistentCard49e96c92), "8"},
			}, fmt.Sprintf("%d", stripMax), func(v string) {
				var n int
				_, _ = fmt.Sscanf(v, "%d", &n)
				if n >= 2 && n <= 10 {
					cfg["strip_max_tiles"] = float64(n)
					a.commitPersistentConfig(cfg)
				}
			})
			iy += 48
			ToggleRow(p, "pm-compress", ix, iy, innerW, tr(i18n.KeyUiPersistentCard4514619c), tr(i18n.KeyUiPersistentCard8de44108), stripCompress, func() {
				cfg["strip_compress_on_media"] = !stripCompress
				a.commitPersistentConfig(cfg)
			})
			iy += 44
			ToggleRow(p, "pm-avoid-max", ix, iy, innerW, tr(i18n.KeyUiPersistentCard5e0361d6), tr(i18n.KeyUiPersistentCard1225f832), avoidMaximized, func() {
				cfg["avoid_maximized"] = !avoidMaximized
				a.commitPersistentConfig(cfg)
			})
			iy += 44
		}

		// 4. 小条上显示什么？（内嵌 #F4F5F7 圆角槽 r=16px）
		Label(tr(i18n.KeyUiPersistentCard34159f77), ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 22
		hint := tr(i18n.KeyUiPersistentCardE8ccdf5c)
		if layoutStyle == "compact_pager" {
			hint = tr(i18n.KeyUiPersistentCard531374a9)
		}
		Label(hint, ix+2, iy, 12, s.OnSurfaceVariant, false, innerW-4)
		iy += 20 + 8
		slotH := float32(len(widgets))*52 + 8
		// TODO(mygo 1.0): .Height(slotH) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.Box().Style(style.Position(style.Absolute), style.Left(ix), style.Top(iy), style.Width(innerW), style.Height(slotH), style.Radius(16), style.Background(Col(slotBg))).IgnoreInput(true)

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

			Label(persistentWidgetLabel(wid), ix+14, ry+8, 13, s.OnSurface, true, innerW-136)
			Label(persistentWidgetDesc(wid), ix+14, ry+27, 11, s.OnSurfaceVariant, false, innerW-136)

			// 上移 / 下移排序按钮
			// TODO(mygo 1.0): .Top(ry + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			upBtn := ui.ButtonBase().Key("pm-up-"+wid).Style(style.Position(style.Absolute), style.Left(ix+innerW-112), style.Top(ry+14), style.Width(24), style.Height(24), style.Radius(12), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPersistentCard2bad1d6f) + persistentWidgetLabel(wid))
			if idx == 0 {
				// TODO(mygo 1.0): .Opacity is an attribute now: put s.Opacity(…) in the element's Style, given a signal or a function of the state
				upBtn.Disabled(true).Style(ui.LiveOpacity(0.35))
			}
			upBtn.OnClick(func() {
				if idx > 0 {
					widgets[idx-1], widgets[idx] = widgets[idx], widgets[idx-1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
					a.requestRebuild()
				}
			})
			upBtn.Children(func() { CenteredText("↑", 0, 0, 24, 24, 12, s.OnSurfaceVariant, true).IgnoreInput(true) })

			// TODO(mygo 1.0): .Top(ry + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			dnBtn := ui.ButtonBase().Key("pm-dn-"+wid).Style(style.Position(style.Absolute), style.Left(ix+innerW-86), style.Top(ry+14), style.Width(24), style.Height(24), style.Radius(12), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPersistentCardE821c7b1) + persistentWidgetLabel(wid))
			if idx == len(widgets)-1 {
				// TODO(mygo 1.0): .Opacity is an attribute now: put s.Opacity(…) in the element's Style, given a signal or a function of the state
				dnBtn.Disabled(true).Style(ui.LiveOpacity(0.35))
			}
			dnBtn.OnClick(func() {
				if idx < len(widgets)-1 {
					widgets[idx+1], widgets[idx] = widgets[idx], widgets[idx+1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
					a.requestRebuild()
				}
			})
			dnBtn.Children(func() { CenteredText("↓", 0, 0, 24, 24, 12, s.OnSurfaceVariant, true).IgnoreInput(true) })

			// 显示开关（#1677FF 选中态）
			// TODO(mygo 1.0): .Top(ry + 14) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Top(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			// TODO(mygo 1.0): .Background(Col(boolColor(en, 0x1677FF, 0xD1D5DB))) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Background(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
			enBtn := ui.ButtonBase().Key("pm-en-"+wid).Style(style.Position(style.Absolute), style.Left(ix+innerW-64), style.Top(ry+14), style.Width(46), style.Height(24), style.Radius(12), style.Background(Col(boolColor(en, 0x1677FF, 0xD1D5DB))), style.Cursor(style.CursorPointer)).Label(tr(i18n.KeyUiPersistentCard5d908bf5) + persistentWidgetLabel(wid))
			// TODO(mygo 1.0): this handler changes item["enabled"], cfg["idle_content"], cfg["widgets"], which the view now reads once: keep it in a signal (ui.NewSignal) and give the elements showing it the signal or a function
			enBtn.OnClick(func() {
				item["enabled"] = !en
				if layoutStyle == "compact_pager" {
					cfg["idle_content"] = "widget_pager"
				}
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			})
			enBtn.Children(func() {
				knobX := float32(3)
				if en {
					knobX = 25
				}
				ui.Box().Style(style.Position(style.Absolute), style.Left(knobX), style.Top(3), style.Width(18), style.Height(18), style.Radius(9), style.Background(Col(0xFFFFFF))).IgnoreInput(true)
			})
		}
	}
	return y + curH + 16
}
