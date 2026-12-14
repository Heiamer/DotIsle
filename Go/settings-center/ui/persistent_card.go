package ui

import (
	"fmt"
	"math"

	"github.com/egoist/mygo/ui"
)

// persistentWidgetMeta 描述常驻拼接长条的全部可选微件中文名称与默认交互态。
var persistentWidgetMeta = []struct {
	id, label, defaultInteract string
}{
	{"clock", "时钟与日期", "page_only"},
	{"cpu", "CPU 监控（占用与频率）", "display_only"},
	{"gpu", "GPU 监控（占用与显存）", "display_only"},
	{"memory", "内存监控（占用与容量）", "display_only"},
	{"network", "实时网速（上传 / 下载）", "display_only"},
	{"disk", "磁盘读写（按需采样）", "display_only"},
	{"battery", "本机电量（无电池自动隐藏）", "display_only"},
	{"devices", "无线外设电量", "display_only"},
	{"ai_quota", "AI 额度环（最多 3 个来源）", "expandable"},
	{"todo", "待办提醒", "expandable"},
	{"weather", "天气", "expandable"},
	{"system_load", "精简系统负载（CPU / MEM）", "display_only"},
}

func persistentWidgetLabel(id string) string {
	for _, m := range persistentWidgetMeta {
		if m.id == id {
			return m.label
		}
	}
	return id
}

func persistentInteractLabel(mode string) string {
	switch mode {
	case "expandable":
		return "可展开"
	case "page_only":
		return "仅翻页"
	default:
		return "纯展示"
	}
}

func nextPersistentInteract(mode string) string {
	switch mode {
	case "expandable":
		return "page_only"
	case "page_only":
		return "display_only"
	default:
		return "expandable"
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
					// 自动补齐新增的可选微件（默认关闭，不破坏用户现有顺序与勾选）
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
	return out
}

func (a *App) commitPersistentConfig(cfg map[string]any) {
	if a.State == nil {
		a.State = map[string]any{}
	}
	a.State["persistent"] = cfg
	a.command("updatePersistent", map[string]any{"persistent": cfg})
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
func persistentSegBar(c *ui.Context, p *Palette, key string, x, y, w float32, items [][2]string, current string, onPick func(string)) {
	trackCol := uint32(0xF4F5F7)
	activeCol := uint32(0xFFFFFF)
	textCol := p.Scheme.OnSurface
	subCol := p.Scheme.OnSurfaceVariant
	if p.Dark {
		trackCol = p.Scheme.High
		activeCol = p.Scheme.Container
	}
	const h = float32(36)
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(h).Radius(h / 2).Background(Col(trackCol)).IgnoreInput(true)
	n := len(items)
	if n == 0 {
		return
	}
	segW := (w - 6) / float32(n)
	for i, it := range items {
		it := it
		sx := x + 3 + float32(i)*segW
		sel := current == it[1]
		btn := ui.ButtonBase(c).Key(key + "-" + it[1]).Absolute().Left(sx).Top(y + 3).Width(segW).Height(h - 6).
			Radius((h - 6) / 2).Label(it[0]).Cursor(ui.CursorPointer)
		if sel {
			btn.Background(Col(activeCol))
		}
		if btn.Clicked() {
			onPick(it[1])
		}
		btn.Children(func() {
			CenteredText(c, it[0], 0, 0, segW, h-6, 12, boolColor(sel, textCol, subCol), sel).IgnoreInput(true)
		})
	}
}

// persistentModeCard 严格按 §8 规范渲染「常驻与待机」独立卡片（#FFFFFF 无边框，r=24px，内边距 20px）。
func (a *App) persistentModeCard(c *ui.Context, p *Palette, x, y, w float32) float32 {
	s := &p.Scheme
	cfg := a.persistentConfigSnapshot()
	mode := persistentStr(cfg, "mode", "always_on")
	layoutStyle := persistentStr(cfg, "layout_style", "inline_strip")
	anchor := persistentStr(cfg, "edge_peek_anchor", "top")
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
	curH := float32(20 + 26 + 14) // 顶边距 + 标题 + 间距
	curH += 20 + 36 + 12          // 1. 存在感模式
	if mode == "edge_peek" {
		curH += 20 + 36 + 12 // 停靠锚点
	}
	if mode != "active_only" {
		curH += 20 + 36 + 14 // 2. 布局风格
		curH += 20 + 36 + 12 // 3. 展开触发方式
		if expandTrigger == "hover" {
			curH += 40 // 悬停延迟滑块
		}
		curH += 50 // 减弱动效开关
		if layoutStyle == "compact_pager" {
			curH += 20 + 36 + 12 // 待机默认画面
			curH += 44           // 滚轮切换常驻页
		} else {
			curH += 20 + 36 + 12 // 最多横排微件数
			curH += 44           // 播放媒体时自动压缩长条
			curH += 44           // 窗口最大化时自动降透明
		}
		// 4. 常驻微件列表（r=16px #F4F5F7 圆角槽）
		curH += 24 + float32(len(widgets))*44 + 16
	}
	curH += 20 // 底边距

	cardBg := uint32(0xFFFFFF)
	slotBg := uint32(0xF4F5F7)
	if p.Dark {
		cardBg = s.Container
		slotBg = s.High
	}
	ui.Box(c).Absolute().Left(x).Top(y).Width(w).Height(curH).Radius(24).Background(Col(cardBg)).IgnoreInput(true)

	ix := x + 20
	iy := y + 20
	Label(c, "常驻与待机", ix, iy, 16, s.OnSurface, true, innerW)
	iy += 36

	// 1. 存在感模式（三段胶囊）
	Label(c, "存在感模式", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
	iy += 20
	persistentSegBar(c, p, "pm-mode", ix, iy, innerW, [][2]string{
		{"全时常驻", "always_on"},
		{"仅活动显示", "active_only"},
		{"贴边隐匿", "edge_peek"},
	}, mode, func(v string) {
		cfg["mode"] = v
		a.commitPersistentConfig(cfg)
	})
	iy += 48

	if mode == "edge_peek" {
		Label(c, "贴边停靠锚点", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 20
		persistentSegBar(c, p, "pm-anchor", ix, iy, innerW, [][2]string{
			{"顶部微光条", "top"},
			{"屏幕左侧", "left"},
			{"屏幕右侧", "right"},
		}, anchor, func(v string) {
			cfg["edge_peek_anchor"] = v
			a.commitPersistentConfig(cfg)
		})
		iy += 48
	}

	if mode != "active_only" {
		// 2. 常驻布局风格（两段胶囊）
		Label(c, "常驻布局风格", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 20
		persistentSegBar(c, p, "pm-layout", ix, iy, innerW, [][2]string{
			{"紧凑翻页（省空间）", "compact_pager"},
			{"展开长条（全览）", "inline_strip"},
		}, layoutStyle, func(v string) {
			cfg["layout_style"] = v
			a.commitPersistentConfig(cfg)
		})
		iy += 50

		// 3. 通用条件项：展开触发方式 + 悬停延迟 + 减弱动效
		Label(c, "展开触发方式", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 20
		persistentSegBar(c, p, "pm-trigger", ix, iy, innerW, [][2]string{
			{"悬停展开", "hover"},
			{"仅点击展开", "click"},
		}, expandTrigger, func(v string) {
			cfg["expand_trigger"] = v
			a.commitPersistentConfig(cfg)
		})
		iy += 48

		if expandTrigger == "hover" {
			Label(c, fmt.Sprintf("悬停防误触延迟（%dms）", hoverDelay), ix, iy, 12, s.OnSurface, false, innerW-160)
			frac := clamp01(float64(hoverDelay-150) / 450.0)
			Slider(c, p, "pm-hover-delay", ix+160, iy-4, innerW-160, 26, frac, true, func(f float64) {
				ms := int(math.Round(150 + clamp01(f)*450))
				cfg["hover_expand_delay_ms"] = float64(ms)
				a.commitPersistentConfig(cfg)
			})
			iy += 40
		}

		ToggleRow(c, p, "pm-reduced-motion", ix, iy, innerW, "减弱动效", "将弹簧形变降级为 150ms 纯透明度淡入淡出。", reducedMotion, func() {
			cfg["reduced_motion"] = !reducedMotion
			a.commitPersistentConfig(cfg)
		})
		iy += 50

		if layoutStyle == "compact_pager" {
			Label(c, "待机默认画面", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
			iy += 20
			persistentSegBar(c, p, "pm-idle", ix, iy, innerW, [][2]string{
				{"日期与时间", "clock"},
				{"极简留白", "blank"},
				{"常驻微件页", "widget_pager"},
			}, idleContent, func(v string) {
				cfg["idle_content"] = v
				a.commitPersistentConfig(cfg)
			})
			iy += 48
			ToggleRow(c, p, "pm-wheel", ix, iy, innerW, "滚轮切换常驻页", "悬停收起态胶囊时用鼠标滚轮循环翻页。", wheelPaging, func() {
				cfg["wheel_paging_enabled"] = !wheelPaging
				a.commitPersistentConfig(cfg)
			})
			iy += 44
		} else {
			Label(c, "最多横排微件数", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
			iy += 20
			persistentSegBar(c, p, "pm-max-tiles", ix, iy, innerW, [][2]string{
				{"2 格", "2"},
				{"4 格", "4"},
				{"6 格", "6"},
				{"8 格", "8"},
			}, fmt.Sprintf("%d", stripMax), func(v string) {
				var n int
				_, _ = fmt.Sscanf(v, "%d", &n)
				if n >= 2 && n <= 10 {
					cfg["strip_max_tiles"] = float64(n)
					a.commitPersistentConfig(cfg)
				}
			})
			iy += 48
			ToggleRow(c, p, "pm-compress", ix, iy, innerW, "播放媒体时自动压缩长条", "有音乐播放或计时运行时自动收缩回紧凑胶囊。", stripCompress, func() {
				cfg["strip_compress_on_media"] = !stripCompress
				a.commitPersistentConfig(cfg)
			})
			iy += 44
			ToggleRow(c, p, "pm-avoid-max", ix, iy, innerW, "窗口最大化时降透明", "同屏应用最大化时自动降透减少遮挡，点图钉可保持高亮。", avoidMaximized, func() {
				cfg["avoid_maximized"] = !avoidMaximized
				a.commitPersistentConfig(cfg)
			})
			iy += 44
		}

		// 4. 常驻微件列表（内嵌 #F4F5F7 圆角槽 r=16px）
		Label(c, "常驻微件顺序与交互权限", ix, iy, 12, s.OnSurfaceVariant, true, innerW)
		iy += 22
		slotH := float32(len(widgets))*44 + 8
		ui.Box(c).Absolute().Left(ix).Top(iy).Width(innerW).Height(slotH).Radius(16).Background(Col(slotBg)).IgnoreInput(true)

		for idx, raw := range widgets {
			idx := idx
			item, ok := raw.(map[string]any)
			if !ok {
				continue
			}
			wid := persistentStr(item, "id", "")
			en := persistentBool(item, "enabled", false)
			im := persistentStr(item, "interact_mode", "display_only")
			ry := iy + 4 + float32(idx)*44

			Label(c, persistentWidgetLabel(wid), ix+14, ry+12, 13, s.OnSurface, true, 120)

			// 上移 / 下移排序按钮
			upBtn := ui.ButtonBase(c).Key("pm-up-" + wid).Absolute().Left(ix + innerW - 220).Top(ry + 8).Width(28).Height(28).Radius(14).Label("↑").Cursor(ui.CursorPointer)
			if idx == 0 {
				upBtn.Disabled(true).Opacity(0.35)
			}
			if upBtn.Clicked() && idx > 0 {
				widgets[idx-1], widgets[idx] = widgets[idx], widgets[idx-1]
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			}
			upBtn.Children(func() { CenteredText(c, "↑", 0, 0, 28, 28, 12, s.OnSurfaceVariant, true).IgnoreInput(true) })

			dnBtn := ui.ButtonBase(c).Key("pm-dn-" + wid).Absolute().Left(ix + innerW - 188).Top(ry + 8).Width(28).Height(28).Radius(14).Label("↓").Cursor(ui.CursorPointer)
			if idx == len(widgets)-1 {
				dnBtn.Disabled(true).Opacity(0.35)
			}
			if dnBtn.Clicked() && idx < len(widgets)-1 {
				widgets[idx+1], widgets[idx] = widgets[idx], widgets[idx+1]
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			}
			dnBtn.Children(func() { CenteredText(c, "↓", 0, 0, 28, 28, 12, s.OnSurfaceVariant, true).IgnoreInput(true) })

			// 交互三态切换胶囊（可展开 / 仅翻页 / 纯展示）
			modeBtn := ui.ButtonBase(c).Key("pm-im-" + wid).Absolute().Left(ix + innerW - 152).Top(ry + 8).Width(74).Height(28).
				Radius(14).Background(Col(cardBg)).Label(persistentInteractLabel(im)).Cursor(ui.CursorPointer)
			if modeBtn.Clicked() {
				item["interact_mode"] = nextPersistentInteract(im)
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			}
			modeBtn.Children(func() {
				CenteredText(c, persistentInteractLabel(im), 0, 0, 74, 28, 11.5, s.OnSurface, false).IgnoreInput(true)
			})

			// 启用开关（#1677FF 选中态）
			enBtn := ui.ButtonBase(c).Key("pm-en-" + wid).Absolute().Left(ix + innerW - 64).Top(ry + 10).Width(46).Height(24).
				Radius(12).Background(Col(boolColor(en, 0x1677FF, 0xD1D5DB))).Label(wid).Cursor(ui.CursorPointer)
			if enBtn.Clicked() {
				item["enabled"] = !en
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			}
			enBtn.Children(func() {
				knobX := float32(3)
				if en {
					knobX = 25
				}
				ui.Box(c).Absolute().Left(knobX).Top(3).Width(18).Height(18).Radius(9).Background(Col(0xFFFFFF)).IgnoreInput(true)
			})
		}
	}
	return y + curH + 16
}
