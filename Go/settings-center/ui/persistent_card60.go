package ui

import (
	"fmt"
	"math"
	"strconv"
	"strings"

	"dotisle/settings/themes"
	s "github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

// persistentWidgetMeta 描述常驻胶囊与信息条的全部可选实时指标。
var persistentWidgetMeta = []struct {
	id, label, desc, defaultInteract string
}{
	{"clock", "时钟", "当前时间与星期", "display_only"},
	{"cpu", "CPU 占用", "实时处理器负载", "display_only"},
	{"gpu", "显卡占用", "实时 GPU 负载", "display_only"},
	{"memory", "内存占用", "当前系统内存占用", "display_only"},
	{"network", "实时网速", "当前下行与上行速率", "display_only"},
	{"disk", "磁盘读写", "实时硬盘读写吞吐", "display_only"},
	{"battery", "电脑电量", "笔记本电池电量与充电态", "display_only"},
	{"devices", "外设电量", "蓝牙耳机、鼠标与手柄电量", "display_only"},
	{"ai_quota", "AI 额度", "直达工作台 AI 额度页", "expandable"},
	{"todo", "待办提醒", "直达工作台待办清单页", "expandable"},
	{"weather", "实时天气", "当前温度与天气图标", "display_only"},
	{"system_load", "系统负载", "精简 CPU 与内存概览", "display_only"},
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

func persistentWidgetHasDetail(id string) bool {
	return id == "todo" || id == "ai_quota"
}

func persistentNonExpandMode(layoutStyle string) string {
	if layoutStyle == "compact_pager" {
		return "page_only"
	}
	return "display_only"
}

func persistentNormalizeWidgetModes(cfg map[string]any) {
	layoutStyle := persistentStr(cfg, "layout_style", "compact_pager")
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

func (a *App) persistentConfigSnapshot() map[string]any {
	defMode := "active_only"
	if a.State != nil {
		if kv, ok := a.State["IslandKeepVisibleEnabled"].(bool); ok && kv {
			defMode = "always_on"
		}
	}
	out := map[string]any{
		"mode":                    defMode,
		"layout_style":            "compact_pager",
		"strip_style":             "inline",
		"edge_peek_anchor":        "top",
		"idle_content":            "clock",
		"idle_clock_format":       "date_hm",
		"strip_max_tiles":         float64(6),
		"strip_max_width":         float64(760),
		"strip_compress_on_media": true,
		"avoid_maximized":         true,
		"idle_opacity":            float64(75),
		"expand_trigger":          "hover",
		"hover_expand_delay_ms":   float64(220),
		"collapse_delay_ms":       float64(360),
		"wheel_paging_enabled":    true,
		"global_click_through":    false,
		"reduced_motion":          false,
	}
	defaultWidgets := make([]any, 0, len(persistentWidgetMeta))
	for _, m := range persistentWidgetMeta {
		defOn := m.id == "clock" || m.id == "cpu" || m.id == "memory" || m.id == "ai_quota"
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
	if mode := persistentStr(out, "mode", "always_on"); mode != "always_on" && mode != "active_only" && mode != "edge_peek" {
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

// setUnifiedPersistentEnabled60 原子同步常驻模式总开关，彻底消除“常驻工作台”与“屏幕小条”双开关互斥割裂。
func (a *App) setUnifiedPersistentEnabled60(enable bool) {
	cfg := a.persistentConfigSnapshot()
	if enable {
		if persistentStr(cfg, "mode", "active_only") == "active_only" {
			cfg["mode"] = "always_on"
		}
		a.pushNative("IslandKeepVisibleEnabled", true)
		a.commitPersistentConfig(cfg)
		return
	}
	cfg["mode"] = "active_only"
	a.pushNative("IslandKeepVisibleEnabled", false)
	a.commitPersistentConfig(cfg)
}

func persistentStr(cfg map[string]any, key, def string) string {
	if v, ok := cfg[key].(string); ok && v != "" {
		return v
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

func persistentSample60(id string) string {
	switch id {
	case "clock":
		return "周六 14:30"
	case "cpu":
		return "CPU 21%"
	case "gpu":
		return "GPU 18%"
	case "memory":
		return "内存 50%"
	case "network":
		return "↓ 1.2M"
	case "disk":
		return "磁盘 12M"
	case "battery":
		return "86%"
	case "devices":
		return "耳机 72%"
	case "ai_quota":
		return "AI 49%"
	case "todo":
		return "待办 3"
	case "weather":
		return "晴 22°"
	case "system_load":
		return "21% · 50%"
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

func previewTextWidth60(text string) float32 {
	return textWidth60(text, 12.5) + 14
}

func previewText60(text string, x, y, w, h float32, rgb uint32, weight int) {
	ui.Box().Style(s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h), s.Justify(s.Center), s.Align(s.Center)).IgnoreInput(true).Children(func() {
		ui.Text(text).Style(s.Font(textFamily60(text)), s.FontFeatures("tnum"), s.FontSize(12.5), s.FixedLineHeight(17), s.TextColor(Col(rgb)), s.FontWeight(s.Weight(weight)), s.SingleLine(true))
	})
}

// persistentDesktopPreview60 以桌面顶边缩略舞台直观展示三种成熟静息形态（精简刘海 / 信息长条 / 贴边隐身）。
func persistentDesktopPreview60(t *tokens60, x, y, w, h float32, mode, layoutStyle string, widgets []any, on bool) {
	// 微型桌面顶边背景舞台
	stageBg := uint32(0xE8EEF7)
	if t.dark {
		stageBg = 0x1A202B
	}
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(h),
		s.Radius(14), s.Background(Col(stageBg)), s.BorderWidth(1), hairline60(t), s.Overflow(s.Clip),
	).IgnoreInput(true)

	// 顶部模拟屏幕边框线
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(w), s.Height(3),
		s.Background(AlphaCol(t.text, 0.08)),
	).IgnoreInput(true)

	const darkBg uint32 = 0x14171D
	const darkInk uint32 = 0xF4F6FA
	const accent uint32 = 0x60A5FA

	if !on {
		const pw float32 = 220
		px := x + (w-pw)/2
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(px), s.Top(y+20), s.Width(pw), s.Height(38),
			s.Radius(19), s.Background(Col(t.control)),
		).IgnoreInput(true)
		previewText60("常驻模式已关闭 · 仅活动时显示", px, y+20, pw, 38, t.secondary, 500)
		centered60("开启右上角开关后，灵动岛将在空闲时优雅停驻屏幕边缘", x+16, y+68, w-32, 18, 12, t.secondary, 400).IgnoreInput(true)
		return
	}

	if mode == "edge_peek" {
		// 贴边隐身唤醒：极细 6px 顶边微光指示条，零遮挡标签栏
		const barW float32 = 124
		px := x + (w-barW)/2
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(px), s.Top(y+4), s.Width(barW), s.Height(6),
			s.Radius(3), s.Background(Col(t.blue)),
		).IgnoreInput(true)
		centered60("贴边隐身 · 零遮挡屏幕", x+16, y+30, w-32, 20, 13, t.text, 600).IgnoreInput(true)
		centered60("鼠标轻触屏幕最顶边，或将文件拖至顶边即可无感唤出工作台", x+16, y+54, w-32, 18, 12, t.secondary, 400).IgnoreInput(true)
		return
	}

	enabled := persistentEnabled60(widgets)
	if layoutStyle == "compact_pager" {
		// 精简刘海胶囊：居中紧凑胶囊（约 184px），内含当前指标 + 底部微点，不挡浏览器标签
		const pillW, pillH float32 = 196, 38
		px := x + (w-pillW)/2
		py := y + 14
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pillW), s.Height(pillH),
			s.Radius(19), s.Background(Col(darkBg)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.14)),
		).IgnoreInput(true)
		sample := "周六 14:30"
		if len(enabled) > 0 {
			sample = persistentSample60(enabled[0])
		}
		ui.Box().Style(
			s.Position(s.Absolute), s.Left(px+16), s.Top(py+15), s.Width(8), s.Height(8),
			s.Radius(4), s.Background(Col(accent)),
		).IgnoreInput(true)
		previewText60(sample, px+24, py, pillW-44, pillH, darkInk, 600)
		dots := min(len(enabled), 5)
		if dots > 1 {
			const ds, dg float32 = 3.5, 5
			tot := float32(dots)*ds + float32(dots-1)*dg
			dx := px + (pillW-tot)/2
			for i := 0; i < dots; i++ {
				col := AlphaCol(0xFFFFFF, 0.30)
				if i == 0 {
					col = Col(accent)
				}
				ui.Box().Style(s.Position(s.Absolute), s.Left(dx+float32(i)*(ds+dg)), s.Top(py+pillH-6.5), s.Width(ds), s.Height(ds), s.Radius(ds/2), s.Background(col)).IgnoreInput(true)
			}
		}
		centered60("精简胶囊停驻顶边 · 悬停或点击任意处直接展开六页工作台，滚轮切换指标", x+16, y+64, w-32, 18, 12, t.secondary, 400).IgnoreInput(true)
		return
	}

	// 桌面信息长条：单行精炼排版，放不下自动 +N
	const pillH float32 = 36
	const padX, gap float32 = 16, 14
	type chip struct {
		text  string
		textW float32
	}
	var chips []chip
	used := float32(0)
	remaining := 0
	avail := int(w-36) - int(padX*2)
	if len(enabled) == 0 {
		enabled = []string{"clock"}
	}
	for i, id := range enabled {
		txt := persistentSample60(id)
		tw := previewTextWidth60(txt)
		need := int(tw)
		if len(chips) > 0 {
			need += int(gap)
		}
		reserve := 0
		if i+1 < len(enabled) {
			reserve = int(previewTextWidth60("+"+strconv.Itoa(len(enabled)-i-1)) + gap)
		}
		if int(used)+need+reserve > avail && len(chips) > 0 {
			remaining = len(enabled) - i
			break
		}
		chips = append(chips, chip{txt, tw})
		used += tw
		if len(chips) > 1 {
			used += gap
		}
	}
	if remaining > 0 {
		more := "+" + strconv.Itoa(remaining)
		mw := previewTextWidth60(more)
		chips = append(chips, chip{more, mw})
		used += mw + gap
	}
	pillW := min(w-24, used+padX*2)
	px := x + (w-pillW)/2
	py := y + 15
	ui.Box().Style(
		s.Position(s.Absolute), s.Left(px), s.Top(py), s.Width(pillW), s.Height(pillH),
		s.Radius(18), s.Background(Col(darkBg)), s.BorderWidth(1), s.BorderColor(AlphaCol(0xFFFFFF, 0.14)),
	).IgnoreInput(true)
	cx := px + padX
	for i, ch := range chips {
		if i > 0 {
			cx += gap
			ui.Box().Style(s.Position(s.Absolute), s.Left(cx-gap/2), s.Top(py+10), s.Width(1), s.Height(16), s.Background(AlphaCol(0xFFFFFF, 0.18))).IgnoreInput(true)
		}
		previewText60(ch.text, cx, py, ch.textW, pillH, darkInk, 500)
		cx += ch.textW
	}
	centered60("信息长条常驻顶边 · 点击或悬停直接展开工作台，放音乐时自动收拢让位", x+16, y+64, w-32, 18, 12, t.secondary, 400).IgnoreInput(true)
}

func persistentReorderBtn60(t *tokens60, key, label string, up bool, x, y float32, enabled bool, onClick func()) {
	const sz float32 = 26
	btn := ui.ButtonBase().Key("btn60-"+key).Label(label).Style(
		s.Position(s.Absolute), s.Left(x), s.Top(y), s.Width(sz), s.Height(sz),
		s.Radius(8), s.Background(s.Transparent),
	)
	if enabled {
		btn.Style(s.Cursor(s.CursorPointer), s.Hover(s.Background(hoverFill60(t))), s.Pressed(s.Scale(0.92)), poseOnlySnappy)
		if onClick != nil {
			btn.OnClick(wrapClick(onClick))
		}
	} else {
		btn.Disabled(true).DimDisabled(false).Style(s.Cursor(s.CursorDefault))
	}
	ink := Col(t.secondary)
	if !enabled {
		ink = AlphaCol(t.muted, 0.35)
	}
	btn.Draw(func(p *ui.Painter, r ui.Rect) {
		cx, cy := r.X+r.W/2, r.Y+r.H/2
		var path ui.Path
		if up {
			path.MoveTo(cx-4.2, cy+2.0).LineTo(cx, cy-2.4).LineTo(cx+4.2, cy+2.0)
		} else {
			path.MoveTo(cx-4.2, cy-2.0).LineTo(cx, cy+2.4).LineTo(cx+4.2, cy-2.0)
		}
		p.StrokePath(&path, 1.65, ink)
	})
}

func persistentWidgetAccent60(t *tokens60, id string) uint32 {
	switch id {
	case "clock":
		return t.blue
	case "weather":
		return t.orange
	case "battery", "devices":
		return t.green
	case "todo":
		return t.focus
	case "ai_quota":
		return t.music
	default:
		return t.secondary
	}
}

// islandPersistent60 完整重做后的现代化「常驻模式」中心：
// 卡片 1（总控开关 + 顶边实时舞台 + 三大成熟静息形态）+ 卡片 2（展开触发、停靠位置与智能避让）+ 卡片 3（胶囊显示指标）。
func (a *App) islandPersistent60(t *tokens60, x, y, w float32) float32 {
	cfg := a.persistentConfigSnapshot()
	mode := persistentStr(cfg, "mode", "always_on")
	layoutStyle := persistentStr(cfg, "layout_style", "compact_pager")
	widgets, _ := cfg["widgets"].([]any)
	on := a.islandBool("IslandKeepVisibleEnabled", false) || mode != "active_only"
	if on && mode == "active_only" {
		mode = "always_on"
	}

	const pad float32 = themes.CardPad60
	const gap float32 = themes.CardGap60
	innerW := w - pad*2
	ix := x + pad

	// ==================== 卡片 1：常驻模式总控 + 实时舞台 + 三种静息形态 ====================
	const previewH float32 = 92
	const formH float32 = 70
	card1H := float32(46 + 12 + previewH + 14)
	if on {
		card1H += formH + 14
	}
	card60(t, x, y, w, card1H, themes.RadiusCard60)
	iy := cardHead60(t, "layers", "常驻模式", x, y, w)
	toggle60(t, x+w-pad-36, y+11, on, func() {
		a.setUnifiedPersistentEnabled60(!on)
	}).Key("pm-show").Label("开启常驻模式").AccessSelected(on)
	iy += 12

	persistentDesktopPreview60(t, ix, iy, innerW, previewH, mode, layoutStyle, widgets, on)
	iy += previewH + 14

	if on {
		forms := [3]struct {
			key, title, badge, desc string
			selected                bool
			apply                   func()
		}{
			{
				"compact", "精简刘海胶囊", "推荐", "紧凑停驻顶边，不挡标签栏",
				mode == "always_on" && layoutStyle == "compact_pager",
				func() {
					cfg["mode"] = "always_on"
					cfg["layout_style"] = "compact_pager"
					cfg["idle_content"] = "widget_pager"
					persistentNormalizeWidgetModes(cfg)
					a.pushNative("IslandKeepVisibleEnabled", true)
					a.commitPersistentConfig(cfg)
				},
			},
			{
				"strip", "桌面信息长条", "多指标", "单行排开时钟、负载与额度",
				mode == "always_on" && layoutStyle == "inline_strip",
				func() {
					cfg["mode"] = "always_on"
					cfg["layout_style"] = "inline_strip"
					cfg["strip_style"] = "inline"
					persistentNormalizeWidgetModes(cfg)
					a.pushNative("IslandKeepVisibleEnabled", true)
					a.commitPersistentConfig(cfg)
				},
			},
			{
				"edge", "贴边隐身唤醒", "零遮挡", "缩为顶边微光，触边即唤出",
				mode == "edge_peek",
				func() {
					cfg["mode"] = "edge_peek"
					cfg["edge_peek_anchor"] = "top"
					a.pushNative("IslandKeepVisibleEnabled", true)
					a.commitPersistentConfig(cfg)
				},
			},
		}
		const fg float32 = 10
		fw := (innerW - fg*2) / 3
		for i, fm := range forms {
			fm := fm
			fx := ix + float32(i)*(fw+fg)
			btn := ui.ButtonBase().Key("pm-form-"+fm.key).Label("静息形态 "+fm.title).AccessSelected(fm.selected).Style(
				s.Position(s.Absolute), s.Left(fx), s.Top(iy), s.Width(fw), s.Height(formH),
				s.Radius(themes.RadiusInset60), s.Background(Col(t.inset)), s.Cursor(s.CursorPointer),
				s.Pressed(s.Scale(0.98)), poseOnlySnappy,
			)
			if fm.selected {
				bg := Col(t.controlSelected)
				if t.dark {
					bg = activeFill60(t)
				}
				btn.Style(s.Background(bg), s.BorderWidth(1.5), s.BorderColor(Col(t.blue)))
			} else {
				btn.Style(s.Hover(s.Background(hoverFill60(t))))
			}
			btn.OnClick(wrapClick(fm.apply))
			btn.Children(func() {
				titleInk := t.text
				if fm.selected {
					titleInk = t.blue
				}
				label60(fm.title, 12, 12, 13.5, titleInk, 600, fw-64).IgnoreInput(true)
				bw := badgeWidth60(fm.badge)
				chip60(t, fm.badge, fw-bw-10, 11, bw, 20, boolColor(fm.selected, t.blue, t.secondary), fm.selected)
				label60(fm.desc, 12, 40, 11.5, t.secondary, 400, fw-24).Style(s.Overflow(s.Clip)).IgnoreInput(true)
			})
		}
	}
	y += card1H

	if !on {
		return y
	}

	// ==================== 卡片 2：交互触发、停靠位置与智能避让 ====================
	y += gap
	expandTrigger := persistentStr(cfg, "expand_trigger", "hover")
	isHover := expandTrigger != "click"
	dockMode := a.islandString("dockMode", "Top")
	if dockMode == "" {
		if a.islandBool("TaskbarModeEnabled", false) {
			dockMode = "Taskbar"
		} else {
			dockMode = "Top"
		}
	}
	sideEdge := a.nestedString("sideDock", "edge", "Left")
	dockIdx := 0
	switch dockMode {
	case "Side":
		if sideEdge == "Right" {
			dockIdx = 2
		} else {
			dockIdx = 1
		}
	case "Taskbar":
		dockIdx = 3
	}

	rows2 := 4
	if isHover {
		rows2 = 5
	}
	card2H := float32(46) + float32(rows2)*themes.RowHeight56 + 4
	card60(t, x, y, w, card2H, themes.RadiusCard60)
	cur := cardHead60(t, "sliders", "展开交互与避让", x, y, w)

	// 行 1：展开工作台方式
	segW := min(float32(236), innerW*0.46)
	label60("展开工作台方式", ix, cur+9, 14, t.text, 500, innerW-segW-16)
	label60(boolText(isHover, "鼠标停留在常驻胶囊上即展开，移开自动收回", "仅在点击常驻胶囊时展开工作台"), ix, cur+30, 12, t.secondary, 400, innerW-segW-16)
	segmented60(t, []string{"悬停展开", "点击展开"}, ix+innerW-segW, cur+11, segW, 34, boolInt(!isHover), func(i int) {
		if i == 0 {
			cfg["expand_trigger"] = "hover"
			a.pushNative("HoverExpand", true)
		} else {
			cfg["expand_trigger"] = "click"
			a.pushNative("HoverExpand", false)
		}
		a.commitPersistentConfig(cfg)
	})
	cur += themes.RowHeight56
	rule60(t, ix, cur, innerW)

	// 行 2（仅悬停模式）：停留触发延迟
	if isHover {
		delay := persistentInt(cfg, "hover_expand_delay_ms", 220)
		rangeLine60(t, x, cur, w, "悬停触发延迟", fmt.Sprintf("%d ms", delay), func(sx, sy, sw float32) {
			Slider(&a.Palette, "pm-hover-delay", sx, sy, sw, 28, clamp01(float64(delay-150)/450), true, func(f float64) {
				cfg["hover_expand_delay_ms"] = math.Round(150 + clamp01(f)*450)
				a.commitPersistentConfig(cfg)
			})
		})
		cur += themes.RowHeight56
		rule60(t, ix, cur, innerW)
	}

	// 行 3：停靠位置（顶部 / 左侧 / 右侧 / 任务栏 一键切换）
	dockSegW := min(float32(280), innerW*0.52)
	label60("停靠位置", ix, cur+9, 14, t.text, 500, innerW-dockSegW-16)
	label60("选择灵动岛在桌面上的常驻锚点", ix, cur+30, 12, t.secondary, 400, innerW-dockSegW-16)
	segmented60(t, []string{"顶部", "左侧", "右侧", "任务栏"}, ix+innerW-dockSegW, cur+11, dockSegW, 34, dockIdx, func(i int) {
		switch i {
		case 0:
			a.pushNative("dockMode", "Top")
		case 1:
			a.pushNestedField("sideDock", "edge", "Left")
			a.pushNative("dockMode", "Side")
		case 2:
			a.pushNestedField("sideDock", "edge", "Right")
			a.pushNative("dockMode", "Side")
		case 3:
			a.pushNative("dockMode", "Taskbar")
		}
	})
	cur += themes.RowHeight56
	rule60(t, ix, cur, innerW)

	// 行 4：窗口最大化自动变淡
	avoidMax := persistentBool(cfg, "avoid_maximized", true)
	cur = SettingRow60(t, ix, cur, innerW, "窗口最大化时自动变淡", "浏览器或 IDE 全屏化最大化时降低存在感，减少标题栏遮挡。", true, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, avoidMax, func() {
			cfg["avoid_maximized"] = !avoidMax
			a.commitPersistentConfig(cfg)
		}).Key("pm-avoid_maximized").Label("窗口最大化时自动变淡")
	})

	// 行 5：播放音乐时自动收拢让位
	compressMedia := persistentBool(cfg, "strip_compress_on_media", true)
	SettingRow60(t, ix, cur, innerW, "播放音乐时自动收拢", "有音乐歌词或计时进行中时优先让位，保持顶部清爽。", false, func(rx, ry, rh float32) {
		toggle60(t, rx-36, ry+(rh-24)/2, compressMedia, func() {
			cfg["strip_compress_on_media"] = !compressMedia
			a.commitPersistentConfig(cfg)
		}).Key("pm-strip_compress_on_media").Label("播放音乐时自动收拢")
	})
	y += card2H

	// ==================== 卡片 3：常驻胶囊显示内容（贴边隐身态下隐藏） ====================
	if mode == "edge_peek" {
		return y
	}
	y += gap
	enabled := persistentEnabled60(widgets)
	var enabledLabels []string
	for _, id := range enabled {
		enabledLabels = append(enabledLabels, persistentWidgetLabel(id))
	}
	summary := "暂未选择指标"
	if len(enabledLabels) > 0 {
		summary = strings.Join(enabledLabels, " · ")
	}
	extraRowH := themes.RowHeight56
	card3H := float32(46) + themes.RowHeight56 + extraRowH + 6
	if a.persistentWidgetsOpen60 {
		card3H += float32(len(widgets))*46 + 8
	}
	card60(t, x, y, w, card3H, themes.RadiusCard60)
	cur3 := cardHead60(t, "widgets", "胶囊显示内容", x, y, w)

	const btnW float32 = 122
	toggleLabel := fmt.Sprintf("管理指标 (%d/%d)", len(enabled), len(widgets))
	if a.persistentWidgetsOpen60 {
		toggleLabel = "收起指标列表"
	}
	label60("已选显示项", ix, cur3+9, 14, t.text, 500, innerW-btnW-16)
	label60(summary, ix, cur3+30, 12, t.secondary, 400, innerW-btnW-16).Style(s.Overflow(s.Clip))
	Button60(t, "pm-manage-widgets", ix+innerW-btnW, cur3+13, btnW, 30, toggleLabel, "", ButtonKindSecondary, true, func() {
		a.persistentWidgetsOpen60 = !a.persistentWidgetsOpen60
		a.requestRebuild()
	})
	cur3 += themes.RowHeight56

	if a.persistentWidgetsOpen60 {
		ordered := append([]any(nil), widgets...)
		for idx, raw := range ordered {
			idx := idx
			item, ok := raw.(map[string]any)
			if !ok {
				continue
			}
			wid := persistentStr(item, "id", "")
			en := persistentBool(item, "enabled", false)
			ry := cur3 + float32(idx)*46
			rule60(t, ix+18, ry, innerW-18)
			dotCol := persistentWidgetAccent60(t, wid)
			if !en {
				dotCol = t.muted
			}
			ui.Box().Style(
				s.Position(s.Absolute), s.Left(ix), s.Top(ry+19), s.Width(7), s.Height(7), s.Radius(3.5),
				s.Background(Col(dotCol)),
			).IgnoreInput(true)
			label60(persistentWidgetLabel(wid), ix+18, ry+5, 13.5, t.text, 500, innerW-148)
			label60(persistentWidgetDesc(wid), ix+18, ry+24, 12, t.secondary, 400, innerW-148)

			persistentReorderBtn60(t, "上移"+wid, "上移 "+persistentWidgetLabel(wid), true, ix+innerW-108, ry+10, idx > 0, func() {
				if idx > 0 {
					widgets[idx-1], widgets[idx] = widgets[idx], widgets[idx-1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
				}
			})
			persistentReorderBtn60(t, "下移"+wid, "下移 "+persistentWidgetLabel(wid), false, ix+innerW-78, ry+10, idx < len(widgets)-1, func() {
				if idx < len(widgets)-1 {
					widgets[idx+1], widgets[idx] = widgets[idx], widgets[idx+1]
					cfg["widgets"] = widgets
					a.commitPersistentConfig(cfg)
				}
			})

			toggle60(t, ix+innerW-36, ry+11, en, func() {
				item["enabled"] = !en
				if layoutStyle == "compact_pager" {
					cfg["idle_content"] = "widget_pager"
				}
				cfg["widgets"] = widgets
				a.commitPersistentConfig(cfg)
			}).Label("显示 " + persistentWidgetLabel(wid))
		}
		cur3 += float32(len(widgets))*46 + 8
	}

	rule60(t, ix, cur3, innerW)
	if layoutStyle == "compact_pager" {
		wheelOn := persistentBool(cfg, "wheel_paging_enabled", true)
		SettingRow60(t, ix, cur3, innerW, "滚轮快速切换指标", "鼠标停在精简胶囊上滚动滚轮，即可循环查看已选指标。", false, func(rx, ry, rh float32) {
			toggle60(t, rx-36, ry+(rh-24)/2, wheelOn, func() {
				cfg["wheel_paging_enabled"] = !wheelOn
				a.commitPersistentConfig(cfg)
			}).Key("pm-wheel_paging_enabled").Label("滚轮快速切换指标")
		})
	} else {
		maxTiles := persistentInt(cfg, "strip_max_tiles", 6)
		tileOpts := []int{2, 4, 6, 8}
		tileLabels := []string{"2 个", "4 个", "6 个", "8 个"}
		tileIdx := 2
		for i, v := range tileOpts {
			if maxTiles <= v {
				tileIdx = i
				break
			}
		}
		label60("长条最多同屏显示", ix, cur3+9, 14, t.text, 500, innerW-segW-16)
		label60("超出数量将自动折叠为 +N 徽标", ix, cur3+30, 12, t.secondary, 400, innerW-segW-16)
		segmented60(t, tileLabels, ix+innerW-segW, cur3+11, segW, 34, tileIdx, func(i int) {
			cfg["strip_max_tiles"] = float64(tileOpts[i])
			a.commitPersistentConfig(cfg)
		})
	}

	return y + card3H
}
